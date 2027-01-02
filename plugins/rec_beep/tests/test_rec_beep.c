/* Self-contained host test for plugins/rec_beep/module.c (v2 + custom WAV + persistence). */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "fenestra_sdk.h"
#include "port_menu.h"
#include "port_rec_beep.h"

#include "../module.c"

enum { MENU_TOK = 100u, SRV_TOK = 200u, CFG_TOK = 300u, ROW_ID = 42u };
#define MENU_OP(op) ((FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_##op)

static FxServiceExchange ex;
static FxServiceModule api;
static uint32_t srv_open_calls, srv_close_calls, cfg_calls, preview_calls, clear_calls, list_updates;
static uint32_t pub_calls, clr_wav_calls;
static uint32_t last_mode, last_tone, last_vol, last_preview_kind, last_list_sel, custom_mask;
static uint32_t pub_bytes[2], stream_acc[2];
static uint8_t stream_pcm[2][4096];
static FxResult inject_cfg_rc = FX_OK;
static uint32_t inject_ready = 1u;
static int queued_event_valid;
static uint32_t queued_event_val;

static uint8_t cfg_data[Z502_CFG_BYTES];
static uint32_t cfg_len, cfg_writes, cfg_closes;
static uint8_t wav_start_file[4096];
static uint32_t wav_start_len, wav_read_pos;
static int open_kind; /* 0=none, 1=cfg, 2=wav_start */

static void build_tiny_wav(uint8_t *out, uint32_t *len_out, uint32_t frames) {
    uint32_t data_bytes = frames * 4u;
    uint32_t riff_size = 36u + data_bytes;
    memcpy(out + 0, "RIFF", 4);
    z502_cfg_put32(out + 4, riff_size);
    memcpy(out + 8, "WAVEfmt ", 8);
    z502_cfg_put32(out + 16, 16u);
    out[20] = 1; out[21] = 0; /* PCM */
    out[22] = 2; out[23] = 0; /* stereo */
    z502_cfg_put32(out + 24, 48000u);
    z502_cfg_put32(out + 28, 48000u * 4u);
    out[32] = 4; out[33] = 0;
    out[34] = 16; out[35] = 0;
    memcpy(out + 36, "data", 4);
    z502_cfg_put32(out + 40, data_bytes);
    for (uint32_t i = 0; i < data_bytes; ++i) out[44 + i] = (uint8_t)(i + 1u);
    *len_out = 44u + data_bytes;
}

