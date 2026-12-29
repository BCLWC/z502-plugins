/* Self-contained host unit test for plugins/gyro/module.c (GYRO.WLM). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "fenestra_sdk.h"
#include "port_menu.h"
#include "port_gyro.h"
#include "../module.c"

enum { MENU_TOK = 100u, SRV_TOK = 200u, CFG_TOK = 300u, ROW_ID = 42u };
#define MENU_OP(op) ((FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_##op)

static FxServiceExchange ex;
static FxServiceModule api;
static uint32_t srv_opens, srv_closes, srv_configs, srv_queries, srv_clears, list_updates;
static uint32_t last_mode, last_orient, cfg_writes;
static int have_cfg, srv_fail_next, has_ev;
static uint32_t ev_val;
static uint8_t cfg_data[Z502_CFG_BYTES];

static void answer_request(void) {
    const FxServiceRequest *req = &ex.request;
    FxServiceReply rep = {.sequence = req->sequence, .result = FX_OK};
    if (req->operation != FX_S_PLATFORM) { ex.reply = rep; return; }
    uint32_t kind = (uint32_t)req->arg[0];
    if (kind == FX_BIND_OPEN) {
        const char *name = (const char *)req->data;
        if (strcmp(name, FX_Z63_MENU_BINDING) == 0) rep.value[0] = MENU_TOK;
        else if (strcmp(name, Z502_CFG_BINDING) == 0) rep.value[0] = CFG_TOK;
        else if (strcmp(name, FX_Z502_GYRO_BINDING) == 0) {
            if (srv_fail_next) { srv_fail_next = 0; rep.result = FX_BUDGET; }
            else { srv_opens++; rep.value[0] = SRV_TOK; }
        } else assert(0);
    } else if (kind == FX_BIND_CLOSE) {
        if (req->arg[1] == SRV_TOK) srv_closes++;
    } else if (kind == FX_BIND_CALL && req->arg[1] == MENU_TOK) {
        uint32_t cmd = (uint32_t)req->arg[2];
        if (cmd == MENU_OP(REGISTER)) rep.value[0] = ROW_ID;
        else if (cmd == MENU_OP(LIST_SET)) list_updates++;
        else if (cmd == MENU_OP(EVENT)) {
            if (!has_ev) rep.result = FX_EMPTY;
            else {
                FxZ63Menu2Event ev = {ROW_ID, 1u, ev_val, 0u};
                has_ev = 0;
                memcpy(rep.data, &ev, sizeof(ev));
                rep.bytes = sizeof(ev);
            }
        }
    } else if (kind == FX_BIND_CALL && req->arg[1] == CFG_TOK) {
        uint32_t cmd = (uint32_t)req->arg[2];
        if (cmd == FX_FILE_OPEN) {
            FxFileRequest f; memcpy(&f, req->data, sizeof(f));
            if (f.mode == FX_FILE_READ_ONLY) {
                if (have_cfg) rep.value[0] = UINT64_C(0x200000005);
                else rep.result = FX_EMPTY;
            } else {
                rep.value[0] = UINT64_C(0x200000005);
            }
        } else if (cmd == FX_FILE_READ) {
            memcpy(rep.data, cfg_data, Z502_CFG_BYTES);
            rep.bytes = Z502_CFG_BYTES;
        } else if (cmd == FX_FILE_WRITE) {
            Z502CfgWrite w; memcpy(&w, req->data, sizeof(w));
            memcpy(cfg_data, w.record, Z502_CFG_BYTES);
            have_cfg = 1; cfg_writes++;
            rep.value[0] = Z502_CFG_BYTES;
        }
    } else if (kind == FX_BIND_CALL && req->arg[1] == SRV_TOK) {
        uint32_t sub = (uint32_t)req->arg[2];
        if (sub == FX_Z502_GYRO_OP_CONFIG_SET) {
            FxZ502GyroConfig cfg; memcpy(&cfg, req->data, sizeof(cfg));
            srv_configs++; last_mode = cfg.mode; last_orient = cfg.orientation;
            FxZ502GyroStatus gs = {1u, 1u, cfg.mode, cfg.orientation, 0u, 2u, 1u, 500u, 0u, 0u, {0,0,0}, 0x22u};
            memcpy(rep.data, &gs, sizeof(gs)); rep.bytes = sizeof(gs);
        } else if (sub == FX_Z502_GYRO_OP_QUERY) {
            srv_queries++;
            FxZ502GyroStatus gs = {1u, 1u, last_mode, last_orient, 0u, 3u, 1u, 600u, 1u, 0u, {0,0,0}, 0x22u};
            memcpy(rep.data, &gs, sizeof(gs)); rep.bytes = sizeof(gs);
        } else if (sub == FX_Z502_GYRO_OP_CLEAR) {
            srv_clears++;
        }
    }
    ex.reply = rep;
}

static void step(uint32_t n) {
    while (n--) {
        uint32_t prev = ex.request.sequence;
        assert(fenestra_module_entry(&api.base) == 0);
        if (ex.request.sequence != prev) answer_request();
    }
}

static void click(uint32_t item) {
    has_ev = 1; ev_val = item;
    step(25u);
}

int main(void) {
    api = (FxServiceModule){
        .base = {.abi = FX_ABI, .bytes = sizeof(api)},
        .service_abi = FX_SERVICE_ABI,
        .owner = 9u,
        .generation = 1u,
        .exchange = &ex,
    };
    /* 1. Boot with no CFG -> defaults OFF, 0 service opens */
    step(25u);
    assert(st.mode == FX_Z502_GYRO_OFF && srv_opens == 0u && list_updates == 1u);

    /* 2. Select EMBED -> opens service, configures, persists GYRO.CFG */
    click(GY_ITEM_EMBED);
    assert(st.mode == FX_Z502_GYRO_EMBED && srv_configs == 1u && cfg_writes == 1u);

    /* 3. Cycle orientation -> XYZ (0) -> xYZ (1) */
    click(GY_ITEM_ORIENT);
    assert(st.orient == FX_Z502_GYRO_ORIENT_xYZ && last_orient == 1u && cfg_writes == 2u);

    /* 4. Query status row */
    click(GY_ITEM_STATUS);
    assert(srv_queries == 1u && st.status.clips_embedded == 3u && st.status.dropped == 1u);

    /* 5. Select OFF -> clears, closes service, persists OFF */
    click(GY_ITEM_OFF);
    assert(st.mode == FX_Z502_GYRO_OFF && srv_clears == 1u && srv_closes == 1u);

    /* 6. Rollback on service open failure */
    srv_fail_next = 1;
    click(GY_ITEM_BOTH);
    assert(st.mode == FX_Z502_GYRO_OFF && st.failed == 1u);

    /* 7. Stop releases bindings cleanly */
    api.event = FX_EVENT_STOP;
    step(1u);
    puts("GYRO PLUGIN HOST TEST PASSED");
    return 0;
}
