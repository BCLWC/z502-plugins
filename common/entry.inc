/* One independent state machine per WLM. Never keep pointers into a reply.
 *
 * Each confirmed menu choice is stored in <boot>:\FENESTRA\<plugin.cfg>
 * through the Core "card.files" binding and restored before the row's first
 * menu update. A missing or invalid file leaves the first-run Off default;
 * an unavailable binding keeps the choice session-only. */
#include "plugin.h"

enum Phase {
    MENU, REGISTER, POLL, UNLOAD_SELF, OPEN, APPLY, CLOSE, UPDATE,
    CFG_BIND, CFG_RD_OPEN, CFG_RD_READ, CFG_RD_CLOSE,
    CFG_WR_OPEN, CFG_WRITE, CFG_WR_CLOSE
};
static struct {
    FxSdkClient client;
    enum Phase phase;
    uint64_t menu, service, sampled, cfg;
    uint32_t owner, generation, row, want, retries, stopping, failed;
    uint64_t cfg_file;
    uint32_t cfg_dirty, cfg_tries, cfg_failed, self_unload;
    Label label;
} state;

#ifdef Z502_LIST_MENU
#define STATE_LIMIT choice_count
#else
#define STATE_LIMIT 2u
#endif

static FxResult menu_call(const FxServiceModule *api, uint32_t command,
                          const void *data, uint32_t bytes) {
    return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.menu,
                           (FX_Z63_MENU2_VERSION << 8) | command, 0u, data, bytes);
}

static FxResult cfg_call(const FxServiceModule *api, uint32_t command,
                         const void *data, uint32_t bytes) {
    return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.cfg, command, 0u, data, bytes);
}

static FxResult submit(const FxServiceModule *api) {
    switch (state.phase) {
    case MENU:
        return fx_sdk_open(&state.client, api, FX_Z63_MENU_BINDING, FX_Z63_MENU_VERSION);
    case REGISTER: {
        FxZ63Menu2Row row = {0};
        row.size = sizeof(row);
        row.version = FX_Z63_MENU2_VERSION;
        row.place = plugin.place;
        row.order = plugin.order;
#ifdef Z502_LIST_MENU
        row.control = FX_Z63_MENU2_CONTROL_LIST;
        row.visible = row.enabled = 1u;
#else
        row.control = FX_Z63_MENU2_CONTROL_CHOICE;
        row.visible = row.enabled = 1u;
        row.option_count = 2u;
#endif
        copy_bytes(row.id, plugin.id, sizeof(row.id));
        copy_bytes(row.title_zh, plugin.title_zh[0] ? plugin.title_zh : plugin.title, sizeof(row.title_zh));
        copy_bytes(row.title_en, plugin.title, sizeof(row.title_en));
        copy_bytes(row.help_zh, plugin.help_zh[0] ? plugin.help_zh : plugin.help, sizeof(row.help_zh));
        copy_bytes(row.help_en, plugin.help, sizeof(row.help_en));
#ifndef Z502_LIST_MENU
        text(row.options[0], "Off");
        text(row.options[1], "...");
#endif
        return menu_call(api, FX_Z63_MENU2_REGISTER, &row, sizeof(row));
    }
    case POLL: {
        FxZ63MenuHandle handle = {state.row, 0u};
        return menu_call(api, FX_Z63_MENU2_EVENT, &handle, sizeof(handle));
    }
    case UNLOAD_SELF:
        return menu_call(api, FX_Z63_MENU2_UNLOAD_SELF, 0, 0u);
    case OPEN:
        return fx_sdk_open(&state.client, api, plugin.service, plugin.version);
    case APPLY:
        return request(&state.client, api, state.service, state.want);
    case CLOSE:
        return fx_sdk_platform(&state.client, api, FX_BIND_CLOSE, state.service, 0, 0, 0, 0);
    case UPDATE: {
#ifdef Z502_LIST_MENU
        return list_update(&state.client, api, state.menu, state.row, state.want, state.failed);
#else
        FxZ63Menu2Update upd = {0};
        upd.handle = state.row;
        upd.visible = upd.enabled = 1u;
        upd.value = state.want;
        text(upd.options[0], state.failed ? "Off (retry)" : "Off");
        if (state.want) copy_bytes(upd.options[1], state.label, sizeof(state.label));
        else text(upd.options[1], "...");
        return menu_call(api, FX_Z63_MENU2_UPDATE, &upd, sizeof(upd));
#endif
    }
    case CFG_BIND:
        return fx_sdk_open(&state.client, api, Z502_CFG_BINDING, Z502_CFG_VERSION);
    case CFG_RD_OPEN: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.mode = FX_FILE_READ_ONLY;
        z502_cfg_name(&req, plugin.cfg);
        return cfg_call(api, FX_FILE_OPEN, &req, sizeof(req));
    }
    case CFG_RD_READ: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = state.cfg_file;
        req.bytes = Z502_CFG_BYTES;
        return cfg_call(api, FX_FILE_READ, &req, sizeof(req));
    }
    case CFG_RD_CLOSE: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = state.cfg_file;
        return cfg_call(api, FX_FILE_CLOSE, &req, sizeof(req));
    }
    case CFG_WR_OPEN: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.mode = FX_FILE_WRITE_TRUNCATE;
        z502_cfg_name(&req, plugin.cfg);
        return cfg_call(api, FX_FILE_OPEN, &req, sizeof(req));
    }
    case CFG_WRITE: {
        Z502CfgWrite w;
        z502_cfg_zero(&w, sizeof(w));
        w.req.handle = state.cfg_file;
        w.req.bytes = Z502_CFG_BYTES;
        z502_cfg_encode(w.record, plugin.cfg, state.want, 0u, 0u);
        return cfg_call(api, FX_FILE_WRITE, &w, sizeof(w));
    }
    case CFG_WR_CLOSE: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = state.cfg_file;
        return cfg_call(api, FX_FILE_CLOSE, &req, sizeof(req));
    }
    }
    return FX_STATE;
}

