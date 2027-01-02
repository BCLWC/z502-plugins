/* Nikon Z50II video recording start/stop beep plugin (recbeep.wlm).
 * Uses camera.video.rec_beep v2 (Slot 21), z63.menu v2 list control, and card.files v1.
 *
 * - Built-in integer-synthesized chimes (CLASSIC / DOUBLE / SINGLE) use sound IDs 10/11
 *   (bypassing the live-view rejection on IDs 8/9) with volume 1..5.
 * - CUSTOM tone loads optional 8/16-bit mono/stereo PCM WAV files from the active boot drive:
 *     FENESTRA\RECSTART.WAV (slot 0, start)
 *     FENESTRA\RECSTOP.WAV  (slot 1, stop)
 *   Missing/invalid files fall back per slot to the built-in chime.
 * - Confirmed (mode, tone, volume) persists to FENESTRA\RECBEEP.CFG (32-byte CRC-32 record). */
#include "fenestra_sdk.h"
#include "port_menu.h"
#include "port_rec_beep.h"
#include "../../common/cfg.h"
#include <stddef.h>
#include <stdint.h>

#define RB_ITEMS 7u
#define RB_ITEM_OFF        0u
#define RB_ITEM_BOTH       1u
#define RB_ITEM_START_ONLY 2u
#define RB_ITEM_STOP_ONLY  3u
#define RB_ITEM_TONE       4u
#define RB_ITEM_VOLUME     5u
#define RB_ITEM_PREVIEW    6u

#define RB_CFG_NAME    "RECBEEP.CFG"
#define RB_RATE_HZ     48000u
#define RB_MAX_PCM     FX_Z502_REC_BEEP_MAX_PCM_BYTES
#define RB_FRAMES_MAX  (RB_MAX_PCM / 4u)
#define RB_WAV_CHUNK   512u
#define RB_PCM_CHUNK   512u
#define RB_PCM_BUF     2048u
#define RB_MAX_SKIP    65536u

_Static_assert(RB_ITEMS <= FX_Z63_MENU2_LIST_CHUNK, "rec_beep list fits one chunk");
_Static_assert(sizeof(FxFileRequest) + RB_WAV_CHUNK <= FX_SERVICE_BYTES, "WAV read fits reply");
_Static_assert(4u + RB_PCM_CHUNK <= FX_SERVICE_BYTES, "WAV stream chunk fits request");

enum Phase {
    PH_MENU = 0u,
    PH_REGISTER,
    PH_UPDATE,
    PH_POLL,
    PH_SRV_OPEN,
    PH_SRV_CONFIG,
    PH_SRV_PREVIEW,
    PH_SRV_CLEAR,
    PH_SRV_CLOSE,
    PH_WAV_OPEN,
    PH_WAV_READ,
    PH_WAV_BEGIN,
    PH_WAV_CHUNK,
    PH_WAV_CLOSE,
    PH_WAV_COMMIT,
    PH_WAV_CLEAR,
    PH_CFG_BIND,
    PH_CFG_RD_OPEN,
    PH_CFG_RD_READ,
    PH_CFG_RD_CLOSE,
    PH_CFG_WR_OPEN,
    PH_CFG_WRITE,
    PH_CFG_WR_CLOSE,
    PH_UNLOAD_SELF
};

enum WavState { WS_RIFF = 0u, WS_CHUNK, WS_FMT, WS_SKIP, WS_DATA, WS_DONE, WS_FAIL };

typedef struct {
    uint32_t state, have, need, skip_left, data_left;
    uint8_t acc[16];
    uint8_t carry[4];
    uint32_t carry_n;
    uint32_t channels, bits, rate;
    int have_fmt;
    uint64_t pos_scaled;
    uint32_t in_idx, out_frames, out_bytes;
    int32_t prev_l, prev_r;
    int have_prev;
} RbWav;

static const char *const k_wav_names[2][2] = {
    {"SND/RECSTART.WAV", "RECSTART.WAV"},
    {"SND/RECSTOP.WAV",  "RECSTOP.WAV"},
};

static struct {
    FxSdkClient client;
    enum Phase phase;
    uint64_t menu, service, cfg;
    uint32_t owner, generation, row, retries, stopping;
    uint32_t mode, tone, volume, custom_mask;
    uint32_t want_mode, want_tone, want_volume;
    uint32_t want_preview, preview_kind, next_preview_kind;
    uint32_t failed;
    uint64_t cfg_file;
    uint32_t cfg_dirty, cfg_tries, cfg_failed, restoring, self_unload;
    uint64_t wav_file;
    uint32_t wav_slot, wav_try, wav_loading, wav_stream_open, wav_stream_fail;
    uint32_t pcm_len, pcm_sending;
    RbWav wav;
} st;
static uint8_t s_pcm_out[RB_PCM_BUF];

static const char k_row_id[] = "z502_recbeep";
static const uint16_t k_title_zh[FX_Z63_MENU2_TEXT_UTF16] = u"录像提示音";
static const uint16_t k_title_en[FX_Z63_MENU2_TEXT_UTF16] = u"Video rec beep";
static const uint16_t k_help_zh[FX_Z63_MENU2_HELP_UTF16] = u"内置提示音或SND/RECSTART(STOP).WAV";
static const uint16_t k_help_en[FX_Z63_MENU2_HELP_UTF16] = u"Chimes or SND/RECSTART(STOP).WAV";

