/* Session switch, readback monitor, and PRECAP.CFG persistence for camera.photo.raw_precapture v1. */
#include "plugin.h"
#include "port_raw_precapture.h"

enum Action {
    ACT_NONE, ACT_OPEN_MENU, ACT_REGISTER,
    ACT_CFG_BIND, ACT_CFG_RD_OPEN, ACT_CFG_RD_READ, ACT_CFG_RD_CLOSE,
    ACT_CFG_WR_OPEN, ACT_CFG_WRITE, ACT_CFG_WR_CLOSE,
    ACT_POLL, ACT_OPEN_SERVICE, ACT_CLOSE_SERVICE, ACT_STATUS, ACT_SET, ACT_UPDATE
};

enum Phase {
    PH_OPEN_MENU, PH_REGISTER,
    PH_CFG_BIND, PH_CFG_RD_OPEN, PH_CFG_RD_READ, PH_CFG_RD_CLOSE,
    PH_CFG_WR_OPEN, PH_CFG_WRITE, PH_CFG_WR_CLOSE,
    PH_POLL, PH_OPEN_SERVICE, PH_CLOSE_SERVICE, PH_STATUS, PH_SET, PH_UPDATE
};

enum Command { CMD_NONE, CMD_ON, CMD_OFF };
enum Failure { FAIL_NONE, FAIL_ON_NOT_ACTIVE, FAIL_OFF_STILL_ON, FAIL_STATUS };

static struct {
    FxSdkClient client;
    enum Action awaiting;
    enum Phase phase;
    enum Command command;
    enum Failure failure;
    uint64_t menu, service, cfg, cfg_file;
    uint32_t owner, generation, row, retries, stopping;
    uint32_t known, actual, reason, mode, inflight;
    uint32_t marks, keeps, restores, fills, rejects;
    uint32_t refresh_due, cfg_dirty, cfg_tries, cfg_failed, boot_want_on;
} state;

static FxResult menu_call(const FxServiceModule *api, uint32_t command,
                          const void *data, uint32_t bytes) {
    return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.menu,
                           (FX_Z63_MENU2_VERSION << 8) | command, 0u, data, bytes);
}

static FxResult service_call(const FxServiceModule *api, uint32_t operation,
                             const void *data, uint32_t bytes) {
    return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.service,
                           operation, 0u, data, bytes);
}

static FxResult cfg_call(const FxServiceModule *api, uint32_t command,
                         const void *data, uint32_t bytes) {
    return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.cfg,
                           command, 0u, data, bytes);
}

static int status_valid(const FxServiceReply *reply, RawPrecaptureStatus *status) {
    if (reply->bytes != sizeof(*status)) return 0;
    copy_bytes(status, reply->data, sizeof(*status));
    if (status->enabled > 1u || status->reason > RAW_PRECAPTURE_FAILED) return 0;
    for (uint32_t i = 0u; i < sizeof(status->reserved) / sizeof(status->reserved[0]); ++i)
        if (status->reserved[i]) return 0;
    return 1;
}

static int time_reached(uint32_t now, uint32_t due) {
    return (int32_t)(now - due) >= 0;
}

static void begin_command(enum Command command) {
    state.command = command;
    state.failure = FAIL_NONE;
    state.retries = 0u;
    if (state.service) state.phase = PH_SET;
    else if (command == CMD_ON) state.phase = PH_OPEN_SERVICE;
    else state.phase = PH_UPDATE;
}

static void remember_status(const RawPrecaptureStatus *status) {
    const enum Command cmd = state.command;
    state.known = 1u;
    state.actual = status->enabled;
    state.reason = status->reason;
    state.mode = status->mode;
    state.inflight = status->inflight;
    state.marks = status->marks;
    state.keeps = status->keeps;
    state.restores = status->restores;
    state.fills = status->fills;
    state.rejects = status->rejects;
    if (state.failure == FAIL_STATUS) state.failure = FAIL_NONE;
    if (cmd == CMD_ON) {
        if (!state.actual) state.failure = FAIL_ON_NOT_ACTIVE;
        else if (state.cfg && !state.boot_want_on) { state.cfg_dirty = 1u; state.cfg_tries = 0u; }
    } else if (cmd == CMD_OFF) {
        if (state.actual) state.failure = FAIL_OFF_STILL_ON;
        else if (state.cfg) { state.cfg_dirty = 1u; state.cfg_tries = 0u; }
    }
    state.boot_want_on = 0u;
    state.command = CMD_NONE;
    state.phase = PH_UPDATE;
}

