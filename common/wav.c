/* Choice list of SD-card shutter sounds. Index zero is Off, then up to eight filename stems from
 * the restricted read-only manifest SHUTTER_SOUND/PLAYLIST.TXT, then one live volume entry cycling
 * 1..5. Without a valid manifest the compatible defaults SHUT1.WAV..SHUT8.WAV are shown. Every WAV
 * path is one validated basename below SHUTTER_SOUND/; z63.file receives no manifest-supplied path.
 * The plugin converts PCM to 48 kHz stereo, publishes it, verifies Port volume and previews it. */
#include "plugin.h"
#include "port_wav_shutter.h"

#define WAV_FILE_BINDING "z63.file"
#define WAV_FILE_VERSION 1u
#define WAV_RATE 48000u
#define WAV_MAX_PCM FX_Z502_WAV_MAX_PCM_BYTES
#define WAV_CHUNK 768u
#define WAV_MAX_SKIP 65536u
#define WAV_FRAMES_MAX (WAV_MAX_PCM / 4u)
#define WAV_MAX_FILES 8u
#define WAV_LABEL_CHARS 21u
#define WAV_NAME_CHARS 48u
#define WAV_MANIFEST_CHUNK 256u
#define WAV_MANIFEST_MAX 1024u
#define WAV_LONG_DIR "SHUTTER_SOUND/"
#define WAV_SHORT_DIR "SND/"
#define WAV_MANIFEST_NAME "PLAYLIST.TXT"

/* Localized menu strings from plugins/shutter/module.c; the Plugin fields stay ASCII for
 * title_en/help_en, while the list chunk (one label set for every UI language) is Chinese. */
extern const uint16_t wav_title_zh[FX_Z63_MENU2_TEXT_UTF16];
extern const uint16_t wav_help_zh[FX_Z63_MENU2_HELP_UTF16];
extern const uint16_t wav_off_failed[FX_Z63_MENU2_OPTION_UTF16];
extern const uint16_t wav_cut_mark[];
extern const uint16_t wav_off[FX_Z63_MENU2_LIST_LABEL_UTF16];
extern const uint16_t wav_volume[FX_Z502_WAV_VOLUME_MAX][FX_Z63_MENU2_LIST_LABEL_UTF16];
extern const uint16_t wav_volume_failed[FX_Z502_WAV_VOLUME_MAX][FX_Z63_MENU2_LIST_LABEL_UTF16];
extern const char wav_silent_row_id[];
extern const uint16_t wav_silent_title_zh[FX_Z63_MENU2_TEXT_UTF16];
extern const uint16_t wav_silent_title_en[FX_Z63_MENU2_TEXT_UTF16];
extern const uint16_t wav_silent_help_zh[FX_Z63_MENU2_HELP_UTF16];
extern const uint16_t wav_silent_help_en[FX_Z63_MENU2_HELP_UTF16];
extern const uint16_t wav_silent_off[FX_Z63_MENU2_OPTION_UTF16];
extern const uint16_t wav_silent_on[FX_Z63_MENU2_OPTION_UTF16];
extern const uint16_t wav_silent_off_failed[FX_Z63_MENU2_OPTION_UTF16];

enum Phase {
    PH_MENU, PH_REGISTER, PH_REGISTER_SILENT, PH_PLAYLIST_BIND, PH_PLAYLIST_OPEN, PH_PLAYLIST_READ,
    PH_PLAYLIST_CLOSE, PH_PLAYLIST_UNBIND, PH_UPDATE, PH_POLL, PH_POLL_SILENT,
    PH_FILE_BIND, PH_FILE_OPEN, PH_FILE_READ, PH_FILE_CLOSE, PH_FILE_UNBIND,
    PH_SRV_OPEN, PH_SRV_PUBLISH, PH_SRV_QUERY, PH_SRV_PREVIEW, PH_SRV_CLEAR, PH_SRV_CLOSE,
    PH_VOL_SET, PH_VOL_GET, PH_VOL_ROLLBACK, PH_VOL_PREVIEW,
    PH_SILENT_SET, PH_SILENT_GET, PH_SILENT_PREVIEW, PH_UPDATE_SILENT,
    PH_CFG_BIND, PH_CFG_RD_OPEN, PH_CFG_RD_READ, PH_CFG_RD_CLOSE,
    PH_CFG_WR_OPEN, PH_CFG_WRITE, PH_CFG_WR_CLOSE
};

enum VolumeJob { VOL_NONE, VOL_PUBLISH, VOL_UI };

enum WavState { WS_RIFF, WS_CHUNK, WS_FMT, WS_SKIP, WS_DATA, WS_DONE, WS_FAIL };

typedef struct {
    uint32_t state, have, need, skip_left, data_left;
    uint8_t acc[16];
    uint8_t carry[4];             /* bytes of a frame left over by a short read */
    uint32_t carry_n;
    uint32_t channels, rate;
    int have_fmt, truncated;
    /* Linear integer resampler towards 48 kHz: output frame i sits at pos_scaled / WAV_RATE
     * input frames, blended between the frame at in_idx and the next one. */
    uint64_t pos_scaled;
    uint32_t in_idx, out_frames, out_bytes;
    int32_t prev_l, prev_r;
    int have_prev;
} Wav;

static const char *const default_names[] = {
    "SHUT1.WAV", "SHUT2.WAV", "SHUT3.WAV", "SHUT4.WAV",
    "SHUT5.WAV", "SHUT6.WAV", "SHUT7.WAV", "SHUT8.WAV"
};
_Static_assert(sizeof(default_names) / sizeof(default_names[0]) == WAV_MAX_FILES &&
               WAV_MAX_FILES + 2u <= FX_Z63_MENU2_LIST_CHUNK,
               "One list message per update");

/* One independent state machine per WLM. Never keep pointers into a reply. */
static struct {
    FxSdkClient client;
    enum Phase phase;
    uint64_t menu, file, service, cfg;
    uint32_t owner, generation, row, silent_row, want, load_target, retries, stopping, failed, truncated;
    uint32_t cfg_file, cfg_dirty, cfg_tries, cfg_failed, restoring, restore_silent, have_restore;
    uint32_t restore_v[3];
    uint32_t active, file_count, volume, volume_candidate, volume_failed;
    uint32_t silent_sound, silent_candidate, silent_failed, open_for_silent, close_for_silent;
    enum VolumeJob volume_job;
    uint32_t manifest_len, manifest_bad, short_dir, short_file;
    uint32_t file_handle;
    char names[WAV_MAX_FILES][WAV_NAME_CHARS + 1u];
    uint8_t manifest[WAV_MANIFEST_MAX];
    Wav wav;
    uint8_t pcm[WAV_MAX_PCM];
} state = {.volume = FX_Z502_WAV_VOLUME_DEFAULT};

