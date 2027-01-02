/* Z50II Slot 14 bidirectional H.265 bitrate control (50%..200%, capped at
 * HEVC Level 6.1 hardware ceiling of 480 Mbps table / 400 Mbps encoder).
 *
 * Saves confirmed selection to <boot>:\FENESTRA\H265RATE.CFG via card.files
 * and restores automatically on next cold boot; absent/invalid file means Off. */
#include "fenestra_sdk.h"
#include "port_menu.h"
#include "port_video_rates.h"
#include "../../common/cfg.h"

#define H265_CFG_NAME "H265RATE.CFG"

enum Phase {
    OPEN_MENU, REGISTER_ROW, UPDATE_LIST,
    CFG_BIND, CFG_RD_OPEN, CFG_RD_READ, CFG_RD_CLOSE,
    CFG_WR_OPEN, CFG_WRITE, CFG_WR_CLOSE,
    POLL, OPEN_RATE, READ_RATE, SET_RATE, CLEAR_RATE, CLOSE_RATE, UNLOAD_SELF
};
enum Notice { NORMAL, BUSY, UNAVAILABLE, DEFERRED, FAILED };

static const uint32_t k_percent[] = { 100u, 50u, 75u, 90u, 120u, 150u, 200u };
#define CHOICES (sizeof(k_percent) / sizeof(k_percent[0]))
_Static_assert(CHOICES <= FX_Z63_MENU2_LIST_CHUNK, "single menu update");
_Static_assert(H265_RATE_VERSION == RWHQ_VERSION, "H.265 wire version");

static const FxZ63Menu2Row k_row = {
    .size = sizeof(FxZ63Menu2Row), .version = FX_Z63_MENU2_VERSION,
    .id = "z502_h265_rate", .place = FX_Z63_MENU_PLACE_CAT_VIDEO,
    .control = FX_Z63_MENU2_CONTROL_LIST, .order = 15, .visible = 1u, .enabled = 1u,
    .title_zh = u"H.265 码率", .title_en = u"H.265 bitrate",
    .help_zh = u"双向调节 H.265 录像码率 (50%-200%，最高400M)",
    .help_en = u"Scale H.265 bitrate (50%-200%, max 400M)"
};

static struct {
    FxSdkClient client;
    enum Phase phase;
    enum Notice notice;
    uint64_t menu, rate, cfg, cfg_file;
    uint32_t owner, generation, handle, retries, stopping;
    uint32_t selected, requested, revision;
    uint32_t cfg_loaded, cfg_dirty, cfg_tries, cfg_failed, restoring_boot, self_unload;
} state;

static FxResult menu_call(const FxServiceModule *api, uint32_t op, const void *data, uint32_t bytes) {
    return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.menu,
                           (FX_Z63_MENU2_VERSION << 8) | op, 0u, data, bytes);
}

static FxResult cfg_call(const FxServiceModule *api, uint32_t cmd, const void *data, uint32_t bytes) {
    return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.cfg, cmd, 0u, data, bytes);
}

static FxResult update_list(const FxServiceModule *api) {
    typedef uint16_t Label[FX_Z63_MENU2_LIST_LABEL_UTF16 - 2u];
    static const Label labels[CHOICES] = {
        u"关闭 (100%)", u"50% (省空间)", u"75%", u"90%",
        u"120% (高码率)", u"150% (高码率)", u"200% (最高400M)"
    };
    static const Label busy[CHOICES] = {
        u"关闭 (录像中)", u"50% (录像中)", u"75% (录像中)", u"90% (录像中)",
        u"120% (录像中)", u"150% (录像中)", u"200% (录像中)"
    };
    static const Label off[] = {
        [UNAVAILABLE] = u"关闭 (不可用)",
        [DEFERRED] = u"关闭 (录完恢复)",
        [FAILED] = u"关闭 (重试)"
    };
    FxZ63Menu2ListChunk chunk = { .handle = state.handle, .total = CHOICES,
                                  .count = CHOICES, .selected = state.selected };
    for (uint32_t i = 0u; i < CHOICES; ++i) {
        uint16_t *line = chunk.labels[i];
        line[0] = (i == state.selected) ? '*' : ' ';
        line[1] = ' ';
        const uint16_t *text = labels[i];
        if (i == state.selected && state.notice == BUSY) text = busy[i];
        else if (!i && state.notice != NORMAL && state.notice != BUSY) text = off[state.notice];
        __builtin_memcpy(line + 2, text, sizeof(Label));
    }
    return menu_call(api, FX_Z63_MENU2_LIST_SET, &chunk, sizeof(chunk));
}