static void consume_cfg(enum Action action, const FxServiceReply *reply) {
    if (action == ACT_CFG_BIND) {
        state.cfg = (reply->result == FX_OK && reply->value[0]) ? reply->value[0] : 0u;
        state.phase = state.cfg ? PH_CFG_RD_OPEN : PH_OPEN_SERVICE;
    } else if (action == ACT_CFG_RD_OPEN) {
        if (reply->result == FX_OK && reply->value[0]) {
            state.cfg_tries = 0u;
            state.cfg_file = reply->value[0];
            state.phase = PH_CFG_RD_READ;
        } else if (reply->result != FX_EMPTY && state.cfg_tries < 4u) {
            ++state.cfg_tries;
            state.phase = PH_CFG_RD_OPEN;
        } else {
            state.cfg_tries = 0u;
            state.phase = PH_OPEN_SERVICE;
        }
    } else if (action == ACT_CFG_RD_READ) {
        uint32_t vals[3] = {0};
        if (reply->result == FX_OK && plugin.cfg &&
            z502_cfg_decode(reply->data, reply->bytes, plugin.cfg, vals) && vals[0] <= 1u) {
            state.boot_want_on = vals[0];
        }
        state.phase = PH_CFG_RD_CLOSE;
    } else if (action == ACT_CFG_RD_CLOSE) {
        state.cfg_file = 0u;
        if (state.boot_want_on) state.command = CMD_ON;
        state.phase = PH_OPEN_SERVICE;
    } else if (action == ACT_CFG_WR_OPEN) {
        if (reply->result == FX_OK && reply->value[0]) {
            state.cfg_file = reply->value[0];
            state.cfg_failed = 0u;
            state.phase = PH_CFG_WRITE;
        } else {
            if (++state.cfg_tries >= 3u) { state.cfg_dirty = 0u; state.cfg_tries = 0u; }
            state.phase = PH_POLL;
        }
    } else if (action == ACT_CFG_WRITE) {
        state.cfg_failed = (reply->result != FX_OK || reply->value[0] != Z502_CFG_BYTES) ? 1u : 0u;
        state.phase = PH_CFG_WR_CLOSE;
    } else {
        state.cfg_file = 0u;
        if (state.cfg_failed || reply->result != FX_OK) {
            state.cfg_failed = 0u;
            if (++state.cfg_tries >= 3u) { state.cfg_dirty = 0u; state.cfg_tries = 0u; }
        } else {
            state.cfg_dirty = 0u;
            state.cfg_tries = 0u;
        }
        state.phase = PH_POLL;
    }
}

