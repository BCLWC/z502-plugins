/* Host unit tests for plugins/h265_rate (bidirectional 50%..200% + H265RATE.CFG persistence). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../module.c"

static FxServiceExchange g_ex;
static uint32_t g_rev = 1u;
static uint32_t g_pct = 100u;
static uint32_t g_fmt = 0u;
static uint32_t g_busy = 0u;
static uint32_t g_cfg_present = 0u;
static uint8_t g_cfg_disk[Z502_CFG_BYTES];
static uint32_t g_cfg_writes = 0u;
static uint32_t g_last_selected_label = 99u;
static uint32_t g_ev_pending = 0u;
static uint32_t g_ev_val = 0u;

static void dispatch_exchange(void) {
    FxServiceRequest *req = &g_ex.request;
    FxServiceReply *rep = &g_ex.reply;
    if (req->sequence == rep->sequence) return;
    memset(rep, 0, sizeof(*rep));
    rep->sequence = req->sequence;
    rep->result = FX_OK;

    if (req->operation == FX_S_PLATFORM) {
        uint64_t bop = req->arg[0], h = req->arg[1], cmd = req->arg[2];
        if (bop == FX_BIND_OPEN) {
            if (strcmp((const char *)req->data, FX_Z63_MENU_BINDING) == 0) rep->value[0] = 0x1001ull;
            else if (strcmp((const char *)req->data, Z502_CFG_BINDING) == 0) rep->value[0] = 0x2002ull;
            else if (strcmp((const char *)req->data, H265_RATE_NAME) == 0) rep->value[0] = 0x3003ull;
            else rep->result = FX_CAPABILITY;
        } else if (bop == FX_BIND_CLOSE) {
            rep->result = FX_OK;
        } else if (bop == FX_BIND_CALL && h == 0x1001ull) {
            uint32_t mop = (uint32_t)(cmd & 0xFFu);
            if (mop == FX_Z63_MENU2_REGISTER) rep->value[0] = 42u;
            else if (mop == FX_Z63_MENU2_LIST_SET) {
                FxZ63Menu2ListChunk ch;
                memcpy(&ch, req->data, sizeof(ch));
                g_last_selected_label = ch.selected;
            } else if (mop == FX_Z63_MENU2_EVENT) {
                if (g_ev_pending) {
                    FxZ63Menu2Event ev = {.handle = 42u, .event = 1u, .value = g_ev_val};
                    memcpy(rep->data, &ev, sizeof(ev));
                    rep->bytes = sizeof(ev);
                    g_ev_pending = 0u;
                } else {
                    rep->result = FX_EMPTY;
                }
            }
        } else if (bop == FX_BIND_CALL && h == 0x2002ull) {
            if (cmd == FX_FILE_OPEN) {
                FxFileRequest fr;
                memcpy(&fr, req->data, sizeof(fr));
                if (fr.mode == FX_FILE_READ_ONLY && !g_cfg_present) rep->result = FX_EMPTY;
                else rep->value[0] = 0x0005000000000009ull; /* full 64-bit handle */
            } else if (cmd == FX_FILE_READ) {
                FxFileRequest fr;
                memcpy(&fr, req->data, sizeof(fr));
                assert(fr.handle == 0x0005000000000009ull);
                memcpy(rep->data, g_cfg_disk, Z502_CFG_BYTES);
                rep->bytes = Z502_CFG_BYTES;
            } else if (cmd == FX_FILE_WRITE) {
                Z502CfgWrite w;
                memcpy(&w, req->data, sizeof(w));
                assert(w.req.handle == 0x0005000000000009ull);
                memcpy(g_cfg_disk, w.record, Z502_CFG_BYTES);
                g_cfg_present = 1u;
                g_cfg_writes++;
                rep->value[0] = Z502_CFG_BYTES;
            } else if (cmd == FX_FILE_CLOSE) {
                FxFileRequest fr;
                memcpy(&fr, req->data, sizeof(fr));
                assert(fr.handle == 0x0005000000000009ull);
            }
        } else if (bop == FX_BIND_CALL && h == 0x3003ull) {
            if (cmd == RWHQ_OP_SET) {
                RwhqRequest rq;
                memcpy(&rq, req->data, sizeof(rq));
                if (g_busy) rep->result = FX_BUSY;
                else { g_pct = rq.percent; g_fmt = rq.formats; g_rev++; }
            } else if (cmd == RWHQ_OP_CLEAR) {
                if (g_busy) rep->result = FX_BUSY;
                else { g_pct = 100u; g_fmt = 0u; g_rev++; }
            }
            RwhqStatus st = {
                .size = sizeof(st), .version = RWHQ_VERSION, .revision = g_rev,
                .available = 1u, .writable = !g_busy, .percent = g_pct, .formats = g_fmt,
                .blocked_by = g_busy ? RWHQ_REASON_RECORDING : RWHQ_REASON_NONE
            };
            memcpy(rep->data, &st, sizeof(st));
            rep->bytes = sizeof(st);
        }
    }
}

static void step(uint32_t event) {
    FxServiceModule api = {
        .base = {.abi = FX_ABI, .bytes = sizeof(FxServiceModule)},
        .service_abi = FX_SERVICE_ABI, .owner = 7u, .generation = 1u,
        .event = event, .exchange = &g_ex
    };
    assert(fenestra_module_entry(&api.base) == 0);
    dispatch_exchange();
}

int main(void) {
    /* 1. Cold boot with no CFG -> defaults to Off (0) */
    for (int i = 0; i < 10; ++i) step(FX_EVENT_TICK);
    assert(state.selected == 0u && state.phase == POLL && g_last_selected_label == 0u);

    /* 2. Select 150% (index 5) -> SET 150% -> persists H265RATE.CFG */
    g_ev_pending = 1u; g_ev_val = 5u;
    for (int i = 0; i < 12; ++i) step(FX_EVENT_TICK);
    assert(state.selected == 5u && g_pct == 150u && g_cfg_writes == 1u && g_last_selected_label == 5u);

    /* 3. Busy during recording rejects change to 50% (index 1), keeps 150% */
    g_busy = 1u;
    g_ev_pending = 1u; g_ev_val = 1u;
    for (int i = 0; i < 8; ++i) step(FX_EVENT_TICK);
    assert(state.selected == 5u && g_pct == 150u && g_cfg_writes == 1u);
    g_busy = 0u;

    /* 4. Simulate cold reboot -> restores 150% from H265RATE.CFG without extra write */
    memset(&state, 0, sizeof(state));
    memset(&g_ex, 0, sizeof(g_ex));
    g_pct = 100u; g_fmt = 0u; g_rev = 1u;
    for (int i = 0; i < 14; ++i) step(FX_EVENT_TICK);
    assert(state.selected == 5u && g_pct == 150u && g_cfg_writes == 1u && g_last_selected_label == 5u);

    /* 5. Select Off (0) -> CLEAR + CLOSE_RATE + saves Off to CFG */
    g_ev_pending = 1u; g_ev_val = 0u;
    for (int i = 0; i < 12; ++i) step(FX_EVENT_TICK);
    assert(state.selected == 0u && g_pct == 100u && state.rate == 0u && g_cfg_writes == 2u);

    /* 6. Clean stop */
    for (int i = 0; i < 4; ++i) step(FX_EVENT_STOP);
    assert(state.menu == 0u && state.cfg == 0u && state.rate == 0u);

    printf("test_h265_rate PASS\n");
    return 0;
}