static void serve_cfg(uint32_t cmd) {
    const FxServiceRequest *req = &ex.request;
    FxServiceReply rep = {.sequence = req->sequence, .result = FX_OK};
    FxFileRequest f;
    if (cmd == (uint32_t)FX_FILE_WRITE) {
        assert(req->bytes == sizeof(Z502CfgWrite));
        Z502CfgWrite w;
        memcpy(&w, req->data, sizeof(w));
        assert(open_kind == 1 && w.req.handle == UINT64_C(0x200000005) && w.req.bytes == Z502_CFG_BYTES);
        memcpy(cfg_data, w.record, Z502_CFG_BYTES);
        cfg_len = Z502_CFG_BYTES;
        ++cfg_writes;
        rep.value[0] = Z502_CFG_BYTES;
        ex.reply = rep;
        return;
    }
    assert(req->bytes == sizeof(f));
    memcpy(&f, req->data, sizeof(f));
    if (cmd == (uint32_t)FX_FILE_OPEN) {
        assert(!f.handle && !f.bytes);
        if (!strcmp(f.name, "RECBEEP.CFG")) {
            if (f.mode == FX_FILE_READ_ONLY) {
                if (!cfg_len) rep.result = FX_EMPTY;
                else { open_kind = 1; rep.value[0] = UINT64_C(0x200000005); }
            } else {
                assert(f.mode == FX_FILE_WRITE_TRUNCATE);
                open_kind = 1; cfg_len = 0u; rep.value[0] = UINT64_C(0x200000005);
            }
        } else if (!strcmp(f.name, "SND/RECSTART.WAV") || !strcmp(f.name, "RECSTART.WAV")) {
            assert(f.mode == FX_FILE_READ_ONLY);
            if (!wav_start_len) rep.result = FX_EMPTY;
            else { open_kind = 2; wav_read_pos = 0u; rep.value[0] = UINT64_C(0x200000006); }
        } else if (!strcmp(f.name, "SND/RECSTOP.WAV") || !strcmp(f.name, "RECSTOP.WAV")) {
            assert(f.mode == FX_FILE_READ_ONLY);
            rep.result = FX_EMPTY; /* simulate missing RECSTOP.WAV -> fallback */
        } else {
            assert(0);
        }
    } else if (cmd == (uint32_t)FX_FILE_READ) {
        if (open_kind == 1) {
            assert(f.handle == UINT64_C(0x200000005) && f.bytes == Z502_CFG_BYTES);
            memcpy(rep.data, cfg_data, cfg_len);
            rep.bytes = cfg_len;
        } else if (open_kind == 2) {
            assert(f.handle == UINT64_C(0x200000006) && f.bytes <= RB_WAV_CHUNK);
            uint32_t avail = wav_start_len - wav_read_pos;
            uint32_t take = f.bytes < avail ? f.bytes : avail;
            if (take) memcpy(rep.data, wav_start_file + wav_read_pos, take);
            wav_read_pos += take;
            rep.bytes = take;
        } else {
            assert(0);
        }
    } else {
        assert(cmd == (uint32_t)FX_FILE_CLOSE && open_kind != 0);
        assert(f.handle == (open_kind == 1 ? UINT64_C(0x200000005) : UINT64_C(0x200000006)));
        open_kind = 0;
        ++cfg_closes;
    }
    ex.reply = rep;
}