static int consume(const FxServiceReply *reply, uint64_t now) {
    const enum Action action = state.awaiting;
    state.awaiting = ACT_NONE;
    if (action >= ACT_CFG_BIND && action <= ACT_CFG_WR_CLOSE) {
        consume_cfg(action, reply);
        return 1;
    }
    if (reply->result == FX_BUSY && state.retries++ < 3u) return 1;
    state.retries = 0u;

    if (action == ACT_POLL) {
        if (reply->result == FX_EMPTY) {
            if (state.cfg_dirty && state.cfg) state.phase = PH_CFG_WR_OPEN;
            else if (time_reached((uint32_t)now, state.refresh_due))
                state.phase = state.service ? PH_STATUS : PH_OPEN_SERVICE;
            return 1;
        }
        if (reply->result != FX_OK) return 0;
        FxZ63Menu2Event event;
        if (reply->bytes != sizeof(event)) return 0;
        copy_bytes(&event, reply->data, sizeof(event));
        if (event.handle != state.row || event.reserved || event.event != 1u || event.value > 1u)
            return 0;
        state.boot_want_on = 0u;
        begin_command(event.value ? CMD_ON : CMD_OFF);
        return 1;
    }

    if (action == ACT_OPEN_SERVICE) {
        if (reply->result == FX_OK) {
            if (!reply->value[0]) return 0;
            state.service = reply->value[0];
            state.phase = (state.command == CMD_NONE) ? PH_STATUS : PH_SET;
            return 1;
        }
        state.service = 0u;
        state.known = 0u;
        state.command = CMD_NONE;
        state.boot_want_on = 0u;
        state.failure = FAIL_NONE;
        state.refresh_due = (uint32_t)now + plugin.refresh_ms;
        state.phase = PH_UPDATE;
        return 1;
    }

    if (action == ACT_CLOSE_SERVICE) {
        state.service = 0u;
        state.phase = PH_UPDATE;
        return 1;
    }

    if (action == ACT_STATUS) {
        RawPrecaptureStatus status;
        if (reply->result == FX_OK && status_valid(reply, &status)) {
            remember_status(&status);
            state.refresh_due = (uint32_t)now + plugin.refresh_ms;
            return 1;
        }
        state.known = 0u;
        state.command = CMD_NONE;
        state.boot_want_on = 0u;
        state.failure = FAIL_STATUS;
        state.refresh_due = (uint32_t)now + plugin.refresh_ms;
        /* A dead handle must be closed: until then Core answers every open with the same one. */
        state.phase = (reply->result == FX_STALE || reply->result == FX_CLOSE ||
                       reply->result == FX_STATE) ? PH_CLOSE_SERVICE : PH_UPDATE;
        return 1;
    }

    if (action == ACT_SET) {
        if (reply->result == FX_OK) {
            state.phase = PH_STATUS;
            return 1;
        }
        if (reply->result == FX_STALE || reply->result == FX_CLOSE) {
            state.known = 0u;
            state.command = CMD_NONE;
            state.boot_want_on = 0u;
            state.failure = FAIL_STATUS;
            state.refresh_due = (uint32_t)now + plugin.refresh_ms;
            state.phase = PH_CLOSE_SERVICE;
        } else {
            state.phase = PH_STATUS;
        }
        return 1;
    }

    if (reply->result != FX_OK) return 0;
    switch (action) {
    case ACT_OPEN_MENU:
        if (!reply->value[0]) return 0;
        state.menu = reply->value[0];
        state.phase = PH_REGISTER;
        break;
    case ACT_REGISTER:
        if (!reply->value[0] || reply->value[0] > UINT32_MAX) return 0;
        state.row = (uint32_t)reply->value[0];
        state.phase = plugin.cfg ? PH_CFG_BIND : PH_OPEN_SERVICE;
        break;
    case ACT_UPDATE:
        state.phase = (state.cfg_dirty && state.cfg) ? PH_CFG_WR_OPEN : PH_POLL;
        break;
    default:
        return 0;
    }
    return 1;
}

static size_t append_str(char *buf, size_t pos, size_t cap, const char *s) {
    while (*s && pos + 1u < cap) buf[pos++] = *s++;
    buf[pos] = '\0';
    return pos;
}

static size_t append_u32(char *buf, size_t pos, size_t cap, uint32_t v) {
    char tmp[12];
    size_t n = 0u;
    do { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; } while (v && n < sizeof(tmp));
    while (n && pos + 1u < cap) buf[pos++] = tmp[--n];
    buf[pos] = '\0';
    return pos;
}

static void format_diag(Label dst, const char *prefix) {
    char buf[FX_Z63_MENU2_OPTION_UTF16];
    size_t pos = 0u;
    if (state.fills) {
        pos = append_str(buf, pos, sizeof(buf), prefix);
        pos = append_str(buf, pos, sizeof(buf), " f=");
        pos = append_u32(buf, pos, sizeof(buf), state.fills);
        (void)append_str(buf, pos, sizeof(buf), ")");
    } else {
        pos = append_str(buf, pos, sizeof(buf), "On (m");
        pos = append_u32(buf, pos, sizeof(buf), state.marks);
        pos = append_str(buf, pos, sizeof(buf), " k");
        pos = append_u32(buf, pos, sizeof(buf), state.keeps);
        pos = append_str(buf, pos, sizeof(buf), " r");
        pos = append_u32(buf, pos, sizeof(buf), state.rejects);
        (void)append_str(buf, pos, sizeof(buf), ")");
    }
    text(dst, buf);
}

