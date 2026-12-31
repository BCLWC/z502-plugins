/* Auto-scanning SD-card shutter sound plugin.
 *
 * Scans <boot>:\FENESTRA\SND\ (and <boot>:\FENESTRA\SHUTTER_SOUND\ for backward
 * compatibility) through Core's standard card.files directory enumeration API
 * (FX_FILE_DIRECTORY_OPEN / NEXT / CLOSE) — no PLAYLIST.TXT or fixed SHUT1..8
 * filenames required. Discovered .WAV files (up to 60, sorted alphabetically)
 * appear directly in a paginated choice list:
 *   0                Off (or localized failure reason)
 *   1 .. file_count  Discovered WAV filename stems (or empty-folder hint if 0)
 *   last             Live volume 1..5
 *
 * Decodes 8/16/24/32-bit PCM, 32-bit IEEE float, and WAVE_FORMAT_EXTENSIBLE
 * WAV files (mono/stereo, 8..192 kHz) into 48 kHz stereo 16-bit PCM using pure
 * integer math, publishes to camera.photo.wav_shutter, persists selection by
 * filename hash in SHUTTR.CFG, and supports independent Silent Mode E-shutter
 * sound (Z8-style). */
#include "plugin.h"
#include "port_wav_shutter.h"

#define WAV_RATE 48000u
#define WAV_MAX_PCM FX_Z502_WAV_MAX_PCM_BYTES
/* card.files FX_FILE_READ cap is FX_SERVICE_BYTES - sizeof(FxFileRequest) = 688 B.
 * 672 is <= 688 and an exact multiple of 2, 3, 4, 6, and 8 bytes/frame. */
#define WAV_CHUNK 672u
#define WAV_PCM_CHUNK 512u
#define WAV_PCM_BUF 2048u
#define WAV_MAX_SKIP 1048576u
#define WAV_FRAMES_MAX (WAV_MAX_PCM / 4u)
#define WAV_MAX_FILES 60u
#define WAV_LABEL_CHARS 21u
#define WAV_NAME_CHARS 48u
#define WAV_DIR_COUNT 2u

_Static_assert(WAV_CHUNK <= FX_SERVICE_BYTES - sizeof(FxFileRequest),
               "WAV_CHUNK fits card.files FX_FILE_READ");
_Static_assert(WAV_MAX_FILES + 2u <= FX_Z63_MENU2_LIST_MAX,
               "Off + WAV_MAX_FILES + Volume fits MENU2 list");

/* Localized menu strings from plugins/shutter/module.c. */
extern const uint16_t wav_title_zh[FX_Z63_MENU2_TEXT_UTF16];
extern const uint16_t wav_help_zh[FX_Z63_MENU2_HELP_UTF16];
extern const uint16_t wav_off_failed[FX_Z63_MENU2_OPTION_UTF16];
extern const uint16_t wav_off_read_failed[FX_Z63_MENU2_OPTION_UTF16];
extern const uint16_t wav_off_bad_format[FX_Z63_MENU2_OPTION_UTF16];
extern const uint16_t wav_no_files[FX_Z63_MENU2_LIST_LABEL_UTF16];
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

static const char *const k_scan_dirs[WAV_DIR_COUNT] = {"SND", "SHUTTER_SOUND"};

enum Phase {
    PH_MENU, PH_REGISTER, PH_REGISTER_SILENT,
    PH_CFG_BIND,
    PH_DIR_OPEN, PH_DIR_NEXT, PH_DIR_CLOSE,
    PH_CFG_RD_OPEN, PH_CFG_RD_READ, PH_CFG_RD_CLOSE,
    PH_UPDATE, PH_POLL, PH_POLL_SILENT,
    PH_FILE_OPEN, PH_FILE_READ, PH_FILE_CLOSE,
    PH_SRV_OPEN, PH_SRV_STREAM_BEGIN, PH_SRV_STREAM_CHUNK, PH_SRV_STREAM_COMMIT,
    PH_SRV_QUERY, PH_SRV_PREVIEW, PH_SRV_CLEAR, PH_SRV_CLOSE,
    PH_VOL_SET, PH_VOL_GET, PH_VOL_ROLLBACK, PH_VOL_PREVIEW,
    PH_SILENT_SET, PH_SILENT_GET, PH_SILENT_PREVIEW, PH_UPDATE_SILENT,
    PH_CFG_WR_OPEN, PH_CFG_WRITE, PH_CFG_WR_CLOSE
};

enum FailKind { FAIL_NONE = 0u, FAIL_SERVICE = 1u, FAIL_READ = 2u, FAIL_FORMAT = 3u };
enum VolumeJob { VOL_NONE, VOL_PUBLISH, VOL_UI, VOL_SILENT };
enum WavState { WS_RIFF, WS_CHUNK, WS_FMT, WS_SKIP, WS_DATA, WS_DONE, WS_FAIL };
enum WavFormat { WF_NONE = 0u, WF_PCM = 1u, WF_FLOAT = 3u };

typedef struct {
    uint32_t state, have, need, skip_left, data_left;
    uint8_t acc[40];              /* fits 40-byte WAVE_FORMAT_EXTENSIBLE fmt chunk */
    uint8_t carry[8];             /* bytes of a frame left over by a short read (max 8 B) */
    uint32_t carry_n;
    uint32_t format, channels, rate, bits, frame_bytes;
    int have_fmt, truncated;
    /* Linear integer resampler towards 48 kHz: output frame i sits at pos_scaled / WAV_RATE
     * input frames, blended between the frame at in_idx and the next one. */
    uint64_t pos_scaled;
    uint32_t in_idx, out_frames, out_bytes;
    int32_t prev_l, prev_r;
    int have_prev;
} Wav;