static void zero_bytes(void *dst, size_t n) {
    uint8_t *p = dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0u;
}

static uint32_t le16(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8u);
}
static uint32_t le32(const uint8_t *p) {
    return le16(p) | (le16(p + 2u) << 16u);
}

static uint8_t ascii_lower(uint8_t c) {
    return c >= 'A' && c <= 'Z' ? (uint8_t)(c + ('a' - 'A')) : c;
}

static void default_playlist(void) {
    state.file_count = WAV_MAX_FILES;
    for (uint32_t i = 0u; i < WAV_MAX_FILES; ++i) {
        uint32_t j = 0u;
        while (j < WAV_NAME_CHARS && default_names[i][j]) {
            state.names[i][j] = default_names[i][j];
            ++j;
        }
        state.names[i][j] = 0;
    }
}

static int playlist_name_valid(const uint8_t *name, uint32_t len) {
    if (len < 5u || len > WAV_NAME_CHARS) return 0;
    if (name[len - 4u] != '.' || ascii_lower(name[len - 3u]) != 'w' ||
        ascii_lower(name[len - 2u]) != 'a' || ascii_lower(name[len - 1u]) != 'v') return 0;
    for (uint32_t i = 0u; i < len; ++i) {
        const uint8_t c = name[i];
        if (c < 0x21u || c > 0x7eu || c == '/' || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return 0;
    }
    return 1;
}

/* Parse one filename per line. Blank lines and # comments are accepted. Any malformed, duplicate,
 * overlong or ninth entry rejects the whole manifest and falls back to SHUT1..8.WAV. */
static int custom_playlist(void) {
    uint32_t count = 0u, pos = 0u;
    while (pos < state.manifest_len) {
        uint32_t start = pos;
        while (pos < state.manifest_len && state.manifest[pos] != '\n') ++pos;
        uint32_t end = pos;
        if (pos < state.manifest_len) ++pos;
        while (start < end && (state.manifest[start] == ' ' || state.manifest[start] == '\t' ||
                               state.manifest[start] == '\r')) ++start;
        while (end > start && (state.manifest[end - 1u] == ' ' || state.manifest[end - 1u] == '\t' ||
                               state.manifest[end - 1u] == '\r')) --end;
        if (start == end || state.manifest[start] == '#') continue;
        const uint32_t len = end - start;
        if (count >= WAV_MAX_FILES || !playlist_name_valid(state.manifest + start, len)) return 0;
        for (uint32_t i = 0u; i < count; ++i) {
            uint32_t j = 0u;
            while (j < len + 1u && ascii_lower((uint8_t)state.names[i][j]) ==
                   ascii_lower(j < len ? state.manifest[start + j] : 0u)) ++j;
            if (j == len + 1u) return 0;
        }
        for (uint32_t i = 0u; i < len; ++i) state.names[count][i] = (char)state.manifest[start + i];
        state.names[count][len] = 0;
        ++count;
    }
    state.file_count = count;
    return count != 0u;
}

static void finish_playlist(void) {
    if (state.manifest_bad || state.manifest_len >= WAV_MANIFEST_MAX || !custom_playlist())
        default_playlist();
}

static void wav_fail(Wav *w) { w->state = WS_FAIL; }

static void wav_emit(Wav *w, int32_t l, int32_t r) {
    if (w->out_frames >= WAV_FRAMES_MAX) {
        w->truncated = 1;
        w->state = WS_DONE;
        return;
    }
    if (l > 32767) l = 32767;
    if (l < -32768) l = -32768;
    if (r > 32767) r = 32767;
    if (r < -32768) r = -32768;
    uint8_t *d = state.pcm + w->out_bytes;
    d[0] = (uint8_t)(l & 0xff);
    d[1] = (uint8_t)((l >> 8) & 0xff);
    d[2] = (uint8_t)(r & 0xff);
    d[3] = (uint8_t)((r >> 8) & 0xff);
    w->out_bytes += 4u;
    w->out_frames += 1u;
}

static void wav_frame(Wav *w, int32_t l, int32_t r) {
    if (w->rate == WAV_RATE) {
        wav_emit(w, l, w->channels == 2u ? r : l);
        return;
    }
    if (!w->have_prev) {
        w->prev_l = l;
        w->prev_r = r;
        w->have_prev = 1;
        return;
    }
    for (;;) {
        const uint32_t need = (uint32_t)(w->pos_scaled / WAV_RATE);
        if (need > w->in_idx) break;
        const uint32_t frac = (uint32_t)(w->pos_scaled % WAV_RATE);
        const int64_t a = (int64_t)(WAV_RATE - frac), b = (int64_t)frac;
        const int32_t ol = (int32_t)(((int64_t)w->prev_l * a + (int64_t)l * b) / (int64_t)WAV_RATE);
        const int32_t orr = (int32_t)(((int64_t)w->prev_r * a + (int64_t)r * b) / (int64_t)WAV_RATE);
        wav_emit(w, ol, orr);
        if (w->state == WS_DONE) return;
        w->pos_scaled += w->rate;
    }
    w->prev_l = l;
    w->prev_r = r;
    w->in_idx += 1u;
}

/* End of the PCM data. At a rate other than 48 kHz the last frame is held across the rest of
 * its interval, so the output covers ceil(frames * 48000 / rate) frames instead of stopping
 * before the last interval. */
static void wav_finish(Wav *w) {
    if (w->state == WS_DATA && w->rate && w->rate != WAV_RATE && w->have_prev)
        wav_frame(w, w->prev_l, w->prev_r);
    w->state = WS_DONE;
}

/* One complete input frame; at the end of the data chunk the tail is finished. */
static void wav_sample(Wav *w, const uint8_t *p, uint32_t fb) {
    const int32_t s0 = (int16_t)(uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8u));
    int32_t l = s0, r = s0;
    if (w->channels == 2u) r = (int16_t)(uint16_t)((uint32_t)p[2] | ((uint32_t)p[3] << 8u));
    w->data_left -= fb;
    wav_frame(w, l, r);
    if (!w->data_left && w->state == WS_DATA) wav_finish(w);
}