static const uint16_t k_mode_labels[4][FX_Z63_MENU2_LIST_LABEL_UTF16 - 2u] = {
    [FX_Z502_REC_BEEP_OFF]        = u"关闭",
    [FX_Z502_REC_BEEP_BOTH]       = u"开始 + 停止",
    [FX_Z502_REC_BEEP_START_ONLY] = u"仅开始提示音",
    [FX_Z502_REC_BEEP_STOP_ONLY]  = u"仅停止提示音",
};
static const uint16_t k_off_failed[FX_Z63_MENU2_LIST_LABEL_UTF16 - 2u] = u"关闭 (重试)";

static const uint16_t k_tone_labels[3][FX_Z63_MENU2_LIST_LABEL_UTF16] = {
    [FX_Z502_REC_BEEP_TONE_CLASSIC] = u"  音色: 标准 (高/双低)",
    [FX_Z502_REC_BEEP_TONE_DOUBLE]  = u"  音色: 双音 (升/降)",
    [FX_Z502_REC_BEEP_TONE_SINGLE]  = u"  音色: 单音 (高/低)",
};

static const uint16_t k_custom_labels[4][FX_Z63_MENU2_LIST_LABEL_UTF16] = {
    [0] = u"  音色: 自定义 (无WAV回退)",
    [1] = u"  音色: 自定义 (仅起WAV)",
    [2] = u"  音色: 自定义 (仅停WAV)",
    [3] = u"  音色: 自定义 (起+停WAV)",
};

static const uint16_t k_vol_labels[5][FX_Z63_MENU2_LIST_LABEL_UTF16] = {
    u"  音量: 1级 (轻)",
    u"  音量: 2级",
    u"  音量: 3级 (中)",
    u"  音量: 4级",
    u"  音量: 5级 (最大)",
};

static const uint16_t k_preview_labels[2][FX_Z63_MENU2_LIST_LABEL_UTF16] = {
    [FX_Z502_REC_BEEP_PREVIEW_START] = u"  测试: 开始音",
    [FX_Z502_REC_BEEP_PREVIEW_STOP]  = u"  测试: 停止音",
};

static void copy_mem(void *dst, const void *src, size_t n) {
    uint8_t *d = dst;
    const uint8_t *s = src;
    for (size_t i = 0u; i < n; ++i) d[i] = s[i];
}

static uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8u); }
static uint32_t le32(const uint8_t *p) { return le16(p) | (le16(p + 2u) << 16u); }

/* --- Streaming WAV -> 48 kHz 16-bit LE stereo PCM decoder --- */
static void wav_reset(RbWav *w) {
    z502_cfg_zero(w, sizeof(*w));
    st.pcm_len = 0u;
    st.pcm_sending = 0u;
    st.wav_stream_open = 0u;
    st.wav_stream_fail = 0u;
    w->state = WS_RIFF;
    w->need = 12u;
}

static void wav_emit(RbWav *w, int32_t l, int32_t r) {
    if (w->out_frames >= RB_FRAMES_MAX) { w->state = WS_DONE; return; }
    if (l > 32767) l = 32767;
    if (l < -32768) l = -32768;
    if (r > 32767) r = 32767;
    if (r < -32768) r = -32768;
    uint8_t *d = s_pcm_out + st.pcm_len;
    d[0] = (uint8_t)(l & 0xff);
    d[1] = (uint8_t)((l >> 8) & 0xff);
    d[2] = (uint8_t)(r & 0xff);
    d[3] = (uint8_t)((r >> 8) & 0xff);
    st.pcm_len += 4u;
    w->out_bytes += 4u;
    w->out_frames += 1u;
}

static void wav_frame(RbWav *w, int32_t l, int32_t r) {
    if (w->rate == RB_RATE_HZ) {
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
        const uint32_t need = (uint32_t)(w->pos_scaled / RB_RATE_HZ);
        if (need > w->in_idx) break;
        const uint32_t frac = (uint32_t)(w->pos_scaled % RB_RATE_HZ);
        const int64_t a = (int64_t)(RB_RATE_HZ - frac), b = (int64_t)frac;
        const int32_t ol = (int32_t)(((int64_t)w->prev_l * a + (int64_t)l * b) / (int64_t)RB_RATE_HZ);
        const int32_t orr = (int32_t)(((int64_t)w->prev_r * a + (int64_t)r * b) / (int64_t)RB_RATE_HZ);
        wav_emit(w, ol, orr);
        if (w->state == WS_DONE) return;
        w->pos_scaled += w->rate;
    }
    w->prev_l = l;
    w->prev_r = r;
    w->in_idx += 1u;
}

static void wav_finish(RbWav *w) {
    if (w->state == WS_DATA && w->rate && w->rate != RB_RATE_HZ && w->have_prev)
        wav_frame(w, w->prev_l, w->prev_r);
    w->state = WS_DONE;
}