static void answer_request(void) {
    const FxServiceRequest *req = &ex.request;
    FxServiceReply rep = {0};
    rep.sequence = req->sequence;
    rep.result = FX_OK;

    if (req->operation == FX_S_EVENT) {
        ex.reply = rep;
        return;
    }
    assert(req->operation == FX_S_PLATFORM);
    const uint32_t kind = (uint32_t)req->arg[0];
    if (kind == FX_BIND_OPEN) {
        const char *name = (const char *)req->data;
        if (strcmp(name, FX_Z63_MENU_BINDING) == 0) {
            rep.value[0] = MENU_TOK;
        } else if (strcmp(name, FX_Z502_REC_BEEP_BINDING) == 0) {
            assert(req->arg[1] == 2u);
            ++srv_open_calls;
            rep.value[0] = SRV_TOK;
        } else if (strcmp(name, "card.files") == 0) {
            assert(req->arg[1] == 1u);
            rep.value[0] = CFG_TOK;
        } else {
            assert(0);
        }
        ex.reply = rep;
        return;
    }
    if (kind == FX_BIND_CLOSE) {
        if (req->arg[1] == SRV_TOK) ++srv_close_calls;
        if (req->arg[1] == CFG_TOK) ++cfg_closes;
        ex.reply = rep;
        return;
    }
    assert(kind == FX_BIND_CALL);
    if (req->arg[1] == CFG_TOK) {
        serve_cfg((uint32_t)req->arg[2]);
        return;
    }
    if (req->arg[1] == MENU_TOK) {
        const uint32_t cmd = (uint32_t)req->arg[2];
        if (cmd == MENU_OP(REGISTER)) {
            FxZ63Menu2Row row;
            assert(req->bytes == sizeof(row));
            memcpy(&row, req->data, sizeof(row));
            assert(row.place == FX_Z63_MENU_PLACE_CAT_VIDEO);
            assert(row.control == FX_Z63_MENU2_CONTROL_LIST);
            rep.value[0] = ROW_ID;
        } else if (cmd == MENU_OP(LIST_SET)) {
            FxZ63Menu2ListChunk chunk;
            assert(req->bytes == sizeof(chunk));
            memcpy(&chunk, req->data, sizeof(chunk));
            assert(chunk.count == RB_ITEMS && chunk.total == RB_ITEMS);
            last_list_sel = chunk.selected;
            ++list_updates;
        } else if (cmd == MENU_OP(EVENT)) {
            if (!queued_event_valid) {
                rep.result = FX_EMPTY;
            } else {
                FxZ63Menu2Event ev = {ROW_ID, 1u, queued_event_val, 0u};
                queued_event_valid = 0;
                memcpy(rep.data, &ev, sizeof(ev));
                rep.bytes = (uint32_t)sizeof(ev);
            }
        } else if (cmd == MENU_OP(UNLOAD_SELF)) {
            assert(req->bytes == 0u);
            rep.result = FX_OK;
        } else {
            assert(0);
        }
        ex.reply = rep;
        return;
    }
    if (req->arg[1] == SRV_TOK) {
        const uint32_t sub = (uint32_t)req->arg[2];
        if (sub == FX_Z502_REC_BEEP_OP_CONFIG_SET) {
            FxZ502RecBeepConfig cfg;
            assert(req->bytes == sizeof(cfg));
            memcpy(&cfg, req->data, sizeof(cfg));
            ++cfg_calls;
            if (inject_cfg_rc != FX_OK) {
                rep.result = inject_cfg_rc;
                ex.reply = rep;
                return;
            }
            last_mode = cfg.mode;
            last_tone = cfg.tone;
            last_vol = cfg.volume;
            FxZ502RecBeepStatus status = {
                .ready = inject_ready, .mode = cfg.mode, .tone = cfg.tone,
                .volume = cfg.volume, .custom_mask = custom_mask
            };
            memcpy(rep.data, &status, sizeof(status));
            rep.bytes = (uint32_t)sizeof(status);
        } else if (sub == FX_Z502_REC_BEEP_OP_WAV_BEGIN) {
            FxZ502RecBeepWavBegin b;
            assert(req->bytes == sizeof(b));
            memcpy(&b, req->data, sizeof(b));
            assert(b.slot <= 1u && b.sample_rate_hz == 48000u && b.channels == 2u && b.bytes_per_frame == 4u);
            stream_acc[b.slot] = 0u;
        } else if (sub == FX_Z502_REC_BEEP_OP_WAV_CHUNK) {
            uint32_t slot = 0u;
            assert(req->bytes >= 8u && ((req->bytes - 4u) & 3u) == 0u);
            memcpy(&slot, req->data, 4u);
            assert(slot <= 1u && stream_acc[slot] + (req->bytes - 4u) <= FX_Z502_REC_BEEP_MAX_PCM_BYTES);
            if (stream_acc[slot] + (req->bytes - 4u) <= sizeof(stream_pcm[0]))
                memcpy(stream_pcm[slot] + stream_acc[slot], req->data + 4u, req->bytes - 4u);
            stream_acc[slot] += req->bytes - 4u;
        } else if (sub == FX_Z502_REC_BEEP_OP_WAV_COMMIT) {
            FxZ502RecBeepClearWav c;
            assert(req->bytes == sizeof(c));
            memcpy(&c, req->data, sizeof(c));
            assert(c.slot <= 1u && !c.reserved);
            uint32_t aligned = stream_acc[c.slot] & ~7u;
            assert(aligned >= 8u);
            pub_bytes[c.slot] = aligned;
            custom_mask |= 1u << c.slot;
            ++pub_calls;
            FxZ502RecBeepStatus status = {.ready = inject_ready, .custom_mask = custom_mask};
            memcpy(rep.data, &status, sizeof(status));
            rep.bytes = (uint32_t)sizeof(status);
        } else if (sub == FX_Z502_REC_BEEP_OP_PUBLISH_WAV) {
            FxZ502RecBeepPublishWav p;
            assert(req->bytes == sizeof(p));
            memcpy(&p, req->data, sizeof(p));
            assert(p.slot <= 1u && p.sample_rate_hz == 48000u && p.channels == 2u &&
                   p.bytes_per_frame == 4u && (p.pcm_bytes & 7u) == 0u);
            pub_bytes[p.slot] = p.pcm_bytes;
            custom_mask |= 1u << p.slot;
            ++pub_calls;
            FxZ502RecBeepStatus status = {.ready = inject_ready, .custom_mask = custom_mask};
            memcpy(rep.data, &status, sizeof(status));
            rep.bytes = (uint32_t)sizeof(status);
        } else if (sub == FX_Z502_REC_BEEP_OP_CLEAR_WAV) {
            FxZ502RecBeepClearWav c;
            assert(req->bytes == sizeof(c));
            memcpy(&c, req->data, sizeof(c));
            if (c.slot == 2u) custom_mask = 0u;
            else custom_mask &= ~(1u << c.slot);
            ++clr_wav_calls;
            FxZ502RecBeepStatus status = {.ready = inject_ready, .custom_mask = custom_mask};
            memcpy(rep.data, &status, sizeof(status));
            rep.bytes = (uint32_t)sizeof(status);
        } else if (sub == FX_Z502_REC_BEEP_OP_PREVIEW) {
            FxZ502RecBeepPreview p;
            assert(req->bytes == sizeof(p));
            memcpy(&p, req->data, sizeof(p));
            ++preview_calls;
            last_preview_kind = p.kind;
        } else if (sub == FX_Z502_REC_BEEP_OP_CLEAR) {
            ++clear_calls;
            last_mode = FX_Z502_REC_BEEP_OFF;
        } else {
            assert(0);
        }
        ex.reply = rep;
        return;
    }
    assert(0);
}