static void labels(Label off, Label on, uint32_t *selected) {
    const int ready = state.reason == RAW_PRECAPTURE_READY;
    if (!state.service) {
        text(off, "Off (unbound)");
        text(on, "On (no service)");
        *selected = 0u;
        return;
    }
    if (!state.known) {
        text(off, "Off (status ?)");
        text(on, "On (status ?)");
        *selected = state.actual;
        return;
    }
    *selected = state.actual;
    text(off, !state.actual && state.inflight ? "Off (draining)" : "Off");
    if (!state.actual) {
        if (state.failure == FAIL_ON_NOT_ACTIVE) text(on, "On (not active)");
        else if (!ready && state.reason == RAW_PRECAPTURE_TAKEN) text(on, "On (route busy)");
        else if (!ready) text(on, "On (fault)");
        else text(on, "On");
        return;
    }
    if (state.failure == FAIL_OFF_STILL_ON) text(on, "On (still on)");
    else if (!ready && state.reason == RAW_PRECAPTURE_TAKEN) text(on, "On (route busy)");
    else if (!ready) text(on, "On (fault)");
    else if (state.mode != RAW_PRECAPTURE_MODE_C15 && state.mode != RAW_PRECAPTURE_MODE_C30) {
        if (state.fills || state.rejects) format_diag(on, "On (w");
        else text(on, "On (wait mode)");
    } else if (state.inflight) {
        text(on, "On (in flight)");
    } else if (state.fills || state.rejects) {
        format_diag(on, "On (RAW");
    } else {
        text(on, "On (RAW)");
    }
}

static FxResult submit_cfg(const FxServiceModule *api) {
    if (state.phase == PH_CFG_BIND) {
        state.awaiting = ACT_CFG_BIND;
        return fx_sdk_open(&state.client, api, Z502_CFG_BINDING, Z502_CFG_VERSION);
    }
    if (state.phase == PH_CFG_RD_OPEN || state.phase == PH_CFG_WR_OPEN) {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.mode = (state.phase == PH_CFG_RD_OPEN) ? FX_FILE_READ_ONLY : FX_FILE_WRITE_TRUNCATE;
        z502_cfg_name(&req, plugin.cfg);
        state.awaiting = (state.phase == PH_CFG_RD_OPEN) ? ACT_CFG_RD_OPEN : ACT_CFG_WR_OPEN;
        return cfg_call(api, FX_FILE_OPEN, &req, sizeof(req));
    }
    if (state.phase == PH_CFG_RD_READ) {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = state.cfg_file;
        req.bytes = Z502_CFG_BYTES;
        state.awaiting = ACT_CFG_RD_READ;
        return cfg_call(api, FX_FILE_READ, &req, sizeof(req));
    }
    if (state.phase == PH_CFG_WRITE) {
        Z502CfgWrite w;
        z502_cfg_zero(&w, sizeof(w));
        w.req.handle = state.cfg_file;
        w.req.bytes = Z502_CFG_BYTES;
        z502_cfg_encode(w.record, plugin.cfg, state.actual, 0u, 0u);
        state.awaiting = ACT_CFG_WRITE;
        return cfg_call(api, FX_FILE_WRITE, &w, sizeof(w));
    }
    FxFileRequest req;
    z502_cfg_zero(&req, sizeof(req));
    req.handle = state.cfg_file;
    state.awaiting = (state.phase == PH_CFG_RD_CLOSE) ? ACT_CFG_RD_CLOSE : ACT_CFG_WR_CLOSE;
    return cfg_call(api, FX_FILE_CLOSE, &req, sizeof(req));
}