static void wav_sample(RbWav *w, const uint8_t *p, uint32_t fb) {
    int32_t l, r;
    if (w->bits == 8u) {
        l = ((int32_t)p[0] - 128) << 8;
        r = w->channels == 2u ? (((int32_t)p[1] - 128) << 8) : l;
    } else {
        l = (int16_t)(uint16_t)le16(p);
        r = w->channels == 2u ? (int16_t)(uint16_t)le16(p + 2u) : l;
    }
    w->data_left -= fb;
    wav_frame(w, l, r);
    if (!w->data_left && w->state == WS_DATA) wav_finish(w);
}

static uint32_t wav_want(const RbWav *w) {
    if (w->state == WS_RIFF || w->state == WS_CHUNK || w->state == WS_FMT)
        return w->need - w->have;
    if (w->state == WS_SKIP)
        return w->skip_left < RB_WAV_CHUNK ? w->skip_left : RB_WAV_CHUNK;
    if (w->state == WS_DATA) {
        const uint32_t fb = w->channels * (w->bits / 8u);
        if (!fb) return 0u;
        const uint32_t room_frames = (RB_PCM_BUF - st.pcm_len) / 4u;
        if (room_frames < 32u) return 0u;
        uint32_t max_in_frames = (uint32_t)(((uint64_t)(room_frames - 8u) * w->rate) / RB_RATE_HZ);
        if (!max_in_frames) max_in_frames = 1u;
        uint32_t cap = max_in_frames * fb;
        if (cap > RB_WAV_CHUNK) cap = RB_WAV_CHUNK;
        const uint32_t left = w->data_left < cap ? w->data_left : cap;
        return left - (left % fb);
    }
    return 0u;
}

static void wav_feed(RbWav *w, const uint8_t *p, uint32_t n) {
    while (n && w->state != WS_DONE && w->state != WS_FAIL) {
        if (w->state == WS_SKIP) {
            const uint32_t take = n < w->skip_left ? n : w->skip_left;
            p += take; n -= take; w->skip_left -= take;
            if (!w->skip_left) { w->state = WS_CHUNK; w->have = 0u; w->need = 8u; }
            continue;
        }
        if (w->state == WS_DATA) {
            const uint32_t fb = w->channels * (w->bits / 8u);
            if (!fb) { w->state = WS_FAIL; break; }
            if (w->carry_n) {
                const uint32_t need = fb - w->carry_n;
                const uint32_t take = n < need ? n : need;
                copy_mem(w->carry + w->carry_n, p, take);
                w->carry_n += take; p += take; n -= take;
                if (w->carry_n < fb) break;
                w->carry_n = 0u;
                wav_sample(w, w->carry, fb);
            }
            while (n >= fb && w->state == WS_DATA) {
                wav_sample(w, p, fb);
                p += fb; n -= fb;
            }
            if (n && w->state == WS_DATA) {
                copy_mem(w->carry, p, n);
                w->carry_n = n;
                n = 0u;
            }
            continue;
        }
        const uint32_t room = w->need - w->have;
        const uint32_t take = n < room ? n : room;
        copy_mem(w->acc + w->have, p, take);
        w->have += take; p += take; n -= take;
        if (w->have < w->need) break;
        if (w->state == WS_RIFF) {
            if (le32(w->acc) != 0x46464952u || le32(w->acc + 8u) != 0x45564157u) {
                w->state = WS_FAIL; break;
            }
            w->state = WS_CHUNK; w->have = 0u; w->need = 8u;
        } else if (w->state == WS_CHUNK) {
            const uint32_t cid = le32(w->acc), csz = le32(w->acc + 4u);
            w->have = 0u;
            if (cid == 0x20746d66u) {
                if (csz < 16u || csz > RB_MAX_SKIP) { w->state = WS_FAIL; break; }
                w->skip_left = (csz - 16u) + (csz & 1u);
                w->state = WS_FMT; w->need = 16u;
            } else if (cid == 0x61746164u) {
                if (!w->have_fmt || csz < 4u) { w->state = WS_FAIL; break; }
                w->data_left = csz; w->state = WS_DATA;
            } else {
                if (csz > RB_MAX_SKIP) { w->state = WS_FAIL; break; }
                w->skip_left = csz + (csz & 1u);
                w->state = w->skip_left ? WS_SKIP : WS_CHUNK; w->need = 8u;
            }
        } else if (w->state == WS_FMT) {
            const uint32_t tag = le16(w->acc), ch = le16(w->acc + 2u);
            const uint32_t rate = le32(w->acc + 4u), bits = le16(w->acc + 14u);
            if (tag != 1u || (bits != 8u && bits != 16u) ||
                (ch != 1u && ch != 2u) || rate < 8000u || rate > 96000u) {
                w->state = WS_FAIL; break;
            }
            w->have_fmt = 1; w->channels = ch; w->bits = bits; w->rate = rate;
            w->have = 0u;
            w->state = w->skip_left ? WS_SKIP : WS_CHUNK;
            w->need = 8u;
        }
    }
}

static FxResult menu_call(const FxServiceModule *api, uint32_t cmd,
                          const void *data, uint32_t bytes) {
    return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.menu,
                           (FX_Z63_MENU2_VERSION << 8) | cmd, 0u, data, bytes);
}

