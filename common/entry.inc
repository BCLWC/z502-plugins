/* One independent state machine per WLM. Never keep pointers into a reply. */
#include "plugin.h"

enum Phase { MENU, REGISTER, POLL, OPEN, APPLY, CLOSE, UPDATE };
static struct {
    FxSdkClient client;
    enum Phase phase;
    uint64_t menu, service, sampled;
    uint32_t owner, generation, row, want, retries, stopping, failed;
    Label label;
} state;

static FxResult menu_call(const FxServiceModule *api, uint32_t command,
                          const void *data, uint32_t bytes) {
    return fx_sdk_platform(&state.client, api, FX_BIND_CALL, state.menu,
                           (FX_Z63_MENU2_VERSION << 8) | command, 0u, data, bytes);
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
        copy_bytes(row.title_zh, plugin.title, sizeof(row.title_zh));
        copy_bytes(row.title_en, plugin.title, sizeof(row.title_en));
        copy_bytes(row.help_zh, plugin.help, sizeof(row.help_zh));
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
    }
    return FX_STATE;
}

static void rollback(void) {
    state.want = 0;
    state.failed = 1;
    state.phase = state.service ? CLOSE : UPDATE;
}

static int consume(const FxServiceReply *reply, uint64_t now) {
    if (reply->result == FX_BUSY && state.retries++ < 3u) return 1;
    state.retries = 0;
    if (state.phase == POLL && reply->result == FX_EMPTY) {
        if (state.service && plugin.refresh_ms && now - state.sampled >= plugin.refresh_ms)
            state.phase = APPLY;
        return 1;
    }
    if (reply->result != FX_OK) {
        if (state.phase != OPEN && state.phase != APPLY) return 0;
        rollback();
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
#ifdef Z502_LIST_MENU
        state.phase = UPDATE;
#else
        state.phase = POLL;
#endif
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
    }
    return 1;
}

/* STOP may clear the last reply before entry. Do not wait for it or replay
 * an outstanding mutation. Close known bindings, then drain the priority
 * queue. The Port owns final detach/panic even if the grace window expires. */
static FxResult stop(const FxServiceModule *api) {
    state.stopping = 1;
    state.client.pending = 0;
    uint64_t handle = state.service ? state.service : state.menu;
    if (!handle) return fx_sdk_submit(&state.client, api, FX_S_EVENT, 0, 0, 0);
    if (state.service) state.service = 0;
    else state.menu = 0;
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