static FxResult submit_cfg(const FxServiceModule *api) {
    if (state.phase == CFG_BIND)
        return fx_sdk_open(&state.client, api, Z502_CFG_BINDING, Z502_CFG_VERSION);
    if (state.phase == CFG_RD_OPEN || state.phase == CFG_WR_OPEN) {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.mode = (state.phase == CFG_RD_OPEN) ? FX_FILE_READ_ONLY : FX_FILE_WRITE_TRUNCATE;
        z502_cfg_name(&req, H265_CFG_NAME);
        return cfg_call(api, FX_FILE_OPEN, &req, sizeof(req));
    }
    if (state.phase == CFG_RD_READ) {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = state.cfg_file;
        req.bytes = Z502_CFG_BYTES;
        return cfg_call(api, FX_FILE_READ, &req, sizeof(req));
    }
    if (state.phase == CFG_WRITE) {
        Z502CfgWrite w;
        z502_cfg_zero(&w, sizeof(w));
        w.req.handle = state.cfg_file;
        w.req.bytes = Z502_CFG_BYTES;
        z502_cfg_encode(w.record, H265_CFG_NAME, state.selected, k_percent[state.selected], 0u);
        return cfg_call(api, FX_FILE_WRITE, &w, sizeof(w));
    }
    FxFileRequest req;
    z502_cfg_zero(&req, sizeof(req));
    req.handle = state.cfg_file;
    return cfg_call(api, FX_FILE_CLOSE, &req, sizeof(req));
}

static FxResult submit(const FxServiceModule *api) {
    if (state.phase >= CFG_BIND && state.phase <= CFG_WR_CLOSE) return submit_cfg(api);
    switch (state.phase) {
    case OPEN_MENU:
        return fx_sdk_open(&state.client, api, FX_Z63_MENU_BINDING, FX_Z63_MENU_VERSION);
    case REGISTER_ROW:
        return menu_call(api, FX_Z63_MENU2_REGISTER, &k_row, sizeof(k_row));
    case UPDATE_LIST:
        return update_list(api);
    case POLL: {
        FxZ63MenuHandle h = {state.handle, 0u};
        return menu_call(api, FX_Z63_MENU2_EVENT, &h, sizeof(h));
    }
    case OPEN_RATE:
        return fx_sdk_open(&state.client, api, H265_RATE_NAME, H265_RATE_VERSION);
    case READ_RATE:
    case CLEAR_RATE:
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.rate,
                               state.phase == READ_RATE ? RWHQ_OP_STATUS : RWHQ_OP_CLEAR, 0u, 0, 0u);
    case SET_RATE: {
        RwhqRequest req = {
            .size = sizeof(req), .version = RWHQ_VERSION, .expected_revision = state.revision,
            .percent = k_percent[state.requested], .formats = FX_Z502_H265_FORMATS
        };
        return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.rate, RWHQ_OP_SET,
                               0u, &req, sizeof(req));
    }
    case CLOSE_RATE:
        return fx_sdk_platform(&state.client, api, FX_BIND_CLOSE, state.rate, 0u, 0u, 0, 0u);
    case UNLOAD_SELF:
        return menu_call(api, FX_Z63_MENU2_UNLOAD_SELF, 0, 0u);
    default:
        return FX_STATE;
    }
}

static void finish(enum Notice notice, int mark_save) {
    state.notice = notice;
    state.restoring_boot = 0u;
    if (notice != BUSY) state.selected = 0u;
    state.requested = state.selected;
    if (mark_save && state.cfg) { state.cfg_dirty = 1u; state.cfg_tries = 0u; }
    state.phase = (state.rate && !state.selected) ? CLOSE_RATE : UPDATE_LIST;
}