static FxResult cfg_call(const FxServiceModule *api, uint32_t command,
                         const void *data, uint32_t bytes) {
    return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.cfg, command, 0u, data, bytes);
}

static FxResult submit_list_update(const FxServiceModule *api) {
    FxZ63Menu2ListChunk chunk = {0};
    chunk.handle = st.row;
    chunk.count = chunk.total = RB_ITEMS;
    chunk.selected = st.mode;
    for (uint32_t i = 0u; i < 4u; ++i) {
        chunk.labels[i][0] = i == st.mode ? (uint16_t)'*' : (uint16_t)' ';
        chunk.labels[i][1] = (uint16_t)' ';
        if (i == 0u && st.failed)
            copy_mem(chunk.labels[i] + 2u, k_off_failed, sizeof(k_off_failed));
        else
            copy_mem(chunk.labels[i] + 2u, k_mode_labels[i], sizeof(k_mode_labels[i]));
    }
    if (st.tone == FX_Z502_REC_BEEP_TONE_CUSTOM)
        copy_mem(chunk.labels[RB_ITEM_TONE], k_custom_labels[st.custom_mask & 3u],
                 sizeof(k_custom_labels[0]));
    else
        copy_mem(chunk.labels[RB_ITEM_TONE], k_tone_labels[st.tone], sizeof(k_tone_labels[0]));
    const uint32_t vol = (st.volume >= FX_Z502_REC_BEEP_VOL_MIN && st.volume <= FX_Z502_REC_BEEP_VOL_MAX)
                         ? st.volume : FX_Z502_REC_BEEP_VOL_DEFAULT;
    copy_mem(chunk.labels[RB_ITEM_VOLUME], k_vol_labels[vol - 1u], sizeof(k_vol_labels[0]));
    copy_mem(chunk.labels[RB_ITEM_PREVIEW], k_preview_labels[st.next_preview_kind ? 1u : 0u],
             sizeof(k_preview_labels[0]));
    return menu_call(api, FX_Z63_MENU2_LIST_SET, &chunk, sizeof(chunk));
}