/* One independent state machine per WLM. Never keep pointers into a reply. */
static struct {
    FxSdkClient client;
    enum Phase phase;
    uint64_t menu, service, cfg, cfg_file, dir_handle, wav_file;
    uint32_t owner, generation, row, silent_row, want, load_target, retries, stopping, failed, truncated;
    uint32_t cfg_dirty, cfg_tries, cfg_failed, restoring, restore_silent, have_restore, booted;
    uint32_t restore_v[3];
    uint32_t active, file_count, volume, volume_candidate, volume_failed;
    uint32_t silent_sound, silent_candidate, silent_failed, open_for_silent, close_for_silent;
    uint32_t lost, rebuilt, refresh_silent, silent_kept;
    uint32_t scan_dir_idx, list_offset, read_err;
    uint32_t stream_open, open_for_stream, lost_close_file, fail_after_close, pcm_len, pcm_sending;
    enum VolumeJob volume_job;
    char names[WAV_MAX_FILES][WAV_NAME_CHARS + 1u];
    uint8_t dirs[WAV_MAX_FILES];  /* 0 = SND, 1 = SHUTTER_SOUND */
    Wav wav;
} state;
static uint8_t s_pcm_out[WAV_PCM_BUF];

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

static int name_eq_ci(const char *a, const char *b) {
    for (uint32_t i = 0u; i <= WAV_NAME_CHARS; ++i) {
        if (ascii_lower((uint8_t)a[i]) != ascii_lower((uint8_t)b[i])) return 0;
        if (!a[i]) return 1;
    }
    return 0;
}

static int name_cmp_ci(const char *a, const char *b) {
    for (uint32_t i = 0u; i <= WAV_NAME_CHARS; ++i) {
        const uint8_t ca = ascii_lower((uint8_t)a[i]);
        const uint8_t cb = ascii_lower((uint8_t)b[i]);
        if (ca != cb) return ca < cb ? -1 : 1;
        if (!ca) return 0;
    }
    return 0;
}

/* Stable non-zero FNV-1a key of lowercase filename for SHUTTR.CFG persistence.
 * Always > WAV_MAX_FILES so it never collides with 0 (Off) or legacy 1..60 indices. */
static uint32_t wav_name_key(const char *name) {
    uint32_t h = 2166136261u;
    for (; name && *name; ++name) {
        h ^= ascii_lower((uint8_t)*name);
        h *= 16777619u;
    }
    if (h <= WAV_MAX_FILES) h |= UINT32_C(0x80000000);
    return h;
}

static int is_dos_reserved(const char *name, uint32_t len) {
    uint32_t stem = 0u;
    while (stem < len && name[stem] != '.') ++stem;
    while (stem && name[stem - 1u] == ' ') --stem;
    if (stem < 3u || stem > 4u) return 0;
    uint8_t low[4];
    for (uint32_t i = 0u; i < stem; ++i) low[i] = ascii_lower((uint8_t)name[i]);
    if (stem == 3u)
        return (low[0] == 'c' && low[1] == 'o' && low[2] == 'n') ||
               (low[0] == 'p' && low[1] == 'r' && low[2] == 'n') ||
               (low[0] == 'a' && low[1] == 'u' && low[2] == 'x') ||
               (low[0] == 'n' && low[1] == 'u' && low[2] == 'l');
    return ((low[0] == 'c' && low[1] == 'o' && low[2] == 'm') ||
            (low[0] == 'l' && low[1] == 'p' && low[2] == 't')) &&
           low[3] >= '1' && low[3] <= '9';
}

/* Validate one directory entry returned by card.files FX_FILE_DIRECTORY_NEXT.
 * Accepts any openable ASCII .wav filename (including internal spaces) up to
 * WAV_NAME_CHARS bytes, skipping directories, empty files, and dotfiles (._*). */
static int accept_dirent(const FxFileDirectoryEntry *de, char out[WAV_NAME_CHARS + 1u]) {
    if (!de || (de->attributes & 0x10u) != 0u || !de->bytes) return 0;
    uint32_t len = 0u;
    while (len < 255u && de->name[len]) {
        const uint16_t u = de->name[len];
        if (len >= WAV_NAME_CHARS) return 0;
        if (u < 0x20u || u > 0x7eu || u == '/' || u == '\\' || u == ':' || u == '*' ||
            u == '?' || u == '"' || u == '<' || u == '>' || u == '|')
            return 0;
        out[len++] = (char)u;
    }
    if (len < 5u || out[0] == '.' || out[len - 1u] == ' ' || out[len - 1u] == '.') return 0;
    if (out[len - 4u] != '.' || ascii_lower((uint8_t)out[len - 3u]) != 'w' ||
        ascii_lower((uint8_t)out[len - 2u]) != 'a' || ascii_lower((uint8_t)out[len - 1u]) != 'v')
        return 0;
    if (is_dos_reserved(out, len)) return 0;
    out[len] = 0;
    return 1;
}

static void record_discovered(const char name[WAV_NAME_CHARS + 1u], uint8_t dir_idx) {
    if (state.file_count >= WAV_MAX_FILES) return;
    for (uint32_t i = 0u; i < state.file_count; ++i)
        if (name_eq_ci(state.names[i], name)) return;
    copy_bytes(state.names[state.file_count], name, WAV_NAME_CHARS + 1u);
    state.dirs[state.file_count] = dir_idx;
    ++state.file_count;
}

static void sort_discovered(void) {
    for (uint32_t i = 1u; i < state.file_count; ++i) {
        char tmp[WAV_NAME_CHARS + 1u];
        copy_bytes(tmp, state.names[i], sizeof(tmp));
        const uint8_t tmp_dir = state.dirs[i];
        uint32_t j = i;
        while (j > 0u && name_cmp_ci(state.names[j - 1u], tmp) > 0) {
            copy_bytes(state.names[j], state.names[j - 1u], sizeof(tmp));
            state.dirs[j] = state.dirs[j - 1u];
            --j;
        }
        copy_bytes(state.names[j], tmp, sizeof(tmp));
        state.dirs[j] = tmp_dir;
    }
}