static void step(unsigned n) {
    while (n--) {
        uint32_t prev = ex.request.sequence;
        assert(fenestra_module_entry(&api.base) == 0);
        if (ex.request.sequence != prev) answer_request();
    }
}

static void click(uint32_t item) {
    queued_event_valid = 1;
    queued_event_val = item;
    step(40u);
}

int main(void) {
    build_tiny_wav(wav_start_file, &wav_start_len, 16u); /* 64 bytes of PCM */
    api = (FxServiceModule){
        .base = {.abi = FX_ABI, .bytes = sizeof(api)},
        .service_abi = FX_SERVICE_ABI,
        .owner = 9u,
        .generation = 1u,
        .exchange = &ex,
    };

    /* Boot: menu, card.files read (missing), initial Off list, poll. */
    step(40u);
    assert(list_updates == 1u && last_list_sel == FX_Z502_REC_BEEP_OFF && srv_open_calls == 0u);
    assert(cfg_writes == 0u && cfg_len == 0u);

    click(RB_ITEM_PREVIEW);
    assert(last_preview_kind == FX_Z502_REC_BEEP_PREVIEW_START && preview_calls == 1u);
    click(RB_ITEM_PREVIEW);
    assert(last_preview_kind == FX_Z502_REC_BEEP_PREVIEW_STOP && preview_calls == 2u);
    assert(st.service == SRV_TOK && last_mode == FX_Z502_REC_BEEP_OFF);
    assert(cfg_writes == 0u && srv_close_calls == 0u && srv_open_calls == 1u);

    /* Cycle Tone: CLASSIC(0) -> DOUBLE(1) -> SINGLE(2) -> CUSTOM(3). */
    click(RB_ITEM_TONE);
    assert(last_tone == FX_Z502_REC_BEEP_TONE_DOUBLE && srv_close_calls == 0u);
    click(RB_ITEM_TONE);
    assert(last_tone == FX_Z502_REC_BEEP_TONE_SINGLE);
    click(RB_ITEM_TONE);
    assert(last_tone == FX_Z502_REC_BEEP_TONE_CUSTOM);
    assert(pub_calls == 1u && pub_bytes[0] == 64u && clr_wav_calls == 1u && custom_mask == 1u);
    uint32_t saved[3] = {0};
    assert(z502_cfg_decode(cfg_data, cfg_len, "RECBEEP.CFG", saved));
    assert(saved[0] == FX_Z502_REC_BEEP_OFF && saved[1] == FX_Z502_REC_BEEP_TONE_CUSTOM && saved[2] == 4u);

    /* Enable BOTH in CUSTOM mode, cycle volume 4 -> 5 -> 1. */
    click(RB_ITEM_BOTH);
    assert(st.service == SRV_TOK && last_mode == FX_Z502_REC_BEEP_BOTH && last_vol == 4u);
    click(RB_ITEM_VOLUME);
    assert(last_vol == 5u);
    click(RB_ITEM_VOLUME);
    assert(last_vol == 1u);
    assert(z502_cfg_decode(cfg_data, cfg_len, "RECBEEP.CFG", saved) &&
           saved[0] == FX_Z502_REC_BEEP_BOTH && saved[1] == 3u && saved[2] == 1u);

    /* Turn OFF -> clears service, preserves saved preference. */
    click(RB_ITEM_OFF);
    assert(clear_calls == 1u && st.service == 0u && srv_close_calls == 1u);

    /* Failure on CONFIG_SET rolls back cleanly without overwriting last saved record. */
    inject_cfg_rc = FX_STATE;
    click(RB_ITEM_START_ONLY);
    assert(st.service == 0u && st.mode == FX_Z502_REC_BEEP_OFF && st.failed == 1u);
    assert(z502_cfg_decode(cfg_data, cfg_len, "RECBEEP.CFG", saved) && saved[0] == FX_Z502_REC_BEEP_OFF);
    inject_cfg_rc = FX_OK;

    /* Re-enable BOTH, stop cleanly. */
    click(RB_ITEM_BOTH);
    assert(st.service == SRV_TOK && st.menu == MENU_TOK);
    api.event = FX_EVENT_STOP;
    step(5u);
    assert(st.service == 0u && st.menu == 0u && st.cfg == 0u);

    /* Reboot with same card: restores BOTH / CUSTOM / vol 1 and reloads RECSTART.WAV! */
    memset(&st, 0, sizeof(st));
    st.volume = st.want_volume = FX_Z502_REC_BEEP_VOL_DEFAULT;
    memset(&ex, 0, sizeof(ex));
    api.event = FX_EVENT_TICK;
    srv_open_calls = srv_close_calls = cfg_calls = preview_calls = clear_calls = 0u;
    pub_calls = clr_wav_calls = 0u;
    custom_mask = 0u;
    list_updates = 0u;
    uint32_t writes_before_reboot = cfg_writes;
    step(80u);
    assert(st.service == SRV_TOK && last_mode == FX_Z502_REC_BEEP_BOTH &&
           last_tone == FX_Z502_REC_BEEP_TONE_CUSTOM && last_vol == 1u);
    assert(pub_calls == 1u && clr_wav_calls == 1u && custom_mask == 1u && preview_calls == 0u);
    assert(cfg_writes == writes_before_reboot);

    /* A data chunk that is not a whole number of frames, with other chunks behind it: only the
     * 16 whole frames are sound, for every remainder and for a resampled file too. */
    for (uint32_t extra = 0u; extra < 4u; ++extra) {
        for (uint32_t half_rate = 0u; half_rate < 2u; ++half_rate) {
            build_tiny_wav(wav_start_file, &wav_start_len, 16u);
            z502_cfg_put32(wav_start_file + 40, 64u + extra);
            if (half_rate) z502_cfg_put32(wav_start_file + 24, 24000u);
            memset(wav_start_file + wav_start_len, 0x55, sizeof(wav_start_file) - wav_start_len);
            wav_start_len = sizeof(wav_start_file);
            click(RB_ITEM_TONE); /* CUSTOM -> CLASSIC */
            assert(last_tone == FX_Z502_REC_BEEP_TONE_CLASSIC);
            click(RB_ITEM_TONE);
            click(RB_ITEM_TONE);
            pub_bytes[0] = 0u;
            click(RB_ITEM_TONE);
            assert(last_tone == FX_Z502_REC_BEEP_TONE_CUSTOM && open_kind == 0);
            assert(pub_bytes[0] == (half_rate ? 128u : 64u));
            for (uint32_t i = 0u; !half_rate && i < 64u; ++i) assert(stream_pcm[0][i] == (uint8_t)(i + 1u));
        }
    }
    return 0;
}