static FxResult submit(const FxServiceModule *api) {
    switch (st.phase) {
    case PH_MENU:
        return fx_sdk_open(&st.client, api, FX_Z63_MENU_BINDING, FX_Z63_MENU_VERSION);
    case PH_REGISTER: {
        FxZ63Menu2Row row = {0};
        row.size = sizeof(row);
        row.version = FX_Z63_MENU2_VERSION;
        row.place = FX_Z63_MENU_PLACE_CAT_VIDEO;
        row.control = FX_Z63_MENU2_CONTROL_LIST;
        row.order = 20u;
        row.visible = row.enabled = 1u;
        copy_mem(row.id, k_row_id, sizeof(k_row_id));
        copy_mem(row.title_zh, k_title_zh, sizeof(k_title_zh));
        copy_mem(row.title_en, k_title_en, sizeof(k_title_en));
        copy_mem(row.help_zh, k_help_zh, sizeof(k_help_zh));
        copy_mem(row.help_en, k_help_en, sizeof(k_help_en));
        return menu_call(api, FX_Z63_MENU2_REGISTER, &row, sizeof(row));
    }
    case PH_UPDATE:
        return submit_list_update(api);
    case PH_POLL: {
        FxZ63MenuHandle h = {st.row, 0u};
        return menu_call(api, FX_Z63_MENU2_EVENT, &h, sizeof(h));
    }
    case PH_SRV_OPEN:
        return fx_sdk_open(&st.client, api, FX_Z502_REC_BEEP_BINDING, FX_Z502_REC_BEEP_VERSION);
    case PH_SRV_CONFIG: {
        FxZ502RecBeepConfig cfg = {st.want_mode, st.want_tone, st.want_volume, 0u};
        return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.service,
                               FX_Z502_REC_BEEP_OP_CONFIG_SET, 0u, &cfg, sizeof(cfg));
    }
    case PH_SRV_PREVIEW: {
        FxZ502RecBeepPreview p = {st.preview_kind, 0u};
        return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.service,
                               FX_Z502_REC_BEEP_OP_PREVIEW, 0u, &p, sizeof(p));
    }
    case PH_SRV_CLEAR:
        return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.service,
                               FX_Z502_REC_BEEP_OP_CLEAR, 0u, 0, 0u);
    case PH_SRV_CLOSE:
        return fx_sdk_platform(&st.client, api, FX_BIND_CLOSE, st.service, 0u, 0u, 0, 0u);
    case PH_WAV_OPEN: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.mode = FX_FILE_READ_ONLY;
        z502_cfg_name(&req, k_wav_names[st.wav_slot & 1u][st.wav_try & 1u]);
        return cfg_call(api, FX_FILE_OPEN, &req, sizeof(req));
    }
    case PH_WAV_READ: {
        if (st.pcm_len >= RB_PCM_CHUNK) {
            st.phase = st.wav_stream_open ? PH_WAV_CHUNK : PH_WAV_BEGIN;
            return submit(api);
        }
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = st.wav_file;
        req.bytes = wav_want(&st.wav);
        if (req.bytes) return cfg_call(api, FX_FILE_READ, &req, sizeof(req));
        /* Less than one frame of the data chunk is left: what follows is not sound. */
        wav_finish(&st.wav);
        if (st.pcm_len && st.wav.out_bytes >= 8u) {
            st.phase = st.wav_stream_open ? PH_WAV_CHUNK : PH_WAV_BEGIN;
            return submit(api);
        }
        st.phase = PH_WAV_CLOSE;
    }
    /* fall through */
    case PH_WAV_CLOSE: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = st.wav_file;
        return cfg_call(api, FX_FILE_CLOSE, &req, sizeof(req));
    }
    case PH_WAV_BEGIN: {
        FxZ502RecBeepWavBegin beg = {st.wav_slot & 1u, RB_RATE_HZ, 2u, 4u};
        return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.service,
                               FX_Z502_REC_BEEP_OP_WAV_BEGIN, 0u, &beg, sizeof(beg));
    }
    case PH_WAV_CHUNK: {
        uint8_t msg[4u + RB_PCM_CHUNK];
        const uint32_t slot = st.wav_slot & 1u;
        const uint32_t send = st.pcm_len > RB_PCM_CHUNK ? RB_PCM_CHUNK : st.pcm_len;
        copy_mem(msg, &slot, 4u);
        copy_mem(msg + 4u, s_pcm_out, send);
        st.pcm_sending = send;
        return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.service,
                               FX_Z502_REC_BEEP_OP_WAV_CHUNK, 0u, msg, 4u + send);
    }
    case PH_WAV_COMMIT: {
        FxZ502RecBeepClearWav c = {st.wav_slot & 1u, 0u};
        return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.service,
                               FX_Z502_REC_BEEP_OP_WAV_COMMIT, 0u, &c, sizeof(c));
    }
    case PH_WAV_CLEAR: {
        FxZ502RecBeepClearWav c = {st.wav_slot & 1u, 0u};
        return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.service,
                               FX_Z502_REC_BEEP_OP_CLEAR_WAV, 0u, &c, sizeof(c));
    }
    case PH_CFG_BIND:
        return fx_sdk_open(&st.client, api, Z502_CFG_BINDING, Z502_CFG_VERSION);
    case PH_CFG_RD_OPEN: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.mode = FX_FILE_READ_ONLY;
        z502_cfg_name(&req, RB_CFG_NAME);
        return cfg_call(api, FX_FILE_OPEN, &req, sizeof(req));
    }
    case PH_CFG_RD_READ: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = st.cfg_file;
        req.bytes = Z502_CFG_BYTES;
        return cfg_call(api, FX_FILE_READ, &req, sizeof(req));
    }
    case PH_CFG_RD_CLOSE: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = st.cfg_file;
        return cfg_call(api, FX_FILE_CLOSE, &req, sizeof(req));
    }
    case PH_CFG_WR_OPEN: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.mode = FX_FILE_WRITE_TRUNCATE;
        z502_cfg_name(&req, RB_CFG_NAME);
        return cfg_call(api, FX_FILE_OPEN, &req, sizeof(req));
    }
    case PH_CFG_WRITE: {
        Z502CfgWrite w;
        z502_cfg_zero(&w, sizeof(w));
        w.req.handle = st.cfg_file;
        w.req.bytes = Z502_CFG_BYTES;
        z502_cfg_encode(w.record, RB_CFG_NAME, st.mode, st.tone, st.volume);
        return cfg_call(api, FX_FILE_WRITE, &w, sizeof(w));
    }
    case PH_CFG_WR_CLOSE: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = st.cfg_file;
        return cfg_call(api, FX_FILE_CLOSE, &req, sizeof(req));
    }
    case PH_UNLOAD_SELF:
        return menu_call(api, FX_Z63_MENU2_UNLOAD_SELF, 0, 0u);
    }
    return FX_STATE;
}

static void next_after_wav_slot(void) {
    if (st.wav_slot == 0u) {
        st.wav_slot = 1u;
        st.wav_try = 0u;
        wav_reset(&st.wav);
        st.phase = st.cfg ? PH_WAV_OPEN : PH_WAV_CLEAR;
    } else {
        st.wav_loading = 0u;
        st.phase = PH_SRV_CONFIG;
    }
}

static void start_srv_action(void) {
    if (st.want_tone == FX_Z502_REC_BEEP_TONE_CUSTOM && st.cfg) {
        st.wav_loading = 1u;
        st.wav_slot = 0u;
        st.wav_try = 0u;
        wav_reset(&st.wav);
    } else {
        st.wav_loading = 0u;
    }
    if (!st.service) st.phase = PH_SRV_OPEN;
    else if (st.wav_loading) st.phase = PH_WAV_OPEN;
    else st.phase = PH_SRV_CONFIG;
}

static void rollback(void) {
    st.restoring = 0u;
    st.wav_loading = 0u;
    st.mode = st.want_mode = FX_Z502_REC_BEEP_OFF;
    st.want_preview = 0u;
    st.failed = 1u;
    st.cfg_dirty = 0u;
    st.cfg_tries = 0u;
    st.phase = st.service ? PH_SRV_CLOSE : PH_UPDATE;
}