/* Pure integer IEEE-754 binary32 -> signed 16-bit PCM (no FPU/soft-float). */
static int32_t f32_to_s16(uint32_t bits) {
    const uint32_t sign = bits >> 31u;
    const uint32_t exp = (bits >> 23u) & 0xffu;
    const uint32_t frac = bits & 0x7fffffu;
    if (exp == 0xffu) {
        if (frac) return 0; /* NaN */
        return sign ? -32768 : 32767; /* +/-Inf */
    }
    const int32_t e = (int32_t)exp - 127;
    if (e >= 0) return sign ? -32768 : 32767;
    if (e < -15) return 0;
    const uint32_t mant = 0x800000u | frac;
    const uint32_t shift = (uint32_t)(8 - e); /* 9..23 */
    const int32_t mag = (int32_t)(mant >> shift);
    return sign ? -mag : mag;
}

static int32_t decode_channel(const uint8_t *p, uint32_t format, uint32_t bits) {
    if (format == WF_FLOAT && bits == 32u) return f32_to_s16(le32(p));
    if (bits == 8u) return ((int32_t)p[0] - 128) * 256;
    if (bits == 16u) return (int16_t)(uint16_t)le16(p);
    if (bits == 24u) {
        const uint32_t raw = (uint32_t)p[0] | ((uint32_t)p[1] << 8u) | ((uint32_t)p[2] << 16u);
        return (int16_t)(uint16_t)(raw >> 8u);
    }
    if (bits == 32u) return (int16_t)(uint16_t)(le32(p) >> 16u);
    return 0;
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
    uint8_t *d = s_pcm_out + state.pcm_len;
    d[0] = (uint8_t)(l & 0xff);
    d[1] = (uint8_t)((l >> 8) & 0xff);
    d[2] = (uint8_t)(r & 0xff);
    d[3] = (uint8_t)((r >> 8) & 0xff);
    state.pcm_len += 4u;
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

/* Hold the last frame across the final interval for non-48 kHz sources. */
static void wav_finish(Wav *w) {
    if (w->state == WS_DATA && w->rate && w->rate != WAV_RATE && w->have_prev)
        wav_frame(w, w->prev_l, w->prev_r);
    w->state = WS_DONE;
}

/* One complete input frame; at the end of the data chunk the tail is finished. */
static void wav_sample(Wav *w, const uint8_t *p, uint32_t fb) {
    const uint32_t cb = w->bits / 8u;
    const int32_t l = decode_channel(p, w->format, w->bits);
    const int32_t r = w->channels == 2u ? decode_channel(p + cb, w->format, w->bits) : l;
    w->data_left -= fb;
    wav_frame(w, l, r);
    if (!w->data_left && w->state == WS_DATA) wav_finish(w);
}

static void wav_reset(Wav *w) {
    zero_bytes(w, sizeof(*w));
    state.pcm_len = 0u;
    state.pcm_sending = 0u;
    state.stream_open = 0u;
    state.open_for_stream = 0u;
    state.fail_after_close = 0u;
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
        const uint32_t fb = w->frame_bytes;
        if (!fb) return 0u;
        const uint32_t room_frames = (WAV_PCM_BUF - state.pcm_len) / 4u;
        if (room_frames < 32u) return 0u;
        uint32_t max_in_frames = (uint32_t)(((uint64_t)(room_frames - 8u) * w->rate) / WAV_RATE);
        if (!max_in_frames) max_in_frames = 1u;
        uint32_t cap = max_in_frames * fb;
        if (cap > WAV_CHUNK) cap = WAV_CHUNK;
        const uint32_t left = w->data_left < cap ? w->data_left : cap;
        return left - left % fb;
    }
    default:
        return 0u;
    }
}