static void wav_reset(Wav *w) {
    zero_bytes(w, sizeof(*w));
    w->state = WS_RIFF;
    w->need = 12u;
}

/* Bytes the next READ should ask for; 0 means this phase has nothing left to read. */
static uint32_t wav_want(const Wav *w) {
    switch (w->state) {
    case WS_RIFF:
    case WS_CHUNK:
    case WS_FMT:
        return w->need - w->have;
    case WS_SKIP:
        return w->skip_left < WAV_CHUNK ? w->skip_left : WAV_CHUNK;
    case WS_DATA: {
        const uint32_t fb = w->channels * 2u;
        const uint32_t left = w->data_left < WAV_CHUNK ? w->data_left : WAV_CHUNK;
        return left - left % fb;
    }
    default:
        return 0u;
    }
}

static void wav_feed(Wav *w, const uint8_t *p, uint32_t n) {
    while (n && w->state != WS_DONE && w->state != WS_FAIL) {
        if (w->state == WS_SKIP) {
            const uint32_t take = n < w->skip_left ? n : w->skip_left;
            p += take;
            n -= take;
            w->skip_left -= take;
            if (!w->skip_left) {
                w->state = WS_CHUNK;
                w->have = 0u;
                w->need = 8u;
            }
            continue;
        }
        if (w->state == WS_DATA) {
            const uint32_t fb = w->channels * 2u;
            if (w->carry_n) {
                /* A short read left part of a frame; complete it with the next bytes. */
                const uint32_t need = fb - w->carry_n;
                const uint32_t take = n < need ? n : need;
                copy_bytes(w->carry + w->carry_n, p, take);
                w->carry_n += take;
                p += take;
                n -= take;
                if (w->carry_n < fb) break;
                w->carry_n = 0u;
                wav_sample(w, w->carry, fb);
            }
            while (n >= fb && w->state == WS_DATA) {
                wav_sample(w, p, fb);
                p += fb;
                n -= fb;
            }
            if (n && w->state == WS_DATA) { /* a read that ends inside a frame */
                copy_bytes(w->carry, p, n);
                w->carry_n = n;
                n = 0u;
            }
            continue;
        }
        {
            const uint32_t room = w->need - w->have;
            const uint32_t take = n < room ? n : room;
            copy_bytes(w->acc + w->have, p, take);
            w->have += take;
            p += take;
            n -= take;
            if (w->have < w->need) break;
        }
        if (w->state == WS_RIFF) {
            if (le32(w->acc) != 0x46464952u || le32(w->acc + 8u) != 0x45564157u) {
                wav_fail(w);
                break;
            }
            w->state = WS_CHUNK;
            w->have = 0u;
            w->need = 8u;
        } else if (w->state == WS_CHUNK) {
            const uint32_t cid = le32(w->acc), csz = le32(w->acc + 4u);
            w->have = 0u;
            if (cid == 0x20746d66u) { /* "fmt " */
                if (csz < 16u || csz > WAV_MAX_SKIP) {
                    wav_fail(w);
                    break;
                }
                w->skip_left = (csz - 16u) + (csz & 1u);
                w->state = WS_FMT;
                w->need = 16u;
            } else if (cid == 0x61746164u) { /* "data" */
                if (!w->have_fmt || csz < 4u) {
                    wav_fail(w);
                    break;
                }
                w->data_left = csz;
                w->state = WS_DATA;
            } else {
                if (csz > WAV_MAX_SKIP) {
                    wav_fail(w);
                    break;
                }
                w->skip_left = csz + (csz & 1u);
                w->state = w->skip_left ? WS_SKIP : WS_CHUNK;
                w->need = 8u;
            }
        } else if (w->state == WS_FMT) {
            const uint32_t tag = le16(w->acc), ch = le16(w->acc + 2u);
            const uint32_t rate = le32(w->acc + 4u), bits = le16(w->acc + 14u);
            if (tag != 1u || bits != 16u || (ch != 1u && ch != 2u) || rate < 8000u || rate > 96000u) {
                wav_fail(w);
                break;
            }
            w->have_fmt = 1;
            w->channels = ch;
            w->rate = rate;
            if (w->skip_left) {
                w->state = WS_SKIP;
            } else {
                w->state = WS_CHUNK;
                w->have = 0u;
                w->need = 8u;
            }
        }
    }
}

static FxResult menu_call(const FxServiceModule *api, uint32_t command,
                          const void *data, uint32_t bytes) {
    return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.menu,
                           (FX_Z63_MENU2_VERSION << 8) | command, 0u, data, bytes);
}

static void copy_label(uint16_t *dst, const uint16_t *src) {
    uint32_t n = 0u;
    while (n < WAV_LABEL_CHARS && src[n]) {
        dst[n] = src[n];
        ++n;
    }
    dst[n] = 0u;
}

static uint32_t unit_len(const uint16_t *src, uint32_t limit) {
    uint32_t n = 0u;
    while (n < limit && src[n]) ++n;
    return n;
}

/* Show only the filename stem. The truncation note replaces tail characters so it always fits in
 * the 21 UTF-16 units available after the two-unit selection marker. */
static void file_label(uint16_t *dst, uint32_t choice, uint32_t cut) {
    const char *path = state.names[choice - 1u];
    uint32_t len = 0u;
    while (path[len]) ++len;
    len -= 4u; /* validated .WAV suffix */
    const uint32_t mark = cut ? unit_len(wav_cut_mark, 8u) : 0u;
    const uint32_t keep = WAV_LABEL_CHARS - mark;
    uint32_t n = len < keep ? len : keep;
    for (uint32_t i = 0u; i < n; ++i) dst[i] = (uint8_t)path[i];
    for (uint32_t i = 0u; i < mark; ++i) dst[n + i] = wav_cut_mark[i];
    dst[n + mark] = 0u;
}

static FxResult list_update(const FxServiceModule *api, uint32_t selected, uint32_t failed) {
    FxZ63Menu2ListChunk chunk = {0};
    const uint32_t count = state.file_count + 2u;
    if (count > FX_Z63_MENU2_LIST_CHUNK || selected >= count) return FX_ARGUMENT;
    chunk.handle = state.row;
    chunk.count = chunk.total = count;
    chunk.selected = selected;
    for (uint32_t i = 0; i < count; ++i) {
        chunk.labels[i][0] = i == selected ? '*' : ' ';
        chunk.labels[i][1] = ' ';
        uint16_t *label = chunk.labels[i] + 2u;
        if (!i) copy_label(label, failed ? wav_off_failed : wav_off);
        else if (i <= state.file_count)
            file_label(label, i, i == selected && state.truncated);
        else if (state.volume_failed)
            copy_label(label, wav_volume_failed[state.volume - 1u]);
        else copy_label(label, wav_volume[state.volume - 1u]);
    }
    return menu_call(api, FX_Z63_MENU2_LIST_SET, &chunk, sizeof(chunk));
}