static int handle_menu_event(const FxServiceReply *reply) {
    FxZ63Menu2Event ev;
    if (reply->bytes != sizeof(ev)) return 0;
    copy_mem(&ev, reply->data, sizeof(ev));
    if (ev.handle != st.row || ev.reserved || ev.event != 1u || ev.value >= RB_ITEMS)
        return 0;
    st.restoring = 0u;
    st.failed = 0u;
    st.want_mode = st.mode;
    st.want_tone = st.tone;
    st.want_volume = st.volume;
    st.want_preview = 0u;
    if (ev.value == RB_ITEM_OFF) {
        st.want_mode = FX_Z502_REC_BEEP_OFF;
        st.cfg_dirty = st.cfg ? 1u : 0u;
        st.cfg_tries = 0u;
        st.self_unload = 1u;
        if (!st.service) {
            st.mode = FX_Z502_REC_BEEP_OFF;
            st.phase = PH_UPDATE;
        } else {
            st.phase = PH_SRV_CLEAR;
        }
        return 1;
    }
    st.self_unload = 0u;
    if (ev.value <= RB_ITEM_STOP_ONLY) {
        st.want_mode = ev.value;
        st.cfg_dirty = st.cfg ? 1u : 0u;
        st.cfg_tries = 0u;
        st.want_preview = 1u;
        st.preview_kind = (ev.value == FX_Z502_REC_BEEP_STOP_ONLY)
                          ? FX_Z502_REC_BEEP_PREVIEW_STOP : FX_Z502_REC_BEEP_PREVIEW_START;
    } else if (ev.value == RB_ITEM_TONE) {
        st.want_tone = (st.tone + 1u) % 4u;
        st.cfg_dirty = st.cfg ? 1u : 0u;
        st.cfg_tries = 0u;
        st.want_preview = 1u;
        st.preview_kind = FX_Z502_REC_BEEP_PREVIEW_START;
    } else if (ev.value == RB_ITEM_VOLUME) {
        st.want_volume = st.volume >= FX_Z502_REC_BEEP_VOL_MAX
                         ? FX_Z502_REC_BEEP_VOL_MIN : st.volume + 1u;
        st.cfg_dirty = st.cfg ? 1u : 0u;
        st.cfg_tries = 0u;
        st.want_preview = 1u;
        st.preview_kind = FX_Z502_REC_BEEP_PREVIEW_START;
    } else {
        st.want_preview = 1u;
        st.preview_kind = st.next_preview_kind;
        st.next_preview_kind ^= 1u;
    }
    start_srv_action();
    return 1;
}

