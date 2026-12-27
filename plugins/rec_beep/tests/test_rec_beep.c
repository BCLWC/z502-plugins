/* Self-contained host test for plugins/rec_beep/module.c using FxServiceExchange. */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "fenestra_sdk.h"
#include "port_menu.h"
#include "port_rec_beep.h"

#include "../module.c"

enum { MENU_TOK = 100u, SRV_TOK = 200u, ROW_ID = 42u };
#define MENU_OP(op) ((FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_##op)

static FxServiceExchange ex;
static FxServiceModule api;
static uint32_t srv_open_calls, srv_close_calls, cfg_calls, preview_calls, clear_calls, list_updates;
static uint32_t last_mode, last_tone, last_vol, last_preview_kind, last_list_sel;
static FxResult inject_cfg_rc = FX_OK;
static uint32_t inject_ready = 1u;
static int queued_event_valid;
static uint32_t queued_event_val;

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
            ++srv_open_calls;
            rep.value[0] = SRV_TOK;
        } else {
            assert(0);
        }
        ex.reply = rep;
        return;
    }
    if (kind == FX_BIND_CLOSE) {
        if (req->arg[1] == SRV_TOK) ++srv_close_calls;
        ex.reply = rep;
        return;
    }
    assert(kind == FX_BIND_CALL);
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
                .ready = inject_ready, .mode = cfg.mode, .tone = cfg.tone, .volume = cfg.volume
            };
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
    step(10u);
}

int main(void) {
    api = (FxServiceModule){
        .base = {.abi = FX_ABI, .bytes = sizeof(api)},
        .service_abi = FX_SERVICE_ABI,
        .owner = 9u,
        .generation = 1u,
        .exchange = &ex,
    };

    /* Boot: open menu -> register -> initial list update (OFF) -> poll. */
    step(6u);
    assert(list_updates == 1u && last_list_sel == FX_Z502_REC_BEEP_OFF && srv_open_calls == 0u);

    /* Clicking Tone while OFF temporarily opens service, previews start chime, and closes! */
    click(RB_ITEM_TONE);
    assert(srv_open_calls == 1u && srv_close_calls == 1u);
    assert(cfg_calls == 1u && last_mode == FX_Z502_REC_BEEP_OFF && last_tone == FX_Z502_REC_BEEP_TONE_DOUBLE);
    assert(preview_calls == 1u && last_preview_kind == FX_Z502_REC_BEEP_PREVIEW_START);

    /* Clicking Preview while OFF previews Start then Stop cleanly. */
    click(RB_ITEM_PREVIEW);
    assert(preview_calls == 2u && last_preview_kind == FX_Z502_REC_BEEP_PREVIEW_START && srv_close_calls == 2u);
    click(RB_ITEM_PREVIEW);
    assert(preview_calls == 3u && last_preview_kind == FX_Z502_REC_BEEP_PREVIEW_STOP && srv_close_calls == 3u);

    /* Enable BOTH: stays open, applies mode=1, tone=DOUBLE, vol=2, plays Start preview. */
    click(RB_ITEM_BOTH);
    assert(st.service == SRV_TOK && last_mode == FX_Z502_REC_BEEP_BOTH && last_list_sel == FX_Z502_REC_BEEP_BOTH);
    assert(preview_calls == 4u && last_preview_kind == FX_Z502_REC_BEEP_PREVIEW_START);

    /* Cycle volume while ON (2 -> 3): keeps binding open and plays preview. */
    click(RB_ITEM_VOLUME);
    assert(st.service == SRV_TOK && last_vol == 3u && preview_calls == 5u);

    /* Switch to STOP_ONLY: plays Stop preview. */
    click(RB_ITEM_STOP_ONLY);
    assert(last_mode == FX_Z502_REC_BEEP_STOP_ONLY && last_preview_kind == FX_Z502_REC_BEEP_PREVIEW_STOP);

    /* Turn OFF: clears and closes service binding. */
    click(RB_ITEM_OFF);
    assert(clear_calls == 1u && st.service == 0u && last_list_sel == FX_Z502_REC_BEEP_OFF);

    /* Failure on CONFIG_SET rolls back cleanly to OFF and closes service. */
    inject_cfg_rc = FX_STATE;
    click(RB_ITEM_START_ONLY);
    assert(st.service == 0u && st.mode == FX_Z502_REC_BEEP_OFF && st.failed == 1u);
    inject_cfg_rc = FX_OK;

    /* Unready status rolls back cleanly to OFF. */
    inject_ready = 0u;
    click(RB_ITEM_BOTH);
    assert(st.service == 0u && st.mode == FX_Z502_REC_BEEP_OFF && st.failed == 1u);
    inject_ready = 1u;

    /* Re-enable and test FX_EVENT_STOP closes both service and menu cleanly. */
    click(RB_ITEM_BOTH);
    assert(st.service == SRV_TOK && st.menu == MENU_TOK);
    api.event = FX_EVENT_STOP;
    step(3u);
    assert(st.service == 0u && st.menu == 0u);
    return 0;
}