static FxResult submit(const FxServiceModule *api) {
    if (state.phase >= PH_CFG_BIND && state.phase <= PH_CFG_WR_CLOSE) return submit_cfg(api);
    switch (state.phase) {
    case PH_OPEN_MENU:
        state.awaiting = ACT_OPEN_MENU;
        return fx_sdk_open(&state.client, api, FX_Z63_MENU_BINDING, FX_Z63_MENU_VERSION);
    case PH_REGISTER: {
        FxZ63Menu2Row row = {0};
        row.size = sizeof(row);
        row.version = FX_Z63_MENU2_VERSION;
        row.place = plugin.place;
        row.order = plugin.order;
        row.control = FX_Z63_MENU2_CONTROL_CHOICE;
        row.visible = row.enabled = 1u;
        row.option_count = 2u;
        row.value = 0u;
        copy_bytes(row.id, plugin.id, sizeof(row.id));
        copy_bytes(row.title_zh, plugin.title_zh[0] ? plugin.title_zh : plugin.title, sizeof(row.title_zh));
        copy_bytes(row.title_en, plugin.title, sizeof(row.title_en));
        copy_bytes(row.help_zh, plugin.help_zh[0] ? plugin.help_zh : plugin.help, sizeof(row.help_zh));
        copy_bytes(row.help_en, plugin.help, sizeof(row.help_en));
        text(row.options[0], "Off");
        text(row.options[1], "On");
        state.awaiting = ACT_REGISTER;
        return menu_call(api, FX_Z63_MENU2_REGISTER, &row, sizeof(row));
    }
    case PH_POLL: {
        FxZ63MenuHandle handle = {state.row, 0u};
        state.awaiting = ACT_POLL;
        return menu_call(api, FX_Z63_MENU2_EVENT, &handle, sizeof(handle));
    }
    case PH_OPEN_SERVICE:
        state.awaiting = ACT_OPEN_SERVICE;
        return fx_sdk_open(&state.client, api, plugin.service, plugin.version);
    case PH_CLOSE_SERVICE:
        state.awaiting = ACT_CLOSE_SERVICE;
        return fx_sdk_platform(&state.client, api, FX_BIND_CLOSE, state.service, 0u, 0u, 0, 0u);
    case PH_STATUS:
        state.awaiting = ACT_STATUS;
        return service_call(api, RAW_PRECAPTURE_STATUS, 0, 0u);
    case PH_SET: {
        RawPrecaptureSet set = {state.command == CMD_ON ? 1u : 0u, 0u};
        state.awaiting = ACT_SET;
        return service_call(api, RAW_PRECAPTURE_SET, &set, sizeof(set));
    }
    case PH_UPDATE: {
        FxZ63Menu2Update update = {0};
        uint32_t selected = 0u;
        labels(update.options[0], update.options[1], &selected);
        update.handle = state.row;
        update.visible = update.enabled = 1u;
        update.value = selected;
        state.awaiting = ACT_UPDATE;
        return menu_call(api, FX_Z63_MENU2_UPDATE, &update, sizeof(update));
    }
    default:
        return FX_STATE;
    }
}

static FxResult stop(const FxServiceModule *api) {
    state.stopping = 1u;
    state.client.pending = 0u;
    state.awaiting = ACT_NONE;
    if (state.cfg_file && state.cfg) {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = state.cfg_file;
        state.cfg_file = 0u;
        return cfg_call(api, FX_FILE_CLOSE, &req, sizeof(req));
    }
    const uint64_t handle = state.service ? state.service : state.cfg ? state.cfg : state.menu;
    if (!handle) return fx_sdk_submit(&state.client, api, FX_S_EVENT, 0, 0, 0u);
    if (state.service) state.service = 0u;
    else if (state.cfg) state.cfg = 0u;
    else state.menu = 0u;
    return fx_sdk_platform(&state.client, api, FX_BIND_CLOSE, handle, 0u, 0u, 0, 0u);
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
        const FxResult rc = fx_sdk_take(&state.client, api, &reply);
        if (rc == FX_BUSY) return 0;
        if (rc != FX_OK || !consume(&reply, api->time_ms)) return 5;
    }
    return submit(api) == FX_OK ? 0 : 6;
}