/* After a failed load or publish: show Off (retry) once any open bindings are closed. */
static void load_failed(void) {
    state.failed = 1u;
    state.truncated = 0u;
    state.want = 0u;
    state.active = 0u;
    state.volume_failed = 0u;
    state.restoring = 0u;
    state.restore_silent = 0u;
    /* A refused, missing or malformed sound is not a confirmed choice.
     * Keep the last saved record rather than overwriting it with Off. */
    state.cfg_dirty = 0u;
    state.cfg_tries = 0u;
    state.phase = state.service ? PH_SRV_CLEAR : PH_UPDATE;
}

static FxResult cfg_call(const FxServiceModule *api, uint32_t command,
                         const void *data, uint32_t bytes) {
    return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.cfg, command, 0u, data, bytes);
}

/* Apply the saved sound slot, volume and silent-mode choice after the playlist is known. */
static void wav_restore_apply(void) {
    const uint32_t active = state.restore_v[0];
    state.volume = state.restore_v[1];
    state.restoring = 1u;
    state.restore_silent = state.restore_v[2] ? 1u : 0u;
    if (active && active <= state.file_count) {
        state.want = active;
        state.load_target = active;
        state.short_file = 0u;
        state.failed = 0u;
        wav_reset(&state.wav);
        state.phase = PH_FILE_BIND;
    } else if (state.restore_silent) {
        state.silent_candidate = 1u;
        state.silent_failed = 0u;
        /* Paint the restored custom-sound/volume row first, then enable the
         * independent E-shutter row. PH_UPDATE consumes restore_silent. */
        state.phase = PH_UPDATE;
    } else {
        state.restoring = 0u;
        state.phase = PH_UPDATE;
    }
}