static int parse_fmt_chunk(Wav *w) {
    static const uint8_t k_guid_tail[14] = {
        0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71
    };
    uint32_t tag = le16(w->acc);
    const uint32_t ch = le16(w->acc + 2u);
    const uint32_t rate = le32(w->acc + 4u);
    const uint32_t bits = le16(w->acc + 14u);
    if (tag == 0xfffeu) {
        if (w->need < 40u) return 0;
        for (uint32_t i = 0u; i < 14u; ++i)
            if (w->acc[26u + i] != k_guid_tail[i]) return 0;
        tag = le16(w->acc + 24u);
    }
    if ((ch != 1u && ch != 2u) || rate < 8000u || rate > 192000u) return 0;
    if (tag == WF_PCM) {
        if (bits != 8u && bits != 16u && bits != 24u && bits != 32u) return 0;
    } else if (tag == WF_FLOAT) {
        if (bits != 32u) return 0;
    } else {
        return 0;
    }
    w->have_fmt = 1;
    w->format = tag;
    w->channels = ch;
    w->rate = rate;
    w->bits = bits;
    w->frame_bytes = ch * (bits / 8u);
    return 1;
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
            const uint32_t fb = w->frame_bytes;
            if (w->carry_n) {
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
            if (n && w->state == WS_DATA) {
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
                const uint32_t capture = csz >= 40u ? 40u : 16u;
                w->skip_left = (csz - capture) + (csz & 1u);
                w->state = WS_FMT;
                w->need = capture;
            } else if (cid == 0x61746164u) { /* "data" */
                if (!w->have_fmt || csz < w->frame_bytes) {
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
            if (!parse_fmt_chunk(w)) {
                wav_fail(w);
                break;
            }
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

static FxResult cfg_call(const FxServiceModule *api, uint32_t command, uint64_t arg3,
                         const void *data, uint32_t bytes) {
    return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.cfg, command, arg3, data, bytes);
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

/* Total menu items:
 *   When file_count > 0: 0 = Off, 1..file_count = WAVs, file_count+1 = Volume.
 *   When file_count == 0: 0 = Off, 1 = empty-folder hint (click rescans), 2 = Volume. */
static uint32_t list_total_items(void) {
    return state.file_count ? (state.file_count + 2u) : 3u;
}

static const uint16_t *off_label_for(uint32_t failed) {
    if (failed == FAIL_READ) return wav_off_read_failed;
    if (failed == FAIL_FORMAT) return wav_off_bad_format;
    if (failed) return wav_off_failed;
    return wav_off;
}

static FxResult list_update_chunk(const FxServiceModule *api, uint32_t selected, uint32_t failed) {
    FxZ63Menu2ListChunk chunk = {0};
    const uint32_t total = list_total_items();
    const uint32_t offset = state.list_offset;
    if (total > FX_Z63_MENU2_LIST_MAX || selected >= total || offset >= total) return FX_ARGUMENT;
    uint32_t n = total - offset;
    if (n > FX_Z63_MENU2_LIST_CHUNK) n = FX_Z63_MENU2_LIST_CHUNK;
    chunk.handle = state.row;
    chunk.offset = offset;
    chunk.count = n;
    chunk.total = total;
    chunk.selected = selected;
    for (uint32_t j = 0u; j < n; ++j) {
        const uint32_t i = offset + j;
        chunk.labels[j][0] = i == selected ? '*' : ' ';
        chunk.labels[j][1] = ' ';
        uint16_t *label = chunk.labels[j] + 2u;
        if (!i) {
            copy_label(label, off_label_for(failed));
        } else if (state.file_count && i <= state.file_count) {
            file_label(label, i, i == selected && state.truncated);
        } else if (!state.file_count && i == 1u) {
            copy_label(label, wav_no_files);
        } else if (state.volume_failed) {
            copy_label(label, wav_volume_failed[state.volume - 1u]);
        } else {
            copy_label(label, wav_volume[state.volume - 1u]);
        }
    }
    return menu_call(api, FX_Z63_MENU2_LIST_SET, &chunk, sizeof(chunk));
}

static void begin_list_update(void) {
    state.list_offset = 0u;
    state.phase = PH_UPDATE;
}

/* After a failed load or publish: show Off (reason) once any open service is cleared. */
static void load_failed(uint32_t reason) {
    state.failed = reason ? reason : FAIL_SERVICE;
    state.truncated = 0u;
    state.want = 0u;
    state.active = 0u;
    state.volume_failed = 0u;
    state.restoring = 0u;
    state.restore_silent = 0u;
    state.cfg_dirty = 0u;
    state.cfg_tries = 0u;
    if (state.service) {
        state.phase = PH_SRV_CLEAR;
    } else {
        begin_list_update();
    }
}

/* Match persisted v[0] against discovered WAVs: supports both filename FNV-1a key
 * (> WAV_MAX_FILES) and legacy 1..N slot indices. */
static uint32_t resolve_saved_slot(uint32_t saved) {
    if (!saved || !state.file_count) return 0u;
    if (saved <= state.file_count) return saved;
    if (saved <= WAV_MAX_FILES) return 0u;
    for (uint32_t i = 0u; i < state.file_count; ++i)
        if (wav_name_key(state.names[i]) == saved) return i + 1u;
    return 0u;
}

static void wav_restore_apply(void) {
    const uint32_t active = resolve_saved_slot(state.restore_v[0]);
    state.volume = state.restore_v[1];
    state.restoring = 1u;
    state.restore_silent = state.restore_v[2] ? 1u : 0u;
    if (active && state.cfg) {
        state.want = active;
        state.load_target = active;
        state.failed = FAIL_NONE;
        state.read_err = 0u;
        wav_reset(&state.wav);
        state.phase = PH_FILE_OPEN;
    } else if (state.restore_silent) {
        state.silent_candidate = 1u;
        state.silent_failed = 0u;
        begin_list_update();
    } else {
        state.restoring = 0u;
        begin_list_update();
    }
}

/* The Fenestra master switch went off (FX_INTERRUPTED), or off and on again (FX_STALE): the Port has
 * dropped the sound, the volume and the silent mode sound, and Core returns the same dead handle until
 * it is closed. Close it and set up again what the user has chosen, including the choice just made. */
static int service_lost(const FxServiceReply *reply) {
    if (reply->result != FX_STALE && reply->result != FX_INTERRUPTED) return 0;
    const int volume = state.phase == PH_VOL_SET || state.phase == PH_VOL_GET;
    const int silent = state.phase == PH_SILENT_SET || state.phase == PH_SILENT_GET;
    const int load = state.phase == PH_SRV_STREAM_BEGIN || state.phase == PH_SRV_STREAM_CHUNK ||
                     state.phase == PH_SRV_STREAM_COMMIT || state.phase == PH_SRV_QUERY ||
                     state.phase == PH_SRV_PREVIEW || (volume && state.volume_job == VOL_PUBLISH);
    if (!volume && !silent && !load && state.phase != PH_SRV_CLEAR && state.phase != PH_VOL_ROLLBACK &&
        state.phase != PH_VOL_PREVIEW && state.phase != PH_SILENT_PREVIEW) return 0;
    state.restore_v[0] = load ? state.load_target : state.active;
    state.restore_v[1] = volume ? state.volume_candidate : state.volume;
    state.restore_v[2] = silent ? state.silent_candidate : (state.silent_sound | state.restore_silent);
    /* If it cannot be set up again, the record still says On: the user did not turn it off. */
    state.silent_kept = (state.silent_kept | state.silent_sound | state.restore_silent) &&
                        (!silent || state.silent_candidate);
    /* PH_SRV_CLEAR also ends a failed load, which must not replace the saved choice. */
    if (state.phase != PH_SRV_CLEAR && !state.restoring && state.cfg) {
        state.cfg_dirty = 1u;
        state.cfg_tries = 0u;
    }
    state.active = 0u;
    state.silent_sound = 0u;
    state.restore_silent = 0u;
    state.stream_open = 0u;
    state.pcm_len = 0u;
    state.refresh_silent = 1u;
    state.lost = 1u;
    if (state.wav_file) {
        state.lost_close_file = 1u;
        state.phase = PH_FILE_CLOSE;
    } else {
        state.phase = PH_SRV_CLOSE;
    }
    return 1;
}

static void lost_service_closed(void) {
    state.lost = 0u;
    if (!state.rebuilt) {
        state.rebuilt = 1u;
        wav_restore_apply();
        return;
    }
    /* Lost again before the next menu choice: stay Off and keep the saved choice. */
    state.silent_failed = state.silent_kept;
    load_failed(FAIL_SERVICE);
}

static void build_wav_rel_path(char out[64], uint32_t choice) {
    zero_bytes(out, 64u);
    const char *dir = k_scan_dirs[state.dirs[choice - 1u] ? 1u : 0u];
    const char *name = state.names[choice - 1u];
    uint32_t pos = 0u;
    for (uint32_t i = 0u; dir[i] && pos + 2u < 64u; ++i) out[pos++] = dir[i];
    out[pos++] = '/';
    for (uint32_t i = 0u; name[i] && pos + 1u < 64u; ++i) out[pos++] = name[i];
    out[pos] = 0;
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
    case PH_CFG_BIND:
        return fx_sdk_open(&state.client, api, Z502_CFG_BINDING, Z502_CFG_VERSION);
    case PH_DIR_OPEN: {
        const char *dir = k_scan_dirs[state.scan_dir_idx];
        uint32_t len = 0u;
        while (dir[len]) ++len;
        return cfg_call(api, FX_FILE_DIRECTORY_OPEN, 0u, dir, len + 1u);
    }
    case PH_DIR_NEXT:
        return cfg_call(api, FX_FILE_DIRECTORY_NEXT, state.dir_handle, 0, 0u);
    case PH_DIR_CLOSE:
        return cfg_call(api, FX_FILE_DIRECTORY_CLOSE, state.dir_handle, 0, 0u);
    case PH_CFG_RD_OPEN: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.mode = FX_FILE_READ_ONLY;
        z502_cfg_name(&req, plugin.cfg);
        return cfg_call(api, FX_FILE_OPEN, 0u, &req, sizeof(req));
    }
    case PH_CFG_RD_READ: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = state.cfg_file;
        req.bytes = Z502_CFG_BYTES;
        return cfg_call(api, FX_FILE_READ, 0u, &req, sizeof(req));
    }
    case PH_CFG_RD_CLOSE: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = state.cfg_file;
        return cfg_call(api, FX_FILE_CLOSE, 0u, &req, sizeof(req));
    }
    case PH_UPDATE:
        return list_update_chunk(api, state.active, state.failed);
    case PH_POLL: {
        FxZ63MenuHandle handle = {state.row, 0u};
        return menu_call(api, FX_Z63_MENU2_EVENT, &handle, sizeof(handle));
    }
    case PH_POLL_SILENT: {
        FxZ63MenuHandle handle = {state.silent_row, 0u};
        return menu_call(api, FX_Z63_MENU2_EVENT, &handle, sizeof(handle));
    }
    case PH_FILE_OPEN: {
        FxFileRequest req;
        zero_bytes(&req, sizeof(req));
        req.mode = FX_FILE_READ_ONLY;
        build_wav_rel_path(req.name, state.load_target);
        return cfg_call(api, FX_FILE_OPEN, 0u, &req, sizeof(req));
    }
    case PH_FILE_READ: {
        if (state.pcm_len >= WAV_PCM_CHUNK) {
            if (state.stream_open) state.phase = PH_SRV_STREAM_CHUNK;
            else if (state.service) state.phase = PH_SRV_STREAM_BEGIN;
            else { state.open_for_stream = 1u; state.phase = PH_SRV_OPEN; }
            return submit(api);
        }
        const uint32_t want = wav_want(&state.wav);
        if (!want) {
            wav_finish(&state.wav);
            if (state.pcm_len && state.wav.out_bytes >= 8u) {
                if (state.stream_open) state.phase = PH_SRV_STREAM_CHUNK;
                else if (state.service) state.phase = PH_SRV_STREAM_BEGIN;
                else { state.open_for_stream = 1u; state.phase = PH_SRV_OPEN; }
                return submit(api);
            }
            state.phase = PH_FILE_CLOSE;
        } else {
            FxFileRequest req;
            zero_bytes(&req, sizeof(req));
            req.handle = state.wav_file;
            req.bytes = want;
            return cfg_call(api, FX_FILE_READ, 0u, &req, sizeof(req));
        }
        /* fall through */
    }
    case PH_FILE_CLOSE: {
        FxFileRequest req;
        zero_bytes(&req, sizeof(req));
        req.handle = state.wav_file;
        return cfg_call(api, FX_FILE_CLOSE, 0u, &req, sizeof(req));
    }
    case PH_SRV_OPEN:
        return fx_sdk_open(&state.client, api, plugin.service, plugin.version);
    case PH_SRV_STREAM_BEGIN: {
        FxZ63WavStreamBegin beg = {1u, WAV_RATE, 2u, 4u, WAVS_AT_ONCE, 0u};
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.service,
                               FX_Z63_WAV_OP_STREAM_BEGIN, 0, &beg, sizeof(beg));
    }
    case PH_SRV_STREAM_CHUNK: {
        const uint32_t send = state.pcm_len > WAV_PCM_CHUNK ? WAV_PCM_CHUNK : state.pcm_len;
        state.pcm_sending = send;
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.service,
                               FX_Z63_WAV_OP_STREAM_CHUNK, 0, s_pcm_out, send);
    }
    case PH_SRV_STREAM_COMMIT:
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.service,
                               FX_Z63_WAV_OP_STREAM_COMMIT, 0, 0, 0);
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
    case PH_CFG_WR_OPEN: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.mode = FX_FILE_WRITE_TRUNCATE;
        z502_cfg_name(&req, plugin.cfg);
        return cfg_call(api, FX_FILE_OPEN, 0u, &req, sizeof(req));
    }
    case PH_CFG_WRITE: {
        Z502CfgWrite w;
        z502_cfg_zero(&w, sizeof(w));
        w.req.handle = state.cfg_file;
        w.req.bytes = Z502_CFG_BYTES;
        const uint32_t key = state.active ? wav_name_key(state.names[state.active - 1u]) : 0u;
        z502_cfg_encode(w.record, plugin.cfg, key, state.volume, state.silent_sound | state.silent_kept);
        return cfg_call(api, FX_FILE_WRITE, 0u, &w, sizeof(w));
    }
    case PH_CFG_WR_CLOSE: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = state.cfg_file;
        return cfg_call(api, FX_FILE_CLOSE, 0u, &req, sizeof(req));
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