static int consume_cfg_or_wav(const FxServiceReply *reply) {
    if (st.phase == PH_CFG_BIND) {
        st.cfg = (reply->result == FX_OK && reply->value[0]) ? reply->value[0] : 0u;
        st.phase = st.cfg ? PH_CFG_RD_OPEN : PH_UPDATE;
        return 1;
    }
    if (st.phase == PH_CFG_RD_OPEN) {
        if (reply->result == FX_OK && reply->value[0]) {
            st.cfg_file = reply->value[0];
            st.cfg_tries = 0u;
            st.phase = PH_CFG_RD_READ;
        } else if (reply->result != FX_EMPTY && ++st.cfg_tries < 4u) {
            st.phase = PH_CFG_RD_OPEN;
        } else {
            st.cfg_tries = 0u;
            st.phase = PH_UPDATE;
        }
        return 1;
    }
    if (st.phase == PH_CFG_RD_READ) {
        uint32_t v[3] = {0u, 0u, 0u};
        if (reply->result == FX_OK && reply->bytes <= FX_SERVICE_BYTES &&
            z502_cfg_decode(reply->data, reply->bytes, RB_CFG_NAME, v) &&
            v[0] <= FX_Z502_REC_BEEP_STOP_ONLY && v[1] <= FX_Z502_REC_BEEP_TONE_CUSTOM &&
            v[2] >= FX_Z502_REC_BEEP_VOL_MIN && v[2] <= FX_Z502_REC_BEEP_VOL_MAX) {
            st.tone = v[1];
            st.volume = v[2];
            if (v[0] != FX_Z502_REC_BEEP_OFF) {
                st.want_mode = v[0];
                st.want_tone = v[1];
                st.want_volume = v[2];
                st.restoring = 1u;
            }
        }
        st.phase = PH_CFG_RD_CLOSE;
        return 1;
    }
    if (st.phase == PH_CFG_RD_CLOSE) {
        st.cfg_file = 0u;
        if (st.want_mode != FX_Z502_REC_BEEP_OFF) start_srv_action();
        else st.phase = PH_UPDATE;
        return 1;
    }
    if (st.phase == PH_CFG_WR_OPEN) {
        if (reply->result == FX_OK && reply->value[0]) {
            st.cfg_file = reply->value[0];
            st.phase = PH_CFG_WRITE;
        } else {
            if (++st.cfg_tries >= 3u) { st.cfg_dirty = 0u; st.cfg_tries = 0u; }
            st.phase = PH_UPDATE;
        }
        return 1;
    }
    if (st.phase == PH_CFG_WRITE) {
        st.cfg_failed = (reply->result != FX_OK || reply->value[0] != Z502_CFG_BYTES) ? 1u : 0u;
        st.phase = PH_CFG_WR_CLOSE;
        return 1;
    }
    if (st.phase == PH_CFG_WR_CLOSE) {
        st.cfg_file = 0u;
        if (st.cfg_failed || reply->result != FX_OK) {
            st.cfg_failed = 0u;
            if (++st.cfg_tries >= 3u) { st.cfg_dirty = 0u; st.cfg_tries = 0u; }
        } else {
            st.cfg_dirty = 0u;
            st.cfg_tries = 0u;
        }
        st.phase = PH_UPDATE;
        return 1;
    }
    if (st.phase == PH_WAV_OPEN) {
        if (reply->result == FX_OK && reply->value[0]) {
            st.wav_file = reply->value[0];
            st.phase = PH_WAV_READ;
        } else if (st.wav_try == 0u) {
            st.wav_try = 1u;
            st.phase = PH_WAV_OPEN;
        } else {
            st.phase = PH_WAV_CLEAR;
        }
        return 1;
    }
    if (st.phase == PH_WAV_READ) {
        if (reply->result != FX_OK) {
            st.wav.state = WS_FAIL;
            st.phase = PH_WAV_CLOSE;
        } else if (reply->bytes == 0u) {
            wav_finish(&st.wav);
            if (st.pcm_len && st.wav.out_bytes >= 8u)
                st.phase = st.wav_stream_open ? PH_WAV_CHUNK : PH_WAV_BEGIN;
            else
                st.phase = PH_WAV_CLOSE;
        } else {
            wav_feed(&st.wav, reply->data, reply->bytes);
            if (st.wav.state == WS_FAIL) {
                st.phase = PH_WAV_CLOSE;
            } else if (st.pcm_len >= RB_PCM_CHUNK ||
                       (st.wav.state == WS_DONE && st.pcm_len && st.wav.out_bytes >= 8u)) {
                st.phase = st.wav_stream_open ? PH_WAV_CHUNK : PH_WAV_BEGIN;
            } else if (st.wav.state == WS_DONE) {
                st.phase = PH_WAV_CLOSE;
            } else {
                st.phase = PH_WAV_READ;
            }
        }
        return 1;
    }
    if (st.phase == PH_WAV_BEGIN) {
        if (reply->result != FX_OK) {
            st.wav_stream_fail = 1u;
            st.phase = st.wav_file ? PH_WAV_CLOSE : PH_WAV_CLEAR;
        } else {
            st.wav_stream_open = 1u;
            st.phase = PH_WAV_CHUNK;
        }
        return 1;
    }
    if (st.phase == PH_WAV_CHUNK) {
        if (reply->result != FX_OK) {
            st.wav_stream_open = 0u;
            st.wav_stream_fail = 1u;
            st.phase = st.wav_file ? PH_WAV_CLOSE : PH_WAV_CLEAR;
            return 1;
        }
        if (st.pcm_sending < st.pcm_len) {
            const uint32_t rem = st.pcm_len - st.pcm_sending;
            for (uint32_t i = 0u; i < rem; ++i)
                s_pcm_out[i] = s_pcm_out[st.pcm_sending + i];
            st.pcm_len = rem;
        } else {
            st.pcm_len = 0u;
        }
        st.pcm_sending = 0u;
        if (st.pcm_len >= RB_PCM_CHUNK || (st.wav.state == WS_DONE && st.pcm_len > 0u))
            st.phase = PH_WAV_CHUNK;
        else if (st.wav.state == WS_DONE)
            st.phase = PH_WAV_CLOSE;
        else
            st.phase = PH_WAV_READ;
        return 1;
    }
    if (st.phase == PH_WAV_CLOSE) {
        st.wav_file = 0u;
        const uint32_t aligned = st.wav.out_bytes & ~7u;
        st.phase = (!st.wav_stream_fail && st.wav_stream_open && st.wav.state == WS_DONE && aligned >= 8u)
                   ? PH_WAV_COMMIT : PH_WAV_CLEAR;
        return 1;
    }
    if (st.phase == PH_WAV_COMMIT || st.phase == PH_WAV_CLEAR) {
        st.wav_stream_open = 0u;
        if (reply->result == FX_OK && reply->bytes == sizeof(FxZ502RecBeepStatus)) {
            FxZ502RecBeepStatus status;
            copy_mem(&status, reply->data, sizeof(status));
            st.custom_mask = status.custom_mask;
        }
        next_after_wav_slot();
        return 1;
    }
    return 0;
}

