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
/* Binding rules of Core and the Port: opening a name that is still leased gives the old handle back,
 * and turning the master switch off ends the service behind it. */
static uint32_t g_master = 1u, g_svc_leased = 0u, g_svc_bound = 0u;
static uint32_t g_svc_opens = 0u, g_svc_closes = 0u, g_not_ready = 0u;
static uint32_t g_selected[AFM_TOTAL_ROWS];
static FxZ63Menu2ListChunk g_last_chunk[AFM_TOTAL_ROWS];
static uint32_t g_mock_skipped = 0u;
static uint64_t g_time = 0u;
static AfModelsSensStatus g_sens_status = { 0u, 0u, AF_MODELS_SENS_ST_ACTIVE, 0u };
static uint32_t g_sens_set_calls = 0u, g_sens_unsupported = 0u;

static void set_master(uint32_t on) {
    g_master = on;
    if (on) return;
    g_svc_bound = 0u;
    g_apply_ticks_left = 0u;
    for (uint32_t s = 0u; s < AF_MODELS_SLOTS; ++s) {
        g_svc_status.state[s] = AF_MODELS_STOCK;
        g_svc_status.effective_name[s][0] = '\0';
    }
    g_sens_status.requested = AF_MODELS_SENS_STOCK;
    g_sens_status.applied = AF_MODELS_SENS_STOCK;
    g_sens_status.state = AF_MODELS_SENS_ST_ACTIVE;
}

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
        else if (strcmp(name, AF_MODELS_NAME) == 0) {
            if (!g_svc_leased) {
                if (!g_master) { a->result = FX_INTERRUPTED; return; }
                g_svc_leased = g_svc_bound = 1u;
                ++g_svc_h;
                ++g_svc_opens;
            }
            a->result = FX_OK; a->value[0] = g_svc_h;
        }
        else a->result = FX_CAPABILITY;
        return;
    }
    if (q->operation == FX_S_PLATFORM && q->arg[0] == FX_BIND_CLOSE) {
        if (q->arg[1] == g_svc_h) {
            assert(g_svc_leased);
            g_svc_leased = g_svc_bound = 0u;
            ++g_svc_closes;
        }
        a->result = FX_OK;
        return;
    }
    if (q->operation == FX_S_EVENT) { a->result = FX_OK; return; }
    if (q->operation == FX_S_PLATFORM && q->arg[0] == FX_BIND_CALL) {
        const uint64_t h = q->arg[1];
        const uint32_t op = (uint32_t)q->arg[2];
        if (h == g_menu_h) {
            const uint32_t cmd = op & 0xffu;
            if (cmd == FX_Z63_MENU2_REGISTER) { a->result = FX_OK; a->value[0] = g_next_row++; return; }
            if (cmd == FX_Z63_MENU2_LIST_SET) {
                FxZ63Menu2ListChunk chunk;
                assert(q->bytes == sizeof(chunk));
                memcpy(&chunk, q->data, sizeof(chunk));
                assert(chunk.handle >= 10u && chunk.handle < 10u + AFM_TOTAL_ROWS);
                g_selected[chunk.handle - 10u] = chunk.selected;
                g_last_chunk[chunk.handle - 10u] = chunk;
                g_list_updates++; a->result = FX_OK; return;
            }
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
            assert(g_svc_leased);
            if (!g_master) { a->result = FX_INTERRUPTED; return; }
            if (!g_svc_bound) { a->result = FX_STALE; return; }
            if (op == AF_MODELS_SCAN) {
                g_scan_calls++;
                AfModelsScanSummary sum;
                memset(&sum, 0, sizeof(sum));
                sum.scan_seq = g_scan_calls;
                sum.slot_count[0] = g_extra_bird_added ? 2u : 1u;
                sum.slot_count[1] = 1u;
                sum.total = sum.slot_count[0] + sum.slot_count[1];
                sum.skipped = g_mock_skipped;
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
                if (g_not_ready) {
                    --g_not_ready;
                    g_svc_status.state[req.slot] = AF_MODELS_NOT_READY;
                    memcpy(a->data, &g_svc_status, sizeof(g_svc_status));
                    a->bytes = sizeof(g_svc_status); a->result = FX_STATE; return;
                }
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
            if (op == AF_MODELS_SENS_GET) {
                if (g_sens_unsupported) { a->result = FX_ARGUMENT; return; }
                memcpy(a->data, &g_sens_status, sizeof(g_sens_status));
                a->bytes = sizeof(g_sens_status); a->result = FX_OK; return;
            }
            if (op == AF_MODELS_SENS_SET) {
                if (g_sens_unsupported) { a->result = FX_ARGUMENT; return; }
                AfModelsSensRequest req;
                assert(q->bytes == sizeof(req));
                memcpy(&req, q->data, sizeof(req));
                if (req.level >= AF_MODELS_SENS_COUNT) { a->result = FX_ARGUMENT; return; }
                g_sens_set_calls++;
                g_sens_status.requested = req.level;
                g_sens_status.applied = req.level;
                g_sens_status.state = AF_MODELS_SENS_ST_ACTIVE;
                g_sens_status.syncs++;
                memcpy(a->data, &g_sens_status, sizeof(g_sens_status));
                a->bytes = sizeof(g_sens_status); a->result = FX_OK; return;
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
        api.time_ms = g_time += 10u;
        assert(fenestra_module_entry(&api.base) == 0);
        if (g_ex.request.sequence != g_ex.reply.sequence) {
            g_pending = 1;
            handle_request();
        }
    }
}

static void reboot(void) {
    pump(10u, FX_EVENT_STOP);
    assert(!g_svc_leased);
    memset(&st, 0, sizeof(st));
    memset(&g_ex, 0, sizeof(g_ex));
    memset(&g_svc_status, 0, sizeof(g_svc_status));
    for (uint32_t s = 0u; s < AF_MODELS_SLOTS; ++s) g_svc_status.state[s] = AF_MODELS_STOCK;
    g_sens_status = (AfModelsSensStatus){ 0u, 0u, AF_MODELS_SENS_ST_ACTIVE, 0u };
    g_next_row = 10u;
    g_time = 0u;
}

static void expect_saved(const char *bird, const char *animal) {
    char names[AF_MODELS_SLOTS][AF_MODELS_NAME_BYTES];
    uint32_t sens = 99u;
    assert(afm_cfg_decode(g_cfg_disk, g_cfg_disk_len, names, &sens));
    assert(strcmp(names[0], bird) == 0 && strcmp(names[1], animal) == 0);
}

/* The master switch goes off and on while a model is in use. */
static void test_master_switch(void) {
    assert(g_selected[1] == 1u);
    const uint32_t writes = g_cfg_writes, scans = g_scan_calls;
    set_master(0u);
    pump(500u, FX_EVENT_TICK);
    assert(!g_svc_leased && g_selected[1] == 0u); /* the menu no longer claims the model */
    set_master(1u);
    pump(500u, FX_EVENT_TICK);
    assert(g_svc_bound && g_selected[1] == 0u);
    assert(g_cfg_writes == writes && g_scan_calls == scans); /* the saved choice stays */
    expect_saved("", "ANIMAL_OPT.BIN");
    push_ev(st.handles[0], 1u);
    pump(40u, FX_EVENT_TICK);
    assert(strcmp(g_svc_status.effective_name[0], "BIRD_V4.BIN") == 0 && g_selected[0] == 1u);
    expect_saved("BIRD_V4.BIN", "ANIMAL_OPT.BIN");

    /* Off and on again before the plugin looked: the first choice must still arrive. */
    pump(250u, FX_EVENT_TICK);
    while (st.refresh_due < g_time + 1000u) pump(1u, FX_EVENT_TICK);
    set_master(0u);
    set_master(1u);
    push_ev(st.handles[0], 2u);
    pump(60u, FX_EVENT_TICK);
    assert(strcmp(g_svc_status.effective_name[0], "BIRD_V5.BIN") == 0 && g_selected[0] == 2u);

    /* The same for a new scan. */
    while (st.refresh_due < g_time + 1000u) pump(1u, FX_EVENT_TICK);
    set_master(0u);
    set_master(1u);
    const uint32_t before = g_scan_calls;
    push_ev(st.handles[0], 1u + st.slot_count[0]);
    pump(500u, FX_EVENT_TICK);
    assert(g_scan_calls == before + 1u && st.slot_count[0] == 2u && g_selected[0] == 0u);
}

/* The camera loads its stock models again: the menu must say so, the saved choice stays. */
static void test_camera_reload(void) {
    push_ev(st.handles[0], 1u);
    pump(40u, FX_EVENT_TICK);
    assert(g_selected[0] == 1u);
    const uint32_t writes = g_cfg_writes;
    g_svc_status.state[0] = AF_MODELS_RESTORED;
    g_svc_status.effective_name[0][0] = '\0';
    pump(250u, FX_EVENT_TICK);
    assert(g_selected[0] == 0u && g_cfg_writes == writes);
    expect_saved("BIRD_V4.BIN", "ANIMAL_OPT.BIN");
    const uint32_t updates = g_list_updates;
    pump(1000u, FX_EVENT_TICK);
    assert(g_list_updates == updates); /* nothing changed, nothing drawn */
}

/* Started with the master switch off: restores the saved models once it is on. */
static void test_boot_master_off(void) {
    set_master(0u);
    reboot();
    const uint32_t applies = g_apply_calls;
    pump(300u, FX_EVENT_TICK);
    assert(!g_svc_leased && g_apply_calls == applies);
    set_master(1u);
    pump(400u, FX_EVENT_TICK);
    assert(strcmp(g_svc_status.effective_name[0], "BIRD_V4.BIN") == 0 && g_selected[0] == 1u);
    assert(strcmp(g_svc_status.effective_name[1], "ANIMAL_OPT.BIN") == 0 && g_selected[1] == 1u);
}

/* The subject detection is not up at the start: the saved models are tried again, a new choice wins. */
static void test_boot_not_ready(void) {
    reboot();
    const uint32_t writes = g_cfg_writes, applies = g_apply_calls;
    g_not_ready = 3u;
    pump(100u, FX_EVENT_TICK);
    assert(g_apply_calls == applies + 1u); /* waits between two tries */
    pump(1500u, FX_EVENT_TICK);
    assert(strcmp(g_svc_status.effective_name[0], "BIRD_V4.BIN") == 0);
    assert(strcmp(g_svc_status.effective_name[1], "ANIMAL_OPT.BIN") == 0);
    assert(g_cfg_writes == writes);

    reboot();
    g_not_ready = 1u;
    pump(100u, FX_EVENT_TICK);
    push_ev(st.handles[0], 2u);
    pump(1000u, FX_EVENT_TICK);
    assert(strcmp(g_svc_status.effective_name[0], "BIRD_V5.BIN") == 0);
    expect_saved("BIRD_V5.BIN", "ANIMAL_OPT.BIN");
}

static int u16_contains(const uint16_t *hay, const uint16_t *needle) {
    for (uint32_t i = 0u; hay[i]; ++i) {
        uint32_t j = 0u;
        while (needle[j] && hay[i + j] == needle[j]) ++j;
        if (!needle[j]) return 1;
    }
    return 0;
}

static void test_error_and_skip_labels(void) {
    /* Verify skipped-file count appears in refresh row */
    g_mock_skipped = 2u;
    push_ev(st.handles[0], 1u + st.slot_count[0]);
    pump(60u, FX_EVENT_TICK);
    assert(u16_contains(g_last_chunk[0].labels[1u + st.slot_count[0]], u"跳过2个"));

    /* Verify specific failure labels appear on row 0 */
    g_svc_status.state[0] = AF_MODELS_FAILED;
    g_svc_status.error[0] = AF_MODELS_ERR_ALLOC;
    g_svc_status.effective_name[0][0] = '\0';
    pump(250u, FX_EVENT_TICK);
    assert(u16_contains(g_last_chunk[0].labels[0], u"内存不足"));

    g_svc_status.error[0] = AF_MODELS_ERR_CRC;
    pump(250u, FX_EVENT_TICK);
    assert(u16_contains(g_last_chunk[0].labels[0], u"CRC错误"));
    g_mock_skipped = 0u;
}

static void test_sensitivity_lifecycle(void) {
    /* 1. v1 CFG backward compatibility */
    AfmCfgRecord v1;
    memset(&v1, 0, sizeof(v1));
    v1.magic = AFM_CFG_MAGIC;
    v1.version = AFM_CFG_VERSION_V1;
    strcpy(v1.names[0], "BIRD_V4.BIN");
    v1.crc32 = z502_cfg_crc32((const uint8_t *)&v1, 8u + AF_MODELS_SLOTS * AF_MODELS_NAME_BYTES);
    char names[AF_MODELS_SLOTS][AF_MODELS_NAME_BYTES];
    uint32_t sens = 99u;
    assert(afm_cfg_decode(&v1, sizeof(v1), names, &sens) && sens == AF_MODELS_SENS_STOCK &&
           strcmp(names[0], "BIRD_V4.BIN") == 0);

    /* 2. User selects High sensitivity -> applied & persisted in AFMODEL.CFG v2 */
    const uint32_t writes0 = g_cfg_writes;
    push_ev(st.handles[AFM_SENS_ROW], AF_MODELS_SENS_HIGH);
    pump(40u, FX_EVENT_TICK);
    assert(g_sens_status.requested == AF_MODELS_SENS_HIGH && g_selected[AFM_SENS_ROW] == AF_MODELS_SENS_HIGH);
    assert(g_cfg_writes == writes0 + 1u);
    assert(afm_cfg_decode(g_cfg_disk, g_cfg_disk_len, names, &sens) && sens == AF_MODELS_SENS_HIGH);

    /* 3. Cold reboot restores saved High sensitivity without rewriting CFG */
    const uint32_t writes1 = g_cfg_writes;
    const uint32_t sets1 = g_sens_set_calls;
    reboot();
    pump(60u, FX_EVENT_INIT);
    assert(g_sens_set_calls == sets1 + 1u && g_sens_status.requested == AF_MODELS_SENS_HIGH);
    assert(g_selected[AFM_SENS_ROW] == AF_MODELS_SENS_HIGH && g_cfg_writes == writes1);

    /* 4. Older Port without SENS_GET/SET degrades cleanly */
    g_sens_unsupported = 1u;
    reboot();
    pump(60u, FX_EVENT_INIT);
    assert(st.sens_unsupported == 1u && u16_contains(g_last_chunk[AFM_SENS_ROW].labels[0], u"不支持"));
    g_sens_unsupported = 0u;
}

int main(void) {
    /* Seed AFMODEL.CFG with saved Bird model to verify cold-boot restore */
    char init_names[AF_MODELS_SLOTS][AF_MODELS_NAME_BYTES];
    memset(init_names, 0, sizeof(init_names));
    strcpy(init_names[0], "BIRD_V4.BIN");
    AfmCfgRecord rec;
    afm_cfg_encode(&rec, init_names, AF_MODELS_SENS_STOCK);
    memcpy(g_cfg_disk, &rec, sizeof(rec));
    g_cfg_disk_len = sizeof(rec);
    /* Verify corruption rejection (both payload & sensitivity field) */
    uint8_t bad[sizeof(AfmCfgRecord)];
    memcpy(bad, &rec, sizeof(rec));
    bad[20] ^= 0x40u;
    char tmp[AF_MODELS_SLOTS][AF_MODELS_NAME_BYTES];
    uint32_t tmp_sens = 99u;
    assert(!afm_cfg_decode(bad, sizeof(bad), tmp, &tmp_sens));
    memcpy(bad, &rec, sizeof(rec));
    bad[sizeof(rec) - 4u] = 1u; /* flip sensitivity byte without updating CRC */
    assert(!afm_cfg_decode(bad, sizeof(bad), tmp, &tmp_sens));
    assert(afm_cfg_decode(&rec, sizeof(rec), tmp, &tmp_sens) &&
           strcmp(tmp[0], "BIRD_V4.BIN") == 0 && tmp_sens == AF_MODELS_SENS_STOCK);

    for (uint32_t s = 0u; s < AF_MODELS_SLOTS; ++s) g_svc_status.state[s] = AF_MODELS_STOCK;

    /* 1. Boot -> scan -> list -> boot-restore BIRD_V4.BIN */
    pump(60u, FX_EVENT_INIT);
    assert(g_scan_calls == 1u && g_apply_calls == 1u);
    assert(strcmp(g_svc_status.effective_name[0], "BIRD_V4.BIN") == 0);
    assert(g_cfg_writes == 0u); /* boot restore does not rewrite unchanged cfg */

    /* 2. User selects Animal model (index 1 on handle[1]=11) -> applied + saved to AFMODEL.CFG */
    push_ev(st.handles[1], 1u);
    pump(40u, FX_EVENT_TICK);
    assert(strcmp(g_svc_status.effective_name[1], "ANIMAL_OPT.BIN") == 0);
    assert(g_cfg_writes == 1u);
    assert(afm_cfg_decode(g_cfg_disk, g_cfg_disk_len, tmp, &tmp_sens));
    assert(strcmp(tmp[0], "BIRD_V4.BIN") == 0 && strcmp(tmp[1], "ANIMAL_OPT.BIN") == 0);

    /* 3. User drops BIRD_V5.BIN on card & clicks Refresh (index 1 + slot_count[0] = 2 on handle[0]) */
    g_extra_bird_added = 1u;
    push_ev(st.handles[0], 1u + st.slot_count[0]);
    pump(40u, FX_EVENT_TICK);
    assert(g_scan_calls == 2u && st.slot_count[0] == 2u);
    assert(strcmp(st.slot_files[0][1], "BIRD_V5.BIN") == 0);

    /* 4. User restores Bird to Stock (index 0 on handle[0]) -> Animal untouched, AFMODEL.CFG updated */
    push_ev(st.handles[0], 0u);
    pump(40u, FX_EVENT_TICK);
    assert(g_svc_status.effective_name[0][0] == '\0');
    assert(strcmp(g_svc_status.effective_name[1], "ANIMAL_OPT.BIN") == 0);
    assert(g_cfg_writes == 2u);
    assert(afm_cfg_decode(g_cfg_disk, g_cfg_disk_len, tmp, &tmp_sens));
    assert(tmp[0][0] == '\0' && strcmp(tmp[1], "ANIMAL_OPT.BIN") == 0);

    /* 5. Lost service, camera reload, late start, AI sensitivity */
    test_master_switch();
    test_camera_reload();
    test_boot_master_off();
    test_boot_not_ready();
    test_error_and_skip_labels();
    test_sensitivity_lifecycle();

    /* 6. Clean stop */
    pump(10u, FX_EVENT_STOP);
    printf("test_af_models_plugin PASS (scans=%u applies=%u cfg_writes=%u list_updates=%u)\n",
           g_scan_calls, g_apply_calls, g_cfg_writes, g_list_updates);
    return 0;
}