static void rollback(void) {
    const int off = state.phase == APPLY && !state.want;
    state.want = 0;
    state.failed = 1;
    state.phase = state.service ? CLOSE : UPDATE;
    /* An explicit Off is what the user chose, and closing the binding makes the
     * Port restore the stock state: save it even if the service refused the call. */
    if (off) return;
    /* A refused selection is not a saved choice. Keep the last confirmed
     * record so a transient failure does not erase it. */
    state.cfg_dirty = 0u;
    state.cfg_tries = 0u;
}

/* Boot restore finished (or was skipped): apply a saved selection or settle on Off. */
static void restore_done(void) {
    if (state.want) state.phase = OPEN;
#ifdef Z502_LIST_MENU
    else state.phase = UPDATE;
#else
    else state.phase = POLL;
#endif
}

static int consume(const FxServiceReply *reply, uint64_t now) {
    if (reply->result == FX_BUSY && state.retries++ < 3u) return 1;
    state.retries = 0;
    if (state.phase == UNLOAD_SELF) {
        state.phase = POLL;
        return 1;
    }
    if (state.phase == POLL && reply->result == FX_EMPTY) {
        if (state.cfg_dirty && state.cfg && state.cfg_tries < 3u) {
            state.cfg_failed = 0u;
            state.phase = CFG_WR_OPEN;
            return 1;
        }
        if (state.self_unload && !state.want && !state.service) {
            state.self_unload = 0u;
            state.phase = UNLOAD_SELF;
            return 1;
        }
        if (state.service && plugin.refresh_ms && now - state.sampled >= plugin.refresh_ms)
            state.phase = APPLY;
        return 1;
    }
    if (state.phase == CFG_BIND) {
        if (reply->result == FX_OK && reply->value[0]) {
            state.cfg = reply->value[0];
            state.phase = CFG_RD_OPEN;
        } else {
            state.cfg = 0u;
            state.want = 0u;
            restore_done();
        }
        return 1;
    }
    if (state.phase == CFG_RD_OPEN) {
        if (reply->result == FX_OK && reply->value[0]) {
            state.cfg_tries = 0u;
            state.cfg_file = reply->value[0];
            state.phase = CFG_RD_READ;
        } else if (reply->result != FX_EMPTY && state.cfg_tries < 4u) {
            ++state.cfg_tries;
        } else {
            state.cfg_tries = 0u;
            state.want = 0u;
            restore_done(); /* absent or unreadable: keep the default */
        }
        return 1;
    }
    if (state.phase == CFG_RD_READ) {
        uint32_t v[3] = {0u, 0u, 0u};
        if (reply->result == FX_OK && reply->bytes <= FX_SERVICE_BYTES &&
            z502_cfg_decode(reply->data, reply->bytes, plugin.cfg, v) && v[0] < STATE_LIMIT)
            state.want = v[0];
        state.phase = CFG_RD_CLOSE;
        return 1;
    }
    if (state.phase == CFG_RD_CLOSE) {
        /* The value was already copied or rejected. A failed read-only close
         * must not keep the plugin from offering its menu. */
        state.cfg_file = 0u;
        restore_done();
        return 1;
    }
    if (state.phase == CFG_WR_OPEN) {
        if (reply->result == FX_OK && reply->value[0]) {
            state.cfg_file = reply->value[0];
            state.phase = CFG_WRITE;
        } else {
            if (++state.cfg_tries >= 3u) { state.cfg_dirty = 0u; state.cfg_tries = 0u; }
            state.phase = POLL;
        }
        return 1;
    }
    if (state.phase == CFG_WRITE) {
        /* card.files reports the byte count in value[0]. A short write is a
         * failed save even when the native call itself returned FX_OK. */
        state.cfg_failed = (reply->result != FX_OK || reply->value[0] != Z502_CFG_BYTES) ? 1u : 0u;
        state.phase = CFG_WR_CLOSE;
        return 1;
    }
    if (state.phase == CFG_WR_CLOSE) {
        state.cfg_file = 0u;
        if (state.cfg_failed || reply->result != FX_OK) {
            state.cfg_failed = 0u;
            if (++state.cfg_tries >= 3u) { state.cfg_dirty = 0u; state.cfg_tries = 0u; }
        } else {
            state.cfg_dirty = 0u;
            state.cfg_tries = 0u;
        }
        state.phase = POLL;
        return 1;
    }
    if (reply->result != FX_OK) {
        if (state.phase != OPEN && state.phase != APPLY) return 0;
        /* The master switch ended the service, so it is Off already. */
        const int ended = state.phase == APPLY && !state.want &&
                          (reply->result == FX_STALE || reply->result == FX_INTERRUPTED);
        rollback();
        if (ended) state.failed = 0u;
        return 1;
    }
    switch (state.phase) {
    case MENU:
        if (!reply->value[0]) return 0;
        state.menu = reply->value[0];
        state.phase = REGISTER;
        break;
    case REGISTER:
        if (!reply->value[0] || reply->value[0] > UINT32_MAX) return 0;
        state.row = (uint32_t)reply->value[0];
        state.phase = CFG_BIND;
        break;
    case POLL: {
        FxZ63Menu2Event event;
        if (reply->bytes != sizeof(event)) return 0;
        copy_bytes(&event, reply->data, sizeof(event));
#ifdef Z502_LIST_MENU
        const uint32_t limit = choice_count;
#else
        const uint32_t limit = 2u;
#endif
        if (event.handle != state.row || event.reserved || event.value >= limit || event.event != 1u)
            return 0;
        state.cfg_dirty = state.cfg ? 1u : 0u;
        state.cfg_tries = 0u;
        state.self_unload = event.value ? 0u : 1u;
#ifdef Z502_LIST_MENU
        if (event.value && state.service && event.value != state.want) {
            state.want = event.value;
            state.phase = APPLY;
            break;
        }
#endif
        state.want = event.value;
        state.failed = 0;
        if (state.want) state.phase = state.service ? UPDATE : OPEN;
        else if (!state.service) state.phase = UPDATE;
        else state.phase = plugin.refresh_ms ? CLOSE : APPLY;
        break;
    }
    case OPEN:
        if (!reply->value[0]) return 0;
        state.service = reply->value[0];
        state.phase = APPLY;
        break;
    case APPLY: {
        Label next = {0};
        if (!decode(reply, state.want, next)) {
            rollback();
            break;
        }
        state.sampled = now;
        if (!state.want) {
            state.phase = CLOSE;
            break;
        }
        state.phase = POLL;
        for (size_t i = 0; i < FX_Z63_MENU2_OPTION_UTF16; ++i) {
            if (next[i] != state.label[i]) state.phase = UPDATE;
        }
        copy_bytes(state.label, next, sizeof(next));
        break;
    }
    case CLOSE:
        state.service = 0;
        text(state.label, "");
        state.phase = UPDATE;
        break;
    case UPDATE:
        state.phase = POLL;
        break;
    default:
        break;
    }
    return 1;
}

/* STOP may clear the last reply before entry. Do not wait for it or replay
 * an outstanding mutation. Close known bindings, then drain the priority
 * queue. The Port owns final detach/panic even if the grace window expires. */
static FxResult stop(const FxServiceModule *api) {
    state.stopping = 1;
    state.client.pending = 0;
    uint64_t handle = 0;
    if (state.service) {
        handle = state.service;
        state.service = 0;
    } else if (state.cfg) {
        handle = state.cfg;
        state.cfg = 0;
        state.cfg_file = 0;
    } else if (state.menu) {
        handle = state.menu;
        state.menu = 0;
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
        if (rc != FX_OK || !consume(&reply, api->time_ms)) return 5;
    }
    return submit(api) == FX_OK ? 0 : 6;
}