static FxResult submit(const FxServiceModule *api) {
    switch (state.phase) {
    case PH_MENU:
        return fx_sdk_open(&state.client, api, FX_Z63_MENU_BINDING, FX_Z63_MENU_VERSION);
    case PH_REGISTER: {
        FxZ63Menu2Row row = {0};
        row.size = sizeof(row);
        row.version = FX_Z63_MENU2_VERSION;
        row.place = plugin.place;
        row.order = plugin.order;
        row.control = FX_Z63_MENU2_CONTROL_LIST;
        row.visible = row.enabled = 1u;
        copy_bytes(row.id, plugin.id, sizeof(row.id));
        copy_bytes(row.title_zh, wav_title_zh, sizeof(row.title_zh));
        copy_bytes(row.title_en, plugin.title, sizeof(row.title_en));
        copy_bytes(row.help_zh, wav_help_zh, sizeof(row.help_zh));
        copy_bytes(row.help_en, plugin.help, sizeof(row.help_en));
        return menu_call(api, FX_Z63_MENU2_REGISTER, &row, sizeof(row));
    }
    case PH_REGISTER_SILENT: {
        FxZ63Menu2Row row = {0};
        row.size = sizeof(row);
        row.version = FX_Z63_MENU2_VERSION;
        row.place = plugin.place;
        row.order = plugin.order + 1;
        row.control = FX_Z63_MENU2_CONTROL_CHOICE;
        row.visible = row.enabled = 1u;
        row.option_count = 2u;
        copy_bytes(row.id, wav_silent_row_id, 11u);
        copy_bytes(row.title_zh, wav_silent_title_zh, sizeof(row.title_zh));
        copy_bytes(row.title_en, wav_silent_title_en, sizeof(row.title_en));
        copy_bytes(row.help_zh, wav_silent_help_zh, sizeof(row.help_zh));
        copy_bytes(row.help_en, wav_silent_help_en, sizeof(row.help_en));
        copy_bytes(row.options[0], wav_silent_off, sizeof(row.options[0]));
        copy_bytes(row.options[1], wav_silent_on, sizeof(row.options[1]));
        return menu_call(api, FX_Z63_MENU2_REGISTER, &row, sizeof(row));
    }
    case PH_PLAYLIST_BIND:
        return fx_sdk_open(&state.client, api, WAV_FILE_BINDING, WAV_FILE_VERSION);
    case PH_PLAYLIST_OPEN: {
        FxFileRequest req;
        zero_bytes(&req, sizeof(req));
        req.mode = FX_FILE_READ_ONLY;
        const char *dir = state.short_dir ? WAV_SHORT_DIR : WAV_LONG_DIR;
        uint32_t pos = 0u;
        for (uint32_t i = 0u; dir[i]; ++i) req.name[pos++] = dir[i];
        for (uint32_t i = 0u; WAV_MANIFEST_NAME[i]; ++i) req.name[pos++] = WAV_MANIFEST_NAME[i];
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.file, FX_FILE_OPEN, 0,
                               &req, sizeof(req));
    }
    case PH_PLAYLIST_READ: {
        FxFileRequest req;
        zero_bytes(&req, sizeof(req));
        req.handle = state.file_handle;
        req.bytes = WAV_MANIFEST_CHUNK;
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.file, FX_FILE_READ, 0,
                               &req, sizeof(req));
    }
    case PH_PLAYLIST_CLOSE: {
        FxFileRequest req;
        zero_bytes(&req, sizeof(req));
        req.handle = state.file_handle;
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.file, FX_FILE_CLOSE, 0,
                               &req, sizeof(req));
    }
    case PH_PLAYLIST_UNBIND:
        return fx_sdk_platform(&state.client, api, FX_BIND_CLOSE, state.file, 0, 0, 0, 0);
    case PH_UPDATE:
        return list_update(api, state.active, state.failed);
    case PH_POLL: {
        FxZ63MenuHandle handle = {state.row, 0u};
        return menu_call(api, FX_Z63_MENU2_EVENT, &handle, sizeof(handle));
    }
    case PH_POLL_SILENT: {
        FxZ63MenuHandle handle = {state.silent_row, 0u};
        return menu_call(api, FX_Z63_MENU2_EVENT, &handle, sizeof(handle));
    }
    case PH_FILE_BIND:
        return fx_sdk_open(&state.client, api, WAV_FILE_BINDING, WAV_FILE_VERSION);
    case PH_FILE_OPEN: {
        FxFileRequest req;
        zero_bytes(&req, sizeof(req));
        req.mode = FX_FILE_READ_ONLY;
        const char *prefix = state.short_file ? WAV_SHORT_DIR : WAV_LONG_DIR;
        uint32_t pos = 0u;
        for (uint32_t i = 0u; prefix[i]; ++i) req.name[pos++] = prefix[i];
        const char *name = state.names[state.load_target - 1u];
        for (uint32_t i = 0u; pos + 1u < sizeof(req.name) && name[i]; ++i) req.name[pos++] = name[i];
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.file, FX_FILE_OPEN, 0,
                               &req, sizeof(req));
    }
    case PH_FILE_READ: {
        const uint32_t want = wav_want(&state.wav);
        if (!want) {
            /* Nothing left to ask for: trailing bytes too short for a frame are dropped. */
            wav_finish(&state.wav);
            state.phase = PH_FILE_CLOSE;
        } else {
            FxFileRequest req;
            zero_bytes(&req, sizeof(req));
            req.handle = state.file_handle;
            req.bytes = want;
            return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.file, FX_FILE_READ, 0,
                                   &req, sizeof(req));
        }
        /* fall through */
    }
    case PH_FILE_CLOSE: {
        FxFileRequest req;
        zero_bytes(&req, sizeof(req));
        req.handle = state.file_handle;
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.file, FX_FILE_CLOSE, 0,
                               &req, sizeof(req));
    }
    case PH_FILE_UNBIND:
        return fx_sdk_platform(&state.client, api, FX_BIND_CLOSE, state.file, 0, 0, 0, 0);
    case PH_SRV_OPEN:
        return fx_sdk_open(&state.client, api, plugin.service, plugin.version);
    case PH_SRV_PUBLISH: {
        const uint32_t bytes = state.wav.out_bytes & ~7u;
        FxZ63WavPublish pub = {0};
        pub.module_address = (uint64_t)(uintptr_t)&state.pcm[0];
        pub.preset = 1u;
        pub.sample_rate_hz = WAV_RATE;
        pub.channels = 2u;
        pub.bytes_per_frame = 4u;
        pub.frame_count = bytes / 4u;
        pub.duration_ms_floor = (uint32_t)((uint64_t)pub.frame_count * 1000u / WAV_RATE);
        pub.pcm_bytes = bytes;
        pub.reserved = WAVS_AT_ONCE;
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.service,
                               FX_Z63_WAV_OP_PUBLISH, 0, &pub, sizeof(pub));
    }
    case PH_SRV_QUERY:
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.service,
                               FX_Z63_WAV_OP_QUERY, 0, 0, 0);
    case PH_SRV_PREVIEW:
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.service,
                               FX_Z63_WAV_OP_PREVIEW, 0, 0, 0);
    case PH_SRV_CLEAR:
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.service,
                               FX_Z63_WAV_OP_CLEAR, 0, 0, 0);
    case PH_SRV_CLOSE:
        return fx_sdk_platform(&state.client, api, FX_BIND_CLOSE, state.service, 0, 0, 0, 0);
    case PH_VOL_SET: {
        FxZ63WavVolume v = {state.volume_candidate, 0u};
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.service,
                               FX_Z63_WAV_OP_VOLUME_SET, 0, &v, sizeof(v));
    }
    case PH_VOL_GET:
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.service,
                               FX_Z63_WAV_OP_VOLUME_GET, 0, 0, 0);
    case PH_VOL_ROLLBACK: {
        FxZ63WavVolume v = {state.volume, 0u};
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.service,
                               FX_Z63_WAV_OP_VOLUME_SET, 0, &v, sizeof(v));
    }
    case PH_VOL_PREVIEW:
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.service,
                               FX_Z63_WAV_OP_PREVIEW, 0, 0, 0);
    case PH_SILENT_SET: {
        FxZ502WavSilentSound cfg = {state.silent_candidate, 0u};
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.service,
                               FX_Z63_WAV_OP_SILENT_SOUND_SET, 0, &cfg, sizeof(cfg));
    }
    case PH_SILENT_GET:
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.service,
                               FX_Z63_WAV_OP_SILENT_SOUND_GET, 0, 0, 0);
    case PH_SILENT_PREVIEW:
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.service,
                               FX_Z63_WAV_OP_PREVIEW, 0, 0, 0);
    case PH_UPDATE_SILENT: {
        FxZ63Menu2Update upd = {0};
        upd.handle = state.silent_row;
        upd.visible = upd.enabled = 1u;
        upd.value = state.silent_sound;
        copy_bytes(upd.options[0], state.silent_failed ? wav_silent_off_failed : wav_silent_off,
                   sizeof(upd.options[0]));
        copy_bytes(upd.options[1], wav_silent_on, sizeof(upd.options[1]));
        return menu_call(api, FX_Z63_MENU2_UPDATE, &upd, sizeof(upd));
    }
    case PH_CFG_BIND:
        return fx_sdk_open(&state.client, api, Z502_CFG_BINDING, Z502_CFG_VERSION);
    case PH_CFG_RD_OPEN: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.mode = FX_FILE_READ_ONLY;
        z502_cfg_name(&req, plugin.cfg);
        return cfg_call(api, FX_FILE_OPEN, &req, sizeof(req));
    }
    case PH_CFG_RD_READ: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = state.cfg_file;
        req.bytes = Z502_CFG_BYTES;
        return cfg_call(api, FX_FILE_READ, &req, sizeof(req));
    }
    case PH_CFG_RD_CLOSE: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = state.cfg_file;
        return cfg_call(api, FX_FILE_CLOSE, &req, sizeof(req));
    }
    case PH_CFG_WR_OPEN: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.mode = FX_FILE_WRITE_TRUNCATE;
        z502_cfg_name(&req, plugin.cfg);
        return cfg_call(api, FX_FILE_OPEN, &req, sizeof(req));
    }
    case PH_CFG_WRITE: {
        Z502CfgWrite w;
        z502_cfg_zero(&w, sizeof(w));
        w.req.handle = state.cfg_file;
        w.req.bytes = Z502_CFG_BYTES;
        z502_cfg_encode(w.record, plugin.cfg, state.active, state.volume, state.silent_sound);
        return cfg_call(api, FX_FILE_WRITE, &w, sizeof(w));
    }
    case PH_CFG_WR_CLOSE: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = state.cfg_file;
        return cfg_call(api, FX_FILE_CLOSE, &req, sizeof(req));
    }
    }
    return FX_STATE;
}