static void rate_reply(const FxServiceReply *reply) {
    if (state.phase == OPEN_RATE && reply->result == FX_OK) state.rate = reply->value[0];
    if (reply->result == FX_BUSY) {
        finish(state.phase == CLEAR_RATE ? DEFERRED : BUSY, state.phase == CLEAR_RATE);
        return;
    }
    if (reply->result != FX_OK || !state.rate) {
        finish(reply->result == FX_CAPABILITY ? UNAVAILABLE : FAILED, 0);
        return;
    }
    if (state.phase == OPEN_RATE) { state.phase = READ_RATE; return; }
    RwhqStatus st;
    if (reply->bytes != sizeof(st)) { finish(FAILED, 0); return; }
    __builtin_memcpy(&st, reply->data, sizeof(st));
    if (st.size != sizeof(st) || st.version != RWHQ_VERSION || !st.revision) { finish(FAILED, 0); return; }
    if (st.restoring) { finish(DEFERRED, 1); return; }
    if (st.available != 1u || (st.unverified & (RWHQ_UNVERIFIED_ROW_COPY |
            RWHQ_UNVERIFIED_SESSION | RWHQ_UNVERIFIED_RATE_USERS))) {
        finish(UNAVAILABLE, 0);
        return;
    }
    uint32_t expected = (state.phase == READ_RATE) ? state.selected : state.requested;
    if (st.percent != k_percent[expected] || st.formats != (expected ? FX_Z502_H265_FORMATS : 0u)) {
        finish(FAILED, 0);
        return;
    }
    if (state.phase == READ_RATE) {
        if (st.blocked_by == RWHQ_REASON_RECORDING) { finish(BUSY, 0); return; }
        if (st.writable != 1u || st.blocked_by != RWHQ_REASON_NONE) { finish(UNAVAILABLE, 0); return; }
        state.revision = st.revision;
        state.phase = SET_RATE;
    } else if (state.phase == SET_RATE) {
        if (st.revision == state.revision || st.last_failure) { finish(FAILED, 0); return; }
        state.selected = state.requested;
        if (!state.restoring_boot && state.cfg) { state.cfg_dirty = 1u; state.cfg_tries = 0u; }
        state.restoring_boot = 0u;
        state.phase = UPDATE_LIST;
    } else {
        finish(NORMAL, 1);
    }
}

static void consume_cfg(const FxServiceReply *r) {
    if (state.phase == CFG_BIND) {
        state.cfg = (r->result == FX_OK && r->value[0]) ? r->value[0] : 0u;
        state.phase = state.cfg ? CFG_RD_OPEN : POLL;
        if (!state.cfg) state.cfg_loaded = 1u;
    } else if (state.phase == CFG_RD_OPEN) {
        if (r->result == FX_OK && r->value[0]) {
            state.cfg_file = r->value[0];
            state.cfg_tries = 0u;
            state.phase = CFG_RD_READ;
        } else if (r->result != FX_EMPTY && ++state.cfg_tries < 4u) {
            state.phase = CFG_RD_OPEN;
        } else {
            state.cfg_tries = 0u;
            state.cfg_loaded = 1u;
            state.phase = POLL;
        }
    } else if (state.phase == CFG_RD_READ) {
        uint32_t vals[3] = {0};
        if (r->result == FX_OK && z502_cfg_decode(r->data, r->bytes, H265_CFG_NAME, vals) &&
            vals[0] < CHOICES && vals[1] == k_percent[vals[0]]) {
            state.requested = vals[0];
        } else {
            state.requested = 0u;
        }
        state.phase = CFG_RD_CLOSE;
    } else if (state.phase == CFG_RD_CLOSE) {
        state.cfg_file = 0u;
        state.cfg_loaded = 1u;
        if (state.requested > 0u) {
            state.restoring_boot = 1u;
            state.phase = OPEN_RATE;
        } else {
            state.phase = POLL;
        }
    } else if (state.phase == CFG_WR_OPEN) {
        if (r->result == FX_OK && r->value[0]) {
            state.cfg_file = r->value[0];
            state.cfg_failed = 0u;
            state.phase = CFG_WRITE;
        } else {
            if (++state.cfg_tries >= 3u) { state.cfg_dirty = 0u; state.cfg_tries = 0u; }
            state.phase = POLL;
        }
    } else if (state.phase == CFG_WRITE) {
        state.cfg_failed = (r->result != FX_OK || r->value[0] != Z502_CFG_BYTES) ? 1u : 0u;
        state.phase = CFG_WR_CLOSE;
    } else {
        state.cfg_file = 0u;
        if (state.cfg_failed || r->result != FX_OK) {
            state.cfg_failed = 0u;
            if (++state.cfg_tries >= 3u) { state.cfg_dirty = 0u; state.cfg_tries = 0u; }
        } else {
            state.cfg_dirty = 0u;
            state.cfg_tries = 0u;
        }
        state.phase = POLL;
    }
}

