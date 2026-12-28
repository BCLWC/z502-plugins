/* Self-contained host exchange test for AFMODEL.WLM (dynamic scan, hot-swap, refresh, AFMODEL.CFG). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "fenestra_sdk.h"
#include "port_menu.h"
#include "port_af_models.h"
#include "../afm_cfg.h"
#include "../module.c"

static FxServiceExchange g_ex;
static int g_pending = 0;
static uint32_t g_next_row = 10u;
static uint64_t g_menu_h = 0x101u, g_cfg_h = 0x202u, g_svc_h = 0x303u, g_file_h = 0x404u;
static uint8_t g_cfg_disk[sizeof(AfmCfgRecord)];
static uint32_t g_cfg_disk_len = 0u;
static uint32_t g_scan_calls = 0u, g_apply_calls = 0u, g_cfg_writes = 0u, g_list_updates = 0u;
static AfModelsStatus g_svc_status;
static uint32_t g_extra_bird_added = 0u;
static uint32_t g_apply_ticks_left = 0u;
static uint32_t g_apply_slot = 0u;
static char g_apply_target[AF_MODELS_NAME_BYTES];

typedef struct { uint32_t handle, value; } MockEv;
static MockEv g_ev_queue[8];
static uint32_t g_ev_head = 0u, g_ev_tail = 0u;

static void push_ev(uint32_t handle, uint32_t value) {
    g_ev_queue[g_ev_tail++ & 7u] = (MockEv){ .handle = handle, .value = value };
}

static void handle_request(void) {
    const FxServiceRequest *q = &g_ex.request;
    FxServiceReply *a = &g_ex.reply;
    memset(a, 0, sizeof(*a));
    a->sequence = q->sequence;
    if (q->operation == FX_S_PLATFORM && q->arg[0] == FX_BIND_OPEN) {
        const char *name = (const char *)q->data;
        if (strcmp(name, FX_Z63_MENU_BINDING) == 0) { a->result = FX_OK; a->value[0] = g_menu_h; }
        else if (strcmp(name, Z502_CFG_BINDING) == 0) { a->result = FX_OK; a->value[0] = g_cfg_h; }
        else if (strcmp(name, AF_MODELS_NAME) == 0) { a->result = FX_OK; a->value[0] = g_svc_h; }
        else a->result = FX_CAPABILITY;
        return;
    }
    if (q->operation == FX_S_PLATFORM && q->arg[0] == FX_BIND_CLOSE) { a->result = FX_OK; return; }
    if (q->operation == FX_S_EVENT) { a->result = FX_OK; return; }
    if (q->operation == FX_S_PLATFORM && q->arg[0] == FX_BIND_CALL) {
        const uint64_t h = q->arg[1];
        const uint32_t op = (uint32_t)q->arg[2];
        if (h == g_menu_h) {
            const uint32_t cmd = op & 0xffu;
            if (cmd == FX_Z63_MENU2_REGISTER) { a->result = FX_OK; a->value[0] = g_next_row++; return; }
            if (cmd == FX_Z63_MENU2_LIST_SET) { g_list_updates++; a->result = FX_OK; return; }
            if (cmd == FX_Z63_MENU2_EVENT) {
                FxZ63MenuHandle mh;
                assert(q->bytes == sizeof(mh));
                memcpy(&mh, q->data, sizeof(mh));
                assert(mh.reserved == 0u);
                const uint32_t rh = mh.handle;
                if (g_ev_head != g_ev_tail && g_ev_queue[g_ev_head & 7u].handle == rh) {
                    MockEv e = g_ev_queue[g_ev_head++ & 7u];
                    FxZ63Menu2Event ev = { .handle = e.handle, .event = 1u, .value = e.value };
                    memcpy(a->data, &ev, sizeof(ev));
                    a->bytes = sizeof(ev);
                    a->result = FX_OK;
                } else {
                    a->result = FX_EMPTY;
                }
                return;
            }
        }
        if (h == g_cfg_h) {
            if (op == FX_FILE_OPEN) {
                FxFileRequest req;
                memcpy(&req, q->data, sizeof(req));
                if (req.mode == FX_FILE_READ_ONLY && g_cfg_disk_len == 0u) { a->result = FX_EMPTY; return; }
                a->result = FX_OK; a->value[0] = g_file_h; return;
            }
            if (op == FX_FILE_READ) {
                memcpy(a->data, g_cfg_disk, g_cfg_disk_len);
                a->bytes = g_cfg_disk_len; a->result = FX_OK; return;
            }
            if (op == FX_FILE_WRITE) {
                AfmCfgWrite w;
                memcpy(&w, q->data, sizeof(w));
                memcpy(g_cfg_disk, &w.rec, sizeof(w.rec));
                g_cfg_disk_len = sizeof(w.rec);
                g_cfg_writes++;
                a->value[0] = sizeof(w.rec); a->result = FX_OK; return;
            }
            if (op == FX_FILE_CLOSE) { a->result = FX_OK; return; }
        }
        if (h == g_svc_h) {
            if (op == AF_MODELS_SCAN) {
                g_scan_calls++;
                AfModelsScanSummary sum;
                memset(&sum, 0, sizeof(sum));
                sum.scan_seq = g_scan_calls;
                sum.slot_count[0] = g_extra_bird_added ? 2u : 1u;
                sum.slot_count[1] = 1u;
                sum.total = sum.slot_count[0] + sum.slot_count[1];
                memcpy(a->data, &sum, sizeof(sum)); a->bytes = sizeof(sum); a->result = FX_OK; return;
            }
            if (op == AF_MODELS_LIST) {
                AfModelsListQuery lq;
                memcpy(&lq, q->data, sizeof(lq));
                AfModelsListPage p;
                memset(&p, 0, sizeof(p));
                p.offset = lq.offset; p.scan_seq = g_scan_calls;
                if (lq.slot_filter == 0u) {
                    p.total = g_extra_bird_added ? 2u : 1u;
                    if (lq.offset == 0u) {
                        p.count = p.total;
                        p.items[0].slot = 0u; strcpy(p.items[0].filename, "BIRD_V4.BIN");
                        if (g_extra_bird_added) { p.items[1].slot = 0u; strcpy(p.items[1].filename, "BIRD_V5.BIN"); }
                    }
                } else if (lq.slot_filter == 1u) {
                    p.total = 1u;
                    if (lq.offset == 0u) { p.count = 1u; p.items[0].slot = 1u; strcpy(p.items[0].filename, "ANIMAL_OPT.BIN"); }
                }
                memcpy(a->data, &p, sizeof(p)); a->bytes = sizeof(p); a->result = FX_OK; return;
            }
            if (op == AF_MODELS_APPLY) {
                AfModelsApplyRequest req;
                memcpy(&req, q->data, sizeof(req));
                g_apply_calls++;
                g_apply_slot = req.slot;
                strcpy(g_apply_target, req.filename);
                g_apply_ticks_left = 1u;
                g_svc_status.state[req.slot] = req.filename[0] ? AF_MODELS_REQUESTED : AF_MODELS_RESTORE_PENDING;
                memcpy(a->data, &g_svc_status, sizeof(g_svc_status));
                a->bytes = sizeof(g_svc_status); a->result = FX_OK; return;
            }
            if (op == AF_MODELS_STATUS) {
                if (g_apply_ticks_left > 0u) {
                    g_apply_ticks_left--;
                    if (g_apply_ticks_left == 0u) {
                        if (g_apply_target[0]) {
                            g_svc_status.state[g_apply_slot] = AF_MODELS_APPLIED;
                            strcpy(g_svc_status.effective_name[g_apply_slot], g_apply_target);
                        } else {
                            g_svc_status.state[g_apply_slot] = AF_MODELS_RESTORED;
                            g_svc_status.effective_name[g_apply_slot][0] = '\0';
                        }
                    }
                }
                memcpy(a->data, &g_svc_status, sizeof(g_svc_status));
                a->bytes = sizeof(g_svc_status); a->result = FX_OK; return;
            }
        }
    }
    a->result = FX_ARGUMENT;
}

static void pump(uint32_t steps, uint32_t event) {
    FxServiceModule api;
    memset(&api, 0, sizeof(api));
    api.base.abi = FX_ABI;
    api.base.bytes = sizeof(api);
    api.service_abi = FX_SERVICE_ABI;
    api.owner = 1u;
    api.generation = 1u;
    api.event = event;
    api.exchange = &g_ex;
    for (uint32_t i = 0u; i < steps; ++i) {
        assert(fenestra_module_entry(&api.base) == 0);
        if (g_ex.request.sequence != g_ex.reply.sequence) {
            g_pending = 1;
            handle_request();
        }
    }
}

int main(void) {
    /* Seed AFMODEL.CFG with saved Bird model to verify cold-boot restore */
    char init_names[AF_MODELS_SLOTS][AF_MODELS_NAME_BYTES];
    memset(init_names, 0, sizeof(init_names));
    strcpy(init_names[0], "BIRD_V4.BIN");
    AfmCfgRecord rec;
    afm_cfg_encode(&rec, init_names);
    memcpy(g_cfg_disk, &rec, sizeof(rec));
    g_cfg_disk_len = sizeof(rec);
    /* Verify corruption rejection */
    uint8_t bad[sizeof(AfmCfgRecord)];
    memcpy(bad, &rec, sizeof(rec));
    bad[20] ^= 0x40u;
    char tmp[AF_MODELS_SLOTS][AF_MODELS_NAME_BYTES];
    assert(!afm_cfg_decode(bad, sizeof(bad), tmp));
    assert(afm_cfg_decode(&rec, sizeof(rec), tmp) && strcmp(tmp[0], "BIRD_V4.BIN") == 0);

    for (uint32_t s = 0u; s < AF_MODELS_SLOTS; ++s) g_svc_status.state[s] = AF_MODELS_STOCK;

    /* 1. Boot -> scan -> list -> boot-restore BIRD_V4.BIN */
    pump(40u, FX_EVENT_INIT);
    assert(g_scan_calls == 1u && g_apply_calls == 1u);
    assert(strcmp(g_svc_status.effective_name[0], "BIRD_V4.BIN") == 0);
    assert(g_cfg_writes == 0u); /* boot restore does not rewrite unchanged cfg */

    /* 2. User selects Animal model (index 1 on handle[1]=11) -> applied + saved to AFMODEL.CFG */
    push_ev(st.handles[1], 1u);
    pump(30u, FX_EVENT_TICK);
    assert(strcmp(g_svc_status.effective_name[1], "ANIMAL_OPT.BIN") == 0);
    assert(g_cfg_writes == 1u);
    assert(afm_cfg_decode(g_cfg_disk, g_cfg_disk_len, tmp));
    assert(strcmp(tmp[0], "BIRD_V4.BIN") == 0 && strcmp(tmp[1], "ANIMAL_OPT.BIN") == 0);

    /* 3. User drops BIRD_V5.BIN on card & clicks Refresh (index 1 + slot_count[0] = 2 on handle[0]) */
    g_extra_bird_added = 1u;
    push_ev(st.handles[0], 1u + st.slot_count[0]);
    pump(30u, FX_EVENT_TICK);
    assert(g_scan_calls == 2u && st.slot_count[0] == 2u);
    assert(strcmp(st.slot_files[0][1], "BIRD_V5.BIN") == 0);

    /* 4. User restores Bird to Stock (index 0 on handle[0]) -> Animal untouched, AFMODEL.CFG updated */
    push_ev(st.handles[0], 0u);
    pump(30u, FX_EVENT_TICK);
    assert(g_svc_status.effective_name[0][0] == '\0');
    assert(strcmp(g_svc_status.effective_name[1], "ANIMAL_OPT.BIN") == 0);
    assert(g_cfg_writes == 2u);
    assert(afm_cfg_decode(g_cfg_disk, g_cfg_disk_len, tmp));
    assert(tmp[0][0] == '\0' && strcmp(tmp[1], "ANIMAL_OPT.BIN") == 0);

    /* 5. Clean stop */
    pump(10u, FX_EVENT_STOP);
    printf("test_af_models_plugin PASS (scans=%u applies=%u cfg_writes=%u list_updates=%u)\n",
           g_scan_calls, g_apply_calls, g_cfg_writes, g_list_updates);
    return 0;
}