static int volume_reply_valid(const FxServiceReply *reply, uint32_t level) {
    FxZ63WavVolume v;
    if (reply->result != FX_OK || reply->bytes != sizeof(v)) return 0;
    copy_bytes(&v, reply->data, sizeof(v));
    return v.level == level && !v.reserved;
}

static int silent_reply_valid(const FxServiceReply *reply, uint32_t enabled) {
    FxZ502WavSilentSound cfg;
    if (reply->result != FX_OK || reply->bytes != sizeof(cfg)) return 0;
    copy_bytes(&cfg, reply->data, sizeof(cfg));
    return cfg.enabled == enabled && !cfg.reserved;
}

static void silent_failed_finish(void) {
    state.restoring = 0u;
    state.restore_silent = 0u;
    state.silent_failed = 1u;
    if (!state.active && !state.silent_sound && state.service) {
        state.close_for_silent = 1u;
        state.phase = PH_SRV_CLOSE;
    } else {
        state.phase = PH_UPDATE_SILENT;
    }
}

static int consume(const FxServiceReply *reply) {
    if (reply->result == FX_BUSY && state.retries++ < 3u) return 1;
    state.retries = 0u;
    switch (state.phase) {
    case PH_CFG_BIND:
        if (reply->result == FX_OK && reply->value[0]) {
            state.cfg = reply->value[0];
            state.phase = PH_CFG_RD_OPEN;
        } else {
            state.cfg = 0u;
            state.phase = PH_UPDATE;
        }
        return 1;
    case PH_CFG_RD_OPEN:
        if (reply->result == FX_OK && reply->value[0] && reply->value[0] <= UINT32_MAX) {
            state.cfg_file = (uint32_t)reply->value[0];
            state.phase = PH_CFG_RD_READ;
        } else {
            state.phase = PH_UPDATE; /* absent or unreadable: start Off */
        }
        return 1;
    case PH_CFG_RD_READ: {
        uint32_t v[3] = {0u, 0u, 0u};
        if (reply->result == FX_OK && reply->bytes <= FX_SERVICE_BYTES &&
            z502_cfg_decode(reply->data, reply->bytes, plugin.cfg, v) &&
            v[0] <= WAV_MAX_FILES && v[1] >= 1u && v[1] <= FX_Z502_WAV_VOLUME_MAX &&
            v[2] <= 1u) {
            state.restore_v[0] = v[0];
            state.restore_v[1] = v[1];
            state.restore_v[2] = v[2];
            state.have_restore = 1u;
        }
        state.phase = PH_CFG_RD_CLOSE;
        return 1;
    }
    case PH_CFG_RD_CLOSE:
        /* Read and validation are complete. A rejected read-only close is
         * not allowed to suppress the menu or discard a checksummed value. */
        state.cfg_file = 0u;
        if (state.have_restore) {
            state.have_restore = 0u;
            wav_restore_apply();
        } else {
            state.phase = PH_UPDATE;
        }
        return 1;
    case PH_CFG_WR_OPEN:
        if (reply->result == FX_OK && reply->value[0] && reply->value[0] <= UINT32_MAX) {
            state.cfg_file = (uint32_t)reply->value[0];
            state.phase = PH_CFG_WRITE;
        } else {
            if (++state.cfg_tries >= 3u) { state.cfg_dirty = 0u; state.cfg_tries = 0u; }
            state.phase = PH_POLL;
        }
        return 1;
    case PH_CFG_WRITE:
        state.cfg_failed = (reply->result != FX_OK || reply->value[0] != Z502_CFG_BYTES) ? 1u : 0u;
        state.phase = PH_CFG_WR_CLOSE;
        return 1;
    case PH_CFG_WR_CLOSE:
        state.cfg_file = 0u;
        if (state.cfg_failed || reply->result != FX_OK) {
            state.cfg_failed = 0u;
            if (++state.cfg_tries >= 3u) { state.cfg_dirty = 0u; state.cfg_tries = 0u; }
        } else {
            state.cfg_dirty = 0u;
            state.cfg_tries = 0u;
        }
        state.phase = PH_POLL;
        return 1;
    case PH_MENU:
        if (reply->result != FX_OK || !reply->value[0]) return 0;
        state.menu = reply->value[0];
        state.phase = PH_REGISTER;
        return 1;
    case PH_REGISTER:
        if (reply->result != FX_OK || !reply->value[0] || reply->value[0] > UINT32_MAX) return 0;
        state.row = (uint32_t)reply->value[0];
        state.phase = PH_REGISTER_SILENT;
        return 1;
    case PH_REGISTER_SILENT:
        if (reply->result != FX_OK || !reply->value[0] || reply->value[0] > UINT32_MAX) return 0;
        state.silent_row = (uint32_t)reply->value[0];
        state.manifest_len = 0u;
        state.manifest_bad = 0u;
        state.short_dir = 0u;
        state.short_file = 0u;
        state.phase = PH_PLAYLIST_BIND;
        return 1;
    case PH_PLAYLIST_BIND:
        if (reply->result != FX_OK || !reply->value[0]) {
            default_playlist();
            state.file = 0u;
            state.phase = PH_CFG_BIND;
            return 1;
        }
        state.file = reply->value[0];
        state.phase = PH_PLAYLIST_OPEN;
        return 1;
    case PH_PLAYLIST_OPEN:
        if (reply->result != FX_OK || !reply->value[0]) {
            if (!state.short_dir) {
                state.short_dir = 1u; /* VFAT-name-limited drivers can still use 8.3 SND/. */
                state.phase = PH_PLAYLIST_OPEN;
                return 1;
            }
            default_playlist();
            state.phase = PH_PLAYLIST_UNBIND;
            return 1;
        }
        if (reply->value[0] > UINT32_MAX) return 0;
        state.file_handle = (uint32_t)reply->value[0];
        state.phase = PH_PLAYLIST_READ;
        return 1;
    case PH_PLAYLIST_READ:
        if (reply->result != FX_OK || reply->bytes > WAV_MANIFEST_CHUNK) {
            state.manifest_bad = 1u;
            state.phase = PH_PLAYLIST_CLOSE;
            return 1;
        }
        if (!reply->bytes) {
            state.phase = PH_PLAYLIST_CLOSE;
            return 1;
        }
        if (reply->bytes > WAV_MANIFEST_MAX - state.manifest_len) {
            state.manifest_bad = 1u;
            state.phase = PH_PLAYLIST_CLOSE;
            return 1;
        }
        copy_bytes(state.manifest + state.manifest_len, reply->data, reply->bytes);
        state.manifest_len += reply->bytes;
        return 1;
    case PH_PLAYLIST_CLOSE:
        state.phase = PH_PLAYLIST_UNBIND;
        return 1;
    case PH_PLAYLIST_UNBIND:
        state.file = 0u;
        state.file_handle = 0u;
        finish_playlist();
        state.phase = PH_CFG_BIND;
        return 1;
    case PH_UPDATE:
        if (reply->result != FX_OK) return 0;
        if (state.restore_silent) {
            state.restore_silent = 0u;
            state.silent_candidate = 1u;
            state.silent_failed = 0u;
            if (state.service) {
                state.phase = PH_SILENT_SET;
            } else {
                state.open_for_silent = 1u;
                state.phase = PH_SRV_OPEN;
            }
        } else {
            state.phase = PH_POLL;
        }
        return 1;
    case PH_POLL: {
        if (reply->result == FX_EMPTY) {
            if (state.cfg_dirty && state.cfg && state.cfg_tries < 3u) {
                state.cfg_failed = 0u;
                state.phase = PH_CFG_WR_OPEN;
                return 1;
            }
            state.phase = PH_POLL_SILENT;
            return 1;
        }
        if (reply->result != FX_OK) return 0;
        FxZ63Menu2Event ev;
        if (reply->bytes != sizeof(ev)) return 0;
        copy_bytes(&ev, reply->data, sizeof(ev));
        const uint32_t count = state.file_count + 2u;
        const uint32_t volume_choice = count - 1u;
        if (ev.handle != state.row || ev.reserved || ev.event != 1u || ev.value >= count)
            return 0;
        if (ev.value == volume_choice) {
            state.volume_candidate = state.volume >= FX_Z502_WAV_VOLUME_MAX ? 1u : state.volume + 1u;
            state.volume_failed = 0u;
            state.failed = 0u;
            if (state.service) {
                state.volume_job = VOL_UI;
                state.phase = PH_VOL_SET;
            } else {
                state.volume = state.volume_candidate;
                state.cfg_dirty = state.cfg ? 1u : 0u;
                state.cfg_tries = 0u;
                state.phase = PH_UPDATE;
            }
            return 1;
        }
        if (ev.value == state.active) return 1;
        state.truncated = 0u;
        if (!ev.value) {
            state.want = 0u;
            state.active = 0u;
            state.failed = 0u;
            state.cfg_dirty = state.cfg ? 1u : 0u;
            state.cfg_tries = 0u;
            state.phase = state.service ? PH_SRV_CLEAR : PH_UPDATE;
            return 1;
        }
        state.want = ev.value;
        state.failed = 0u;
        state.load_target = ev.value;
        state.short_file = 0u;
        wav_reset(&state.wav);
        state.phase = PH_FILE_BIND;
        return 1;
    }
    case PH_POLL_SILENT: {
        if (reply->result == FX_EMPTY) {
            state.phase = PH_POLL;
            return 1;
        }
        if (reply->result != FX_OK) return 0;
        FxZ63Menu2Event ev;
        if (reply->bytes != sizeof(ev)) return 0;
        copy_bytes(&ev, reply->data, sizeof(ev));
        if (ev.handle != state.silent_row || ev.reserved || ev.event != 1u || ev.value > 1u)
            return 0;
        if (ev.value == state.silent_sound && !state.silent_failed) {
            state.phase = PH_POLL;
            return 1;
        }
        state.silent_candidate = ev.value;
        state.silent_failed = 0u;
        if (state.service) {
            state.phase = PH_SILENT_SET;
        } else if (state.silent_candidate) {
            state.open_for_silent = 1u;
            state.phase = PH_SRV_OPEN;
        } else {
            state.silent_sound = 0u;
            state.cfg_dirty = state.cfg && !state.restoring ? 1u : state.cfg_dirty;
            state.cfg_tries = 0u;
            state.phase = PH_UPDATE_SILENT;
        }
        return 1;
    }
    case PH_FILE_BIND:
        if (reply->result != FX_OK || !reply->value[0]) {
            load_failed();
            return 1;
        }
        state.file = reply->value[0];
        state.phase = PH_FILE_OPEN;
        return 1;
    case PH_FILE_OPEN:
        if (reply->result != FX_OK || !reply->value[0]) {
            if (state.short_dir && !state.short_file) {
                state.short_file = 1u;
                state.phase = PH_FILE_OPEN;
                return 1;
            }
            wav_fail(&state.wav);
            state.phase = PH_FILE_UNBIND;
            return 1;
        }
        state.file_handle = (uint32_t)reply->value[0];
        state.phase = PH_FILE_READ;
        return 1;
    case PH_FILE_READ:
        if (reply->result == FX_OK && reply->bytes > FX_SERVICE_BYTES) return 0;
        if (reply->result == FX_OK && reply->bytes) {
            wav_feed(&state.wav, reply->data, reply->bytes);
            if (state.wav.state == WS_DONE || state.wav.state == WS_FAIL) state.phase = PH_FILE_CLOSE;
            return 1;
        }
        /* Zero bytes at the end of the file: a data chunk cut short is accepted if it has audio. */
        if (reply->result == FX_OK && state.wav.state == WS_DATA && state.wav.out_bytes >= 8u)
            wav_finish(&state.wav);
        else
            wav_fail(&state.wav);
        state.phase = PH_FILE_CLOSE;
        return 1;
    case PH_FILE_CLOSE:
        state.phase = PH_FILE_UNBIND;
        return 1;
    case PH_FILE_UNBIND:
        state.file = 0u;
        state.file_handle = 0u;
        if (state.wav.state == WS_DONE && state.wav.out_bytes >= 8u) {
            state.truncated = state.wav.truncated ? 1u : 0u;
            state.volume_job = VOL_PUBLISH;
            state.volume_candidate = state.volume;
            state.phase = state.service ? PH_VOL_SET : PH_SRV_OPEN;
        } else {
            load_failed();
        }
        return 1;
    case PH_SRV_OPEN:
        if (reply->result != FX_OK || !reply->value[0]) {
            if (state.open_for_silent) {
                state.open_for_silent = 0u;
                silent_failed_finish();
            } else {
                load_failed();
            }
            return 1;
        }
        state.service = reply->value[0];
        if (state.open_for_silent) {
            state.open_for_silent = 0u;
            state.phase = PH_SILENT_SET;
        } else {
            state.volume_job = VOL_PUBLISH;
            state.volume_candidate = state.volume;
            state.phase = PH_VOL_SET;
        }
        return 1;
    case PH_SRV_PUBLISH:
        if (reply->result != FX_OK) {
            load_failed();
            return 1;
        }
        state.phase = PH_SRV_QUERY;
        return 1;
    case PH_SRV_QUERY: {
        /* Confirm the camera really applied this sound before the menu shows its name. */
        WavsStatus st;
        if (reply->result != FX_OK || reply->bytes != sizeof(st)) {
            load_failed();
            return 1;
        }
        copy_bytes(&st, reply->data, sizeof(st));
        if (st.v1.configured != 1u || st.v1.allowed != 1u || st.v1.selected != 1u ||
            st.v1.active != 1u || st.reason != WAVS_READY || st.play != WAVS_AT_ONCE) {
            load_failed();
            return 1;
        }
        state.phase = PH_SRV_PREVIEW;
        return 1;
    }
    case PH_SRV_PREVIEW:
        /* The sound is active already; a Port that cannot audition does not undo the choice. */
        if (!state.restoring && state.cfg) {
            state.cfg_dirty = 1u;
            state.cfg_tries = 0u;
        }
        state.want = state.load_target;
        state.active = state.load_target;
        state.failed = 0u;
        if (state.restore_silent) {
            /* The main list must show the restored slot before PH_UPDATE
             * enables the independent silent-mode row. */
            state.phase = PH_UPDATE;
        } else {
            state.restoring = 0u;
            state.phase = PH_UPDATE;
        }
        return 1;
    case PH_SRV_CLEAR:
        state.phase = (state.service && !state.silent_sound) ? PH_SRV_CLOSE : PH_UPDATE;
        return 1;
    case PH_SRV_CLOSE:
        if (reply->result != FX_OK) return 0;
        state.service = 0u;
        if (state.close_for_silent) {
            state.close_for_silent = 0u;
            state.phase = PH_UPDATE_SILENT;
        } else {
            state.phase = PH_UPDATE;
        }
        return 1;
    case PH_VOL_SET:
        if (!volume_reply_valid(reply, state.volume_candidate)) {
            load_failed();
            return 1;
        }
        state.phase = PH_VOL_GET;
        return 1;
    case PH_VOL_GET:
        if (volume_reply_valid(reply, state.volume_candidate)) {
            if (state.volume_job == VOL_UI) {
                state.volume = state.volume_candidate;
                state.cfg_dirty = state.cfg ? 1u : 0u;
                state.cfg_tries = 0u;
                state.phase = PH_VOL_PREVIEW;
            } else {
                state.phase = PH_SRV_PUBLISH;
            }
            return 1;
        }
        if (state.volume_job == VOL_UI) {
            state.volume_failed = 1u;
            state.phase = PH_VOL_ROLLBACK;
        } else {
            load_failed();
        }
        return 1;
    case PH_VOL_ROLLBACK:
        if (volume_reply_valid(reply, state.volume)) {
            state.phase = PH_UPDATE;
        } else {
            load_failed();
        }
        return 1;
    case PH_VOL_PREVIEW:
        /* SET and GET already confirmed the new level; an unavailable audition does not undo it. */
        state.phase = PH_UPDATE;
        return 1;
    case PH_SILENT_SET:
        if (!silent_reply_valid(reply, state.silent_candidate)) {
            silent_failed_finish();
            return 1;
        }
        state.phase = PH_SILENT_GET;
        return 1;
    case PH_SILENT_GET:
        if (!silent_reply_valid(reply, state.silent_candidate)) {
            silent_failed_finish();
            return 1;
        }
        state.silent_sound = state.silent_candidate;
        if (!state.restoring && state.cfg) {
            state.cfg_dirty = 1u;
            state.cfg_tries = 0u;
        }
        state.restoring = 0u;
        if (state.silent_sound) {
            state.phase = PH_SILENT_PREVIEW;
        } else if (!state.active && state.service) {
            state.close_for_silent = 1u;
            state.phase = PH_SRV_CLOSE;
        } else {
            state.phase = PH_UPDATE_SILENT;
        }
        return 1;
    case PH_SILENT_PREVIEW:
        state.phase = PH_UPDATE_SILENT;
        return 1;
    case PH_UPDATE_SILENT:
        if (reply->result != FX_OK) return 0;
        state.phase = PH_POLL;
        return 1;
    }
    return 0;
}