static int consume(const FxServiceReply *reply) {
    if (state.phase >= OPEN_RATE && state.phase <= CLEAR_RATE) { rate_reply(reply); return 1; }
    if (state.phase >= CFG_BIND && state.phase <= CFG_WR_CLOSE) { consume_cfg(reply); return 1; }
    if (reply->result == FX_BUSY && state.retries++ < 3u) return 1;
    state.retries = 0u;
    if (state.phase == UNLOAD_SELF) {
        state.phase = POLL;
        return 1;
    }
    if (state.phase == POLL && reply->result == FX_EMPTY) {
        if (state.cfg_dirty && state.cfg) state.phase = CFG_WR_OPEN;
        else if (state.self_unload && !state.selected && !state.rate) {
            state.self_unload = 0u;
            state.phase = UNLOAD_SELF;
        }
        return 1;
    }
    if (reply->result != FX_OK && !(state.phase == CLOSE_RATE && reply->result == FX_STALE)) return 0;
    switch (state.phase) {
    case OPEN_MENU:
        if (!reply->value[0]) return 0;
        state.menu = reply->value[0];
        state.phase = REGISTER_ROW;
        break;
    case REGISTER_ROW:
        if (!reply->value[0] || reply->value[0] > UINT32_MAX) return 0;
        state.handle = (uint32_t)reply->value[0];
        state.phase = UPDATE_LIST;
        break;
    case UPDATE_LIST:
        if (!state.cfg_loaded) state.phase = CFG_BIND;
        else if (state.cfg_dirty && state.cfg) state.phase = CFG_WR_OPEN;
        else state.phase = POLL;
        break;
    case POLL: {
        FxZ63Menu2Event ev;
        if (reply->bytes != sizeof(ev)) return 0;
        __builtin_memcpy(&ev, reply->data, sizeof(ev));
        if (ev.handle != state.handle || ev.event != 1u || ev.reserved || ev.value >= CHOICES) return 0;
        state.notice = NORMAL;
        state.requested = ev.value;
        state.self_unload = ev.value ? 0u : 1u;
        if (!ev.value) {
            if (state.rate) state.phase = CLEAR_RATE;
            else {
                if (state.cfg) { state.cfg_dirty = 1u; state.cfg_tries = 0u; }
                state.phase = UPDATE_LIST;
            }
        }
        else if (ev.value == state.selected) state.phase = UPDATE_LIST;
        else state.phase = state.rate ? READ_RATE : OPEN_RATE;
        break;
    }
    case CLOSE_RATE:
        state.rate = 0u;
        state.phase = UPDATE_LIST;
        break;
    default:
        return 0;
    }
    return 1;
}

static FxResult stop(const FxServiceModule *api) {
    state.stopping = 1u;
    state.client.pending = 0u;
    if (state.cfg_file && state.cfg) {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = state.cfg_file;
        state.cfg_file = 0u;
        return cfg_call(api, FX_FILE_CLOSE, &req, sizeof(req));
    }
    uint64_t handle = state.rate ? state.rate : state.cfg ? state.cfg : state.menu;
    if (!handle) return fx_sdk_submit(&state.client, api, FX_S_EVENT, 0, 0, 0u);
    if (state.rate) state.rate = 0u;
    else if (state.cfg) state.cfg = 0u;
    else state.menu = 0u;
    return fx_sdk_platform(&state.client, api, FX_BIND_CLOSE, handle, 0u, 0u, 0, 0u);
}

int fenestra_module_entry(const FxModuleServices *base) {
    if (!base || base->abi != FX_ABI || base->bytes != sizeof(FxServiceModule)) return 1;
    const FxServiceModule *api = (const FxServiceModule *)base;
    if (!api->exchange || api->service_abi != FX_SERVICE_ABI || !api->owner || !api->generation) return 2;
    if (!state.owner) { state.owner = api->owner; state.generation = api->generation; }
    if (state.owner != api->owner || state.generation != api->generation) return 3;
    if (api->event == FX_EVENT_STOP || state.stopping) return stop(api) == FX_OK ? 0 : 4;
    if (state.client.pending) {
        FxServiceReply reply;
        FxResult rc = fx_sdk_take(&state.client, api, &reply);
        if (rc == FX_BUSY) return 0;
        if (rc != FX_OK || !consume(&reply)) return 5;
    }
    return submit(api) == FX_OK ? 0 : 6;
}