static void finish_dir_scan(void) {
    sort_discovered();
    if (!state.booted) {
        state.booted = 1u;
        state.phase = PH_CFG_RD_OPEN;
    } else {
        begin_list_update();
    }
}

static void finish_srv_load(void) {
    if (!state.restoring && state.cfg) {
        state.cfg_dirty = 1u;
        state.cfg_tries = 0u;
    }
    state.want = state.load_target;
    state.active = state.load_target;
    state.failed = FAIL_NONE;
    if (!state.restore_silent) state.restoring = 0u;
    begin_list_update();
}

static int consume(const FxServiceReply *reply) {
    if (reply->result == FX_BUSY && state.retries++ < 3u) return 1;
    state.retries = 0u;
    if (service_lost(reply)) return 1;
    switch (state.phase) {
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
        state.phase = PH_CFG_BIND;
        return 1;
    case PH_CFG_BIND:
        if (reply->result == FX_OK && reply->value[0]) {
            state.cfg = reply->value[0];
            state.file_count = 0u;
            state.scan_dir_idx = 0u;
            state.phase = PH_DIR_OPEN;
        } else {
            state.cfg = 0u;
            state.file_count = 0u;
            state.booted = 1u;
            begin_list_update();
        }
        return 1;
    case PH_DIR_OPEN:
        if (reply->result == FX_OK && reply->value[0]) {
            state.dir_handle = reply->value[0];
            state.phase = PH_DIR_NEXT;
            return 1;
        }
        if (++state.scan_dir_idx < WAV_DIR_COUNT) {
            state.phase = PH_DIR_OPEN;
        } else {
            finish_dir_scan();
        }
        return 1;
    case PH_DIR_NEXT:
        if (reply->result == FX_OK && reply->bytes == sizeof(FxFileDirectoryEntry)) {
            FxFileDirectoryEntry de;
            copy_bytes(&de, reply->data, sizeof(de));
            char name[WAV_NAME_CHARS + 1u];
            if (accept_dirent(&de, name)) record_discovered(name, (uint8_t)state.scan_dir_idx);
            if (state.file_count >= WAV_MAX_FILES) state.phase = PH_DIR_CLOSE;
            return 1;
        }
        state.phase = PH_DIR_CLOSE;
        return 1;
    case PH_DIR_CLOSE:
        state.dir_handle = 0u;
        if (state.file_count < WAV_MAX_FILES && ++state.scan_dir_idx < WAV_DIR_COUNT) {
            state.phase = PH_DIR_OPEN;
        } else {
            finish_dir_scan();
        }
        return 1;
    case PH_CFG_RD_OPEN:
        if (reply->result == FX_OK && reply->value[0]) {
            state.cfg_tries = 0u;
            state.cfg_file = reply->value[0];
            state.phase = PH_CFG_RD_READ;
        } else if (reply->result != FX_EMPTY && state.cfg_tries < 4u) {
            ++state.cfg_tries;
        } else {
            state.cfg_tries = 0u;
            begin_list_update();
        }
        return 1;
    case PH_CFG_RD_READ: {
        uint32_t v[3] = {0u, 0u, 0u};
        if (reply->result == FX_OK && reply->bytes <= FX_SERVICE_BYTES &&
            z502_cfg_decode(reply->data, reply->bytes, plugin.cfg, v) &&
            v[1] >= 1u && v[1] <= FX_Z502_WAV_VOLUME_MAX && v[2] <= 1u) {
            state.restore_v[0] = v[0];
            state.restore_v[1] = v[1];
            state.restore_v[2] = v[2];
            state.have_restore = 1u;
        }
        state.phase = PH_CFG_RD_CLOSE;
        return 1;
    }
    case PH_CFG_RD_CLOSE:
        state.cfg_file = 0u;
        if (state.have_restore) {
            state.have_restore = 0u;
            wav_restore_apply();
        } else {
            begin_list_update();
        }
        return 1;
    case PH_CFG_WR_OPEN:
        if (reply->result == FX_OK && reply->value[0]) {
            state.cfg_file = reply->value[0];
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
    case PH_UPDATE: {
        if (reply->result != FX_OK) return 0;
        const uint32_t total = list_total_items();
        state.list_offset += FX_Z63_MENU2_LIST_CHUNK;
        if (state.list_offset < total) return 1;
        state.list_offset = 0u;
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
            state.phase = state.refresh_silent ? PH_UPDATE_SILENT : PH_POLL;
        }
        return 1;
    }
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
        const uint32_t total = list_total_items();
        const uint32_t volume_choice = total - 1u;
        if (ev.handle != state.row || ev.reserved || ev.event != 1u || ev.value >= total)
            return 0;
        state.rebuilt = 0u;
        if (ev.value == volume_choice) {
            state.volume_candidate = state.volume >= FX_Z502_WAV_VOLUME_MAX ? 1u : state.volume + 1u;
            state.volume_failed = 0u;
            state.failed = FAIL_NONE;
            if (state.service) {
                state.volume_job = VOL_UI;
                state.phase = PH_VOL_SET;
            } else {
                state.volume = state.volume_candidate;
                state.cfg_dirty = state.cfg ? 1u : 0u;
                state.cfg_tries = 0u;
                begin_list_update();
            }
            return 1;
        }
        /* Empty-folder hint clicked: trigger a fresh folder rescan. */
        if (!state.file_count && ev.value == 1u) {
            if (state.cfg) {
                state.file_count = 0u;
                state.scan_dir_idx = 0u;
                state.phase = PH_DIR_OPEN;
            } else {
                begin_list_update();
            }
            return 1;
        }
        if (ev.value == state.active) return 1;
        state.truncated = 0u;
        if (!ev.value) {
            state.want = 0u;
            state.active = 0u;
            state.failed = FAIL_NONE;
            state.cfg_dirty = state.cfg ? 1u : 0u;
            state.cfg_tries = 0u;
            if (state.service) state.phase = PH_SRV_CLEAR;
            else begin_list_update();
            return 1;
        }
        if (!state.cfg) {
            load_failed(FAIL_READ);
            return 1;
        }
        state.want = ev.value;
        state.failed = FAIL_NONE;
        state.read_err = 0u;
        state.load_target = ev.value;
        wav_reset(&state.wav);
        state.phase = PH_FILE_OPEN;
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
        state.rebuilt = 0u;
        if (ev.value == state.silent_sound && !state.silent_failed) {
            state.phase = PH_POLL;
            return 1;
        }
        state.silent_candidate = ev.value;
        state.silent_failed = 0u;
        if (!ev.value) state.silent_kept = 0u;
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
    case PH_FILE_OPEN:
        if (reply->result != FX_OK || !reply->value[0]) {
            load_failed(FAIL_READ);
            return 1;
        }
        state.wav_file = reply->value[0];
        state.phase = PH_FILE_READ;
        return 1;
    case PH_FILE_READ:
        if (reply->result == FX_OK && reply->bytes > FX_SERVICE_BYTES) return 0;
        if (reply->result == FX_OK && reply->bytes) {
            wav_feed(&state.wav, reply->data, reply->bytes);
            if (state.wav.state == WS_FAIL) {
                state.phase = PH_FILE_CLOSE;
            } else if (state.pcm_len >= WAV_PCM_CHUNK ||
                       (state.wav.state == WS_DONE && state.pcm_len && state.wav.out_bytes >= 8u)) {
                if (state.stream_open) state.phase = PH_SRV_STREAM_CHUNK;
                else if (state.service) state.phase = PH_SRV_STREAM_BEGIN;
                else { state.open_for_stream = 1u; state.phase = PH_SRV_OPEN; }
            } else if (state.wav.state == WS_DONE) {
                state.phase = PH_FILE_CLOSE;
            }
            return 1;
        }
        if (reply->result == FX_OK && state.wav.state == WS_DATA && state.wav.out_bytes >= 8u) {
            wav_finish(&state.wav);
            if (state.pcm_len) {
                if (state.stream_open) state.phase = PH_SRV_STREAM_CHUNK;
                else if (state.service) state.phase = PH_SRV_STREAM_BEGIN;
                else { state.open_for_stream = 1u; state.phase = PH_SRV_OPEN; }
                return 1;
            }
        } else {
            if (reply->result != FX_OK) state.read_err = 1u;
            wav_fail(&state.wav);
        }
        state.phase = PH_FILE_CLOSE;
        return 1;
    case PH_FILE_CLOSE:
        state.wav_file = 0u;
        if (state.lost_close_file) {
            state.lost_close_file = 0u;
            state.phase = PH_SRV_CLOSE;
        } else if (state.fail_after_close) {
            const uint32_t reason = state.fail_after_close;
            state.fail_after_close = 0u;
            load_failed(reason);
        } else if (state.wav.state == WS_DONE && state.wav.out_bytes >= 8u && state.stream_open) {
            state.truncated = state.wav.truncated ? 1u : 0u;
            state.volume_job = VOL_PUBLISH;
            state.volume_candidate = state.volume;
            state.phase = PH_VOL_SET;
        } else {
            load_failed(state.read_err ? FAIL_READ : FAIL_FORMAT);
        }
        return 1;
    case PH_SRV_OPEN:
        if (reply->result != FX_OK || !reply->value[0]) {
            if (state.open_for_silent) {
                state.open_for_silent = 0u;
                silent_failed_finish();
            } else {
                state.open_for_stream = 0u;
                if (state.wav_file) {
                    state.fail_after_close = FAIL_SERVICE;
                    state.phase = PH_FILE_CLOSE;
                } else {
                    load_failed(FAIL_SERVICE);
                }
            }
            return 1;
        }
        state.service = reply->value[0];
        if (state.open_for_silent) {
            state.open_for_silent = 0u;
            if (state.volume != FX_Z502_WAV_VOLUME_DEFAULT &&
                state.volume >= FX_Z502_WAV_VOLUME_MIN &&
                state.volume <= FX_Z502_WAV_VOLUME_MAX) {
                state.volume_job = VOL_SILENT;
                state.volume_candidate = state.volume;
                state.phase = PH_VOL_SET;
            } else {
                state.phase = PH_SILENT_SET;
            }
        } else if (state.open_for_stream) {
            state.open_for_stream = 0u;
            state.phase = PH_SRV_STREAM_BEGIN;
        } else {
            state.volume_job = VOL_PUBLISH;
            state.volume_candidate = state.volume;
            state.phase = PH_VOL_SET;
        }
        return 1;
    case PH_SRV_STREAM_BEGIN:
        if (reply->result != FX_OK) {
            if (state.wav_file) {
                state.fail_after_close = FAIL_SERVICE;
                state.phase = PH_FILE_CLOSE;
            } else {
                load_failed(FAIL_SERVICE);
            }
            return 1;
        }
        state.stream_open = 1u;
        state.phase = PH_SRV_STREAM_CHUNK;
        return 1;
    case PH_SRV_STREAM_CHUNK:
        if (reply->result != FX_OK) {
            state.stream_open = 0u;
            if (state.wav_file) {
                state.fail_after_close = FAIL_SERVICE;
                state.phase = PH_FILE_CLOSE;
            } else {
                load_failed(FAIL_SERVICE);
            }
            return 1;
        }
        if (state.pcm_sending < state.pcm_len) {
            const uint32_t rem = state.pcm_len - state.pcm_sending;
            for (uint32_t i = 0u; i < rem; ++i)
                s_pcm_out[i] = s_pcm_out[state.pcm_sending + i];
            state.pcm_len = rem;
        } else {
            state.pcm_len = 0u;
        }
        state.pcm_sending = 0u;
        if (state.pcm_len >= WAV_PCM_CHUNK ||
            (state.wav.state == WS_DONE && state.pcm_len > 0u)) {
            state.phase = PH_SRV_STREAM_CHUNK;
        } else if (state.wav.state == WS_DONE) {
            state.phase = PH_FILE_CLOSE;
        } else {
            state.phase = PH_FILE_READ;
        }
        return 1;
    case PH_SRV_STREAM_COMMIT:
        state.stream_open = 0u;
        if (reply->result != FX_OK) {
            load_failed(FAIL_SERVICE);
            return 1;
        }
        state.phase = PH_SRV_QUERY;
        return 1;
    case PH_SRV_QUERY: {
        WavsStatus st;
        if (reply->result != FX_OK || reply->bytes != sizeof(st)) {
            load_failed(FAIL_SERVICE);
            return 1;
        }
        copy_bytes(&st, reply->data, sizeof(st));
        if (st.v1.configured != 1u || st.v1.allowed != 1u || st.v1.selected != 1u ||
            st.v1.active != 1u || st.reason != WAVS_READY || st.play != WAVS_AT_ONCE) {
            load_failed(FAIL_SERVICE);
            return 1;
        }
        if (state.restoring) {
            finish_srv_load();
        } else {
            state.phase = PH_SRV_PREVIEW;
        }
        return 1;
    }
    case PH_SRV_PREVIEW:
        finish_srv_load();
        return 1;
    case PH_SRV_CLEAR:
        if (state.service && !state.silent_sound) state.phase = PH_SRV_CLOSE;
        else begin_list_update();
        return 1;
    case PH_SRV_CLOSE:
        if (reply->result != FX_OK && !(state.lost && reply->result == FX_STALE)) return 0;
        state.service = 0u;
        if (state.lost) {
            lost_service_closed();
        } else if (state.close_for_silent) {
            state.close_for_silent = 0u;
            state.phase = PH_UPDATE_SILENT;
        } else {
            begin_list_update();
        }
        return 1;
    case PH_VOL_SET:
        if (!volume_reply_valid(reply, state.volume_candidate)) {
            if (state.volume_job == VOL_UI) {
                state.volume_failed = 1u;
                begin_list_update();
            } else if (state.volume_job == VOL_SILENT) {
                state.phase = PH_SILENT_SET;
            } else {
                load_failed(FAIL_SERVICE);
            }
            return 1;
        }
        state.phase = PH_VOL_GET;
        return 1;
    case PH_VOL_GET:
        if (state.volume_job == VOL_SILENT) {
            state.phase = PH_SILENT_SET;
            return 1;
        }
        if (volume_reply_valid(reply, state.volume_candidate)) {
            if (state.volume_job == VOL_UI) {
                state.volume = state.volume_candidate;
                state.cfg_dirty = state.cfg ? 1u : 0u;
                state.cfg_tries = 0u;
                state.phase = PH_VOL_PREVIEW;
            } else {
                state.phase = PH_SRV_STREAM_COMMIT;
            }
            return 1;
        }
        if (state.volume_job == VOL_UI) {
            state.volume_failed = 1u;
            state.phase = PH_VOL_ROLLBACK;
        } else {
            load_failed(FAIL_SERVICE);
        }
        return 1;
    case PH_VOL_ROLLBACK:
        if (volume_reply_valid(reply, state.volume)) {
            begin_list_update();
        } else {
            load_failed(FAIL_SERVICE);
        }
        return 1;
    case PH_VOL_PREVIEW:
        begin_list_update();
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
        const uint32_t was_restoring = state.restoring;
        state.silent_sound = state.silent_candidate;
        state.silent_kept = 0u;
        if (!was_restoring && state.cfg) {
            state.cfg_dirty = 1u;
            state.cfg_tries = 0u;
        }
        state.restoring = 0u;
        if (state.silent_sound) {
            state.phase = was_restoring ? PH_UPDATE_SILENT : PH_SILENT_PREVIEW;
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
        state.refresh_silent = 0u;
        state.phase = PH_POLL;
        return 1;
    }
    return 0;
}

static FxResult stop(const FxServiceModule *api) {
    state.stopping = 1u;
    state.client.pending = 0u;
    uint64_t handle = 0u;
    if (state.service) {
        handle = state.service;
        state.service = 0u;
    } else if (state.cfg) {
        handle = state.cfg;
        state.cfg = 0u;
        state.cfg_file = 0u;
        state.dir_handle = 0u;
        state.wav_file = 0u;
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
        if (!state.volume) state.volume = FX_Z502_WAV_VOLUME_DEFAULT;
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