static int consume(const FxServiceReply *reply) {
    if (reply->result == FX_BUSY && st.retries++ < 20u) return 1;
    st.retries = 0u;
    if (consume_cfg_or_wav(reply)) return 1;
    if (st.phase == PH_UNLOAD_SELF) {
        st.phase = PH_POLL;
        return 1;
    }
    if (st.phase == PH_POLL && reply->result == FX_EMPTY) {
        if (st.cfg_dirty && st.cfg && st.cfg_tries < 3u) {
            st.cfg_failed = 0u;
            st.phase = PH_CFG_WR_OPEN;
        } else if (st.self_unload && st.mode == FX_Z502_REC_BEEP_OFF && !st.service) {
            st.self_unload = 0u;
            st.phase = PH_UNLOAD_SELF;
        }
        return 1;
    }
    if (reply->result != FX_OK) {
        if (st.phase == PH_SRV_PREVIEW && reply->result == FX_BUSY) {
            st.phase = PH_UPDATE;
            return 1;
        }
        if (st.phase == PH_SRV_CLEAR &&
            (reply->result == FX_STALE || reply->result == FX_INTERRUPTED)) {
            st.mode = FX_Z502_REC_BEEP_OFF;
            st.failed = 0u;
            st.cfg_dirty = 1u;
            st.cfg_tries = 0u;
            st.phase = PH_SRV_CLOSE;
            return 1;
        }
        if (st.phase == PH_SRV_OPEN || st.phase == PH_SRV_CONFIG ||
            st.phase == PH_SRV_PREVIEW || st.phase == PH_SRV_CLEAR) {
            rollback();
            return 1;
        }
        return 0;
    }
    switch (st.phase) {
    case PH_MENU:
        if (!reply->value[0]) return 0;
        st.menu = reply->value[0];
        st.phase = PH_REGISTER;
        return 1;
    case PH_REGISTER:
        if (!reply->value[0] || reply->value[0] > UINT32_MAX) return 0;
        st.row = (uint32_t)reply->value[0];
        st.phase = PH_CFG_BIND;
        return 1;
    case PH_UPDATE:
        st.phase = PH_POLL;
        return 1;
    case PH_POLL:
        return handle_menu_event(reply);
    case PH_SRV_OPEN:
        if (!reply->value[0]) { rollback(); return 1; }
        st.service = reply->value[0];
        st.phase = st.wav_loading ? PH_WAV_OPEN : PH_SRV_CONFIG;
        return 1;
    case PH_SRV_CONFIG: {
        FxZ502RecBeepStatus status;
        if (reply->bytes != sizeof(status)) { rollback(); return 1; }
        copy_mem(&status, reply->data, sizeof(status));
        if (!status.ready ||
            status.mode != st.want_mode || status.tone != st.want_tone ||
            status.volume != st.want_volume) {
            rollback();
            return 1;
        }
        st.mode = status.mode;
        st.tone = status.tone;
        st.volume = status.volume;
        st.custom_mask = status.custom_mask;
        st.restoring = 0u;
        if (st.want_preview) {
            st.want_preview = 0u;
            st.phase = PH_SRV_PREVIEW;
        } else {
            st.phase = PH_UPDATE;
        }
        return 1;
    }
    case PH_SRV_PREVIEW:
        /* Playback is queued. Detaching here invalidates both PCM slots before
         * the audio worker can fetch them. OFF still suppresses movie events.
         * Explicit OFF and module stop release the binding. */
        st.phase = PH_UPDATE;
        return 1;
    case PH_SRV_CLEAR:
        st.mode = FX_Z502_REC_BEEP_OFF;
        st.phase = PH_SRV_CLOSE;
        return 1;
    case PH_SRV_CLOSE:
        st.service = 0u;
        st.phase = PH_UPDATE;
        return 1;
    default:
        return 0;
    }
}

static FxResult stop(const FxServiceModule *api) {
    st.stopping = 1u;
    st.client.pending = 0u;
    uint64_t handle = 0u;
    if (st.service) { handle = st.service; st.service = 0u; }
    else if (st.cfg) { handle = st.cfg; st.cfg = 0u; st.cfg_file = 0u; st.wav_file = 0u; }
    else if (st.menu) { handle = st.menu; st.menu = 0u; }
    if (!handle) return fx_sdk_submit(&st.client, api, FX_S_EVENT, 0u, 0u, 0u);
    return fx_sdk_platform(&st.client, api, FX_BIND_CLOSE, handle, 0u, 0u, 0, 0u);
}

int fenestra_module_entry(const FxModuleServices *base) {
    if (!base || base->bytes != sizeof(FxServiceModule) || base->abi != FX_ABI) return 1;
    const FxServiceModule *api = (const FxServiceModule *)base;
    if (!api->exchange || api->service_abi != FX_SERVICE_ABI || !api->owner || !api->generation)
        return 2;
    if (!st.owner) {
        st.owner = api->owner;
        st.generation = api->generation;
        if (!st.volume) st.volume = FX_Z502_REC_BEEP_VOL_DEFAULT;
        if (!st.want_volume) st.want_volume = FX_Z502_REC_BEEP_VOL_DEFAULT;
    }
    if (api->owner != st.owner || api->generation != st.generation) return 3;
    if (api->event == FX_EVENT_STOP || st.stopping) return stop(api) == FX_OK ? 0 : 4;
    if (st.client.pending) {
        FxServiceReply reply;
        FxResult rc = fx_sdk_take(&st.client, api, &reply);
        if (rc == FX_BUSY) return 0;
        if (rc != FX_OK || !consume(&reply)) return 5;
    }
    return submit(api) == FX_OK ? 0 : 6;
}