/* STOP may clear the last reply before entry. Do not wait for it or replay
 * an outstanding mutation. Close known bindings, then drain the priority
 * queue. The Port owns final detach/panic even if the grace window expires. */
static FxResult stop(const FxServiceModule *api) {
    state.stopping = 1u;
    state.client.pending = 0u;
    uint64_t handle = 0u;
    if (state.service) {
        handle = state.service;
        state.service = 0u;
    } else if (state.file) {
        handle = state.file;
        state.file = 0u;
    } else if (state.cfg) {
        handle = state.cfg;
        state.cfg = 0u;
        state.cfg_file = 0u;
    } else if (state.menu) {
        handle = state.menu;
        state.menu = 0u;
    }
    if (!handle) return fx_sdk_submit(&state.client, api, FX_S_EVENT, 0, 0, 0);
    return fx_sdk_platform(&state.client, api, FX_BIND_CLOSE, handle, 0, 0, 0, 0);
}

int fenestra_module_entry(const FxModuleServices *base) {
    if (!base || base->bytes != sizeof(FxServiceModule) || base->abi != FX_ABI) return 1;
    const FxServiceModule *api = (const FxServiceModule *)base;
    if (!api->exchange || api->service_abi != FX_SERVICE_ABI || !api->owner || !api->generation)
        return 2;
    if (!state.owner) {
        state.owner = api->owner;
        state.generation = api->generation;
    }
    if (api->owner != state.owner || api->generation != state.generation) return 3;
    if (api->event == FX_EVENT_STOP || state.stopping) return stop(api) == FX_OK ? 0 : 4;
    if (state.client.pending) {
        FxServiceReply reply;
        FxResult rc = fx_sdk_take(&state.client, api, &reply);
        if (rc == FX_BUSY) return 0;
        if (rc != FX_OK || !consume(&reply)) return 5;
    }
    return submit(api) == FX_OK ? 0 : 6;
}
