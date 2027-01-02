/* Z50II Slot 19 dynamic SD-card AF subject-detection model switcher (camera.af.models v2).
 *
 * Registers 5 list rows under Fenestra -> Focus (Bird 744, Animal 740, Airplane 754, People 700,
 * Vehicle 750). Scans A:\FENESTRA\AI_MODELS\ (and legacy A:\AI_MODELS\) at runtime so users can
 * drop in updated Z8M1 or raw PCNNP weights without recompiling the Port or this plugin.
 * Persists per-slot filenames in <boot>:\FENESTRA\AFMODEL.CFG via card.files. */
#include "fenestra_sdk.h"
#include "port_menu.h"
#include "port_af_models.h"
#include "afm_cfg.h"

#define AFM_MAX_PER_SLOT 10u /* 1 Stock + 10 models + 1 Refresh = 12 == FX_Z63_MENU2_LIST_CHUNK */
#define AFM_SENS_ROW AF_MODELS_SLOTS
#define AFM_TOTAL_ROWS (AF_MODELS_SLOTS + 1u)
_Static_assert(1u + AFM_MAX_PER_SLOT + 1u == FX_Z63_MENU2_LIST_CHUNK, "fits single list chunk");
/* How often an idle plugin reads the service again: the camera may reload the stock models by itself,
 * and the Fenestra master switch ends the binding. */
#define AFM_REFRESH_MS 2000u

enum Phase {
    PH_OPEN_MENU, PH_REG_ROW,
    PH_CFG_BIND, PH_CFG_RD_OPEN, PH_CFG_RD_READ, PH_CFG_RD_CLOSE,
    PH_CFG_WR_OPEN, PH_CFG_WRITE, PH_CFG_WR_CLOSE,
    PH_OPEN_SVC, PH_CLOSE_SVC, PH_SCAN, PH_LIST_SLOT, PH_LIST_SLOT2, PH_UPDATE_LIST,
    PH_APPLY, PH_STATUS, PH_SENS_SET, PH_SENS_GET, PH_POLL
};

static const struct {
    const char *id;
    int32_t order;
    uint16_t title_zh[FX_Z63_MENU2_TEXT_UTF16];
    uint16_t title_en[FX_Z63_MENU2_TEXT_UTF16];
    uint16_t help_zh[FX_Z63_MENU2_HELP_UTF16];
    uint16_t help_en[FX_Z63_MENU2_HELP_UTF16];
} k_rows[AFM_TOTAL_ROWS] = {
    { "z502_afm_bird", 10, u"鸟类模型 (744)", u"Bird model (744)",
      u"热切换卡内鸟类模型，选内置恢复默认", u"Hot-swap Bird Z8M1/PCNNP model from card" },
    { "z502_afm_animal", 11, u"动物模型 (740)", u"Animal model (740)",
      u"热切换卡内动物模型，选内置恢复默认", u"Hot-swap Animal Z8M1/PCNNP model from card" },
    { "z502_afm_plane", 12, u"飞机模型 (754)", u"Airplane model (754)",
      u"热切换卡内飞机模型，选内置恢复默认", u"Hot-swap Airplane Z8M1/PCNNP model from card" },
    { "z502_afm_people", 13, u"人物模型 (700)", u"People model (700)",
      u"热切换卡内人物模型，选内置恢复默认", u"Hot-swap People Z8M1/PCNNP model from card" },
    { "z502_afm_veh", 14, u"交通工具模型 (750)", u"Vehicle model (750)",
      u"热切换卡内交通模型，选内置恢复默认", u"Hot-swap Vehicle Z8M1/PCNNP model from card" },
    { "z502_afm_sens", 9, u"AI 识别灵敏度", u"AF Sensitivity",
      u"调整AI主体识别灵敏度，高敏易锁远小目标，精准减少误锁",
      u"Adjust AI subject detection threshold" },
};

static struct {
    FxSdkClient client;
    enum Phase phase;
    uint64_t menu, svc, cfg, cfg_file;
    uint32_t owner, generation, retries, stopping;
    uint32_t handles[AFM_TOTAL_ROWS];
    uint32_t reg_idx, list_slot, update_slot, poll_slot;
    uint32_t slot_count[AF_MODELS_SLOTS];
    char slot_files[AF_MODELS_SLOTS][AFM_MAX_PER_SLOT][AF_MODELS_NAME_BYTES];
    AfModelsStatus status;
    uint32_t status_valid;
    AfModelsSensStatus sens_status;
    uint32_t sens_status_valid, sens_unsupported;
    uint32_t saved_sens, sens_req, sens_boot_pending, sens_apply_active, sens_from_boot, sens_apply_again;
    uint32_t apply_slot, apply_force, apply_active, apply_from_boot;
    char apply_name[AF_MODELS_NAME_BYTES];
    char saved_names[AF_MODELS_SLOTS][AF_MODELS_NAME_BYTES];
    uint32_t boot_restore_mask, cfg_dirty, cfg_tries;
    uint8_t boot_restore_tries[AF_MODELS_SLOTS];
    uint32_t list_dirty_mask, poll_status_needed;
    uint32_t scanned, apply_again, scan_skipped;
    uint64_t now, refresh_due, restore_due;
} st;

static int str_eq(const char *a, const char *b) {
    for (uint32_t i = 0u; i < AF_MODELS_NAME_BYTES; ++i) {
        if (a[i] != b[i]) return 0;
        if (!a[i]) return 1;
    }
    return 1;
}

static FxResult menu_call(const FxServiceModule *api, uint32_t op, const void *data, uint32_t bytes) {
    return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.menu,
                           (FX_Z63_MENU2_VERSION << 8) | op, 0u, data, bytes);
}

static FxResult svc_call(const FxServiceModule *api, uint32_t op, const void *data, uint32_t bytes) {
    return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.svc, op, 0u, data, bytes);
}

static FxResult cfg_call(const FxServiceModule *api, uint32_t cmd, const void *data, uint32_t bytes) {
    return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.cfg, cmd, 0u, data, bytes);
}

static uint32_t append_u16(uint16_t *dst, uint32_t cap, uint32_t pos, const uint16_t *src) {
    for (uint32_t i = 0u; pos + 1u < cap && src[i]; ++i) dst[pos++] = src[i];
    for (uint32_t i = pos; i < cap; ++i) dst[i] = 0u;
    return pos;
}

static uint32_t append_dec_u16(uint16_t *dst, uint32_t cap, uint32_t pos, uint32_t v) {
    uint16_t digits[12];
    uint32_t n = 11u;
    digits[n] = 0u;
    do { digits[--n] = (uint16_t)('0' + (v % 10u)); v /= 10u; } while (v && n > 0u);
    return append_u16(dst, cap, pos, digits + n);
}

static const uint16_t *afm_err_zh(uint32_t err) {
    switch (err) {
    case AF_MODELS_ERR_ALLOC: return u"内存不足";
    case AF_MODELS_ERR_NOT_READY: return u"IPU未准备";
    case AF_MODELS_ERR_LOCK: return u"IPU超时";
    case AF_MODELS_ERR_OPEN: return u"打不开文件";
    case AF_MODELS_ERR_READ: return u"读卡失败";
    case AF_MODELS_ERR_HEADER: return u"文件头无效";
    case AF_MODELS_ERR_LENGTH: return u"长度不符";
    case AF_MODELS_ERR_CRC: return u"CRC错误";
    case AF_MODELS_ERR_SLOT_MISMATCH: return u"槽位不匹配";
    case AF_MODELS_ERR_CMD_HEAD: return u"架构不兼容";
    case AF_MODELS_ERR_POOL:
    case AF_MODELS_ERR_ROM: return u"IPU池错误";
    case AF_MODELS_ERR_VERIFY: return u"回读校验错";
    case AF_MODELS_ERR_CHANGED:
    case AF_MODELS_ERR_RELOAD: return u"机身已重载";
    case AF_MODELS_ERR_BUSY: return u"相机正使用";
    default: return u"上次失败";
    }
}

static void put_u16(uint16_t *dst, uint32_t cap, const uint16_t *src) {
    (void)append_u16(dst, cap, 0u, src);
}

static void put_stem(uint16_t *dst, uint32_t cap, uint16_t mark, const char *name) {
    uint32_t out = 0u;
    if (out + 2u < cap) { dst[out++] = mark; dst[out++] = ' '; }
    uint32_t dot = 0xffffffffu, len = 0u;
    for (; len < AF_MODELS_NAME_BYTES && name[len]; ++len)
        if (name[len] == '.') dot = len;
    const uint32_t end = (dot > 0u && dot < len) ? dot : len;
    for (uint32_t i = 0u; i < end && out + 1u < cap; ++i)
        dst[out++] = (uint16_t)(unsigned char)name[i];
    for (; out < cap; ++out) dst[out] = 0u;
}

static uint32_t selected_index(uint32_t slot) {
    if (!st.status_valid || st.status.effective_name[slot][0] == '\0') return 0u;
    for (uint32_t i = 0u; i < st.slot_count[slot]; ++i) {
        if (str_eq(st.slot_files[slot][i], st.status.effective_name[slot])) return i + 1u;
    }
    return 0u;
}

static FxResult submit_update_sens(const FxServiceModule *api) {
    static const uint16_t *const k_names[AF_MODELS_SENS_COUNT] = {
        u"标准 / Stock", u"高敏 / High", u"精准 / Strict"
    };
    const uint32_t sel = (!st.sens_unsupported && st.sens_status_valid &&
                          st.sens_status.requested < AF_MODELS_SENS_COUNT)
                             ? st.sens_status.requested : AF_MODELS_SENS_STOCK;
    FxZ63Menu2ListChunk chunk;
    z502_cfg_zero(&chunk, sizeof(chunk));
    chunk.handle = st.handles[AFM_SENS_ROW];
    chunk.total = AF_MODELS_SENS_COUNT;
    chunk.count = AF_MODELS_SENS_COUNT;
    chunk.selected = sel;
    for (uint32_t i = 0u; i < AF_MODELS_SENS_COUNT; ++i) {
        uint32_t p = append_u16(chunk.labels[i], FX_Z63_MENU2_LIST_LABEL_UTF16, 0u,
                                i == sel ? u"* " : u"  ");
        p = append_u16(chunk.labels[i], FX_Z63_MENU2_LIST_LABEL_UTF16, p, k_names[i]);
        if (i == sel) {
            if (st.sens_unsupported)
                (void)append_u16(chunk.labels[i], FX_Z63_MENU2_LIST_LABEL_UTF16, p, u" (不支持)");
            else if (st.sens_status_valid && st.sens_status.state == AF_MODELS_SENS_ST_PENDING)
                (void)append_u16(chunk.labels[i], FX_Z63_MENU2_LIST_LABEL_UTF16, p, u" (待XM6)");
            else if (st.sens_status_valid && st.sens_status.state == AF_MODELS_SENS_ST_ERROR)
                (void)append_u16(chunk.labels[i], FX_Z63_MENU2_LIST_LABEL_UTF16, p, u" (校验错)");
        }
    }
    return menu_call(api, FX_Z63_MENU2_LIST_SET, &chunk, sizeof(chunk));
}

static FxResult submit_update_list(const FxServiceModule *api, uint32_t slot) {
    if (slot == AFM_SENS_ROW) return submit_update_sens(api);
    const uint32_t n = st.slot_count[slot];
    const uint32_t sel = selected_index(slot);
    const uint32_t sstate = st.status_valid ? st.status.state[slot] : AF_MODELS_UNKNOWN;
    FxZ63Menu2ListChunk chunk;
    z502_cfg_zero(&chunk, sizeof(chunk));
    chunk.handle = st.handles[slot];
    chunk.total = 1u + n + 1u;
    chunk.count = chunk.total;
    chunk.selected = sel;
    if (sstate == AF_MODELS_REQUESTED)
        put_u16(chunk.labels[0], FX_Z63_MENU2_LIST_LABEL_UTF16, u"  内置模型 (加载中...)");
    else if (sstate == AF_MODELS_RESTORE_PENDING)
        put_u16(chunk.labels[0], FX_Z63_MENU2_LIST_LABEL_UTF16, u"  内置模型 (恢复中...)");
    else if (sstate == AF_MODELS_FAILED) {
        uint32_t p = append_u16(chunk.labels[0], FX_Z63_MENU2_LIST_LABEL_UTF16, 0u,
                                sel == 0u ? u"* 内置 (" : u"  内置 (");
        p = append_u16(chunk.labels[0], FX_Z63_MENU2_LIST_LABEL_UTF16, p, afm_err_zh(st.status.error[slot]));
        (void)append_u16(chunk.labels[0], FX_Z63_MENU2_LIST_LABEL_UTF16, p, u")");
    } else if (sstate == AF_MODELS_NOT_READY) {
        const uint32_t e = st.status.error[slot];
        uint32_t p = append_u16(chunk.labels[0], FX_Z63_MENU2_LIST_LABEL_UTF16, 0u, u"* 内置 (");
        p = append_u16(chunk.labels[0], FX_Z63_MENU2_LIST_LABEL_UTF16, p, e ? afm_err_zh(e) : u"IPU未准备");
        (void)append_u16(chunk.labels[0], FX_Z63_MENU2_LIST_LABEL_UTF16, p, u")");
    } else
        put_u16(chunk.labels[0], FX_Z63_MENU2_LIST_LABEL_UTF16,
                sel == 0u ? u"* 内置模型 / Stock" : u"  内置模型 / Stock");
    for (uint32_t i = 0u; i < n; ++i) {
        put_stem(chunk.labels[1u + i], FX_Z63_MENU2_LIST_LABEL_UTF16,
                 (sel == 1u + i) ? '*' : ' ', st.slot_files[slot][i]);
    }
    if (st.scan_skipped > 0u) {
        uint32_t p = append_u16(chunk.labels[1u + n], FX_Z63_MENU2_LIST_LABEL_UTF16, 0u, u"  重新扫描 (跳过");
        p = append_dec_u16(chunk.labels[1u + n], FX_Z63_MENU2_LIST_LABEL_UTF16, p, st.scan_skipped);
        (void)append_u16(chunk.labels[1u + n], FX_Z63_MENU2_LIST_LABEL_UTF16, p, u"个)");
    } else {
        put_u16(chunk.labels[1u + n], FX_Z63_MENU2_LIST_LABEL_UTF16, u"  重新扫描卡内模型");
    }
    return menu_call(api, FX_Z63_MENU2_LIST_SET, &chunk, sizeof(chunk));
}

static int pick_next_dirty_list(void) {
    for (uint32_t s = 0u; s < AFM_TOTAL_ROWS; ++s) {
        if ((st.list_dirty_mask >> s) & 1u) { st.update_slot = s; return 1; }
    }
    return 0;
}

static int pick_next_boot_restore(void) {
    if (st.apply_active || !st.svc || st.now < st.restore_due) return 0;
    for (uint32_t s = 0u; s < AF_MODELS_SLOTS; ++s) {
        if (!((st.boot_restore_mask >> s) & 1u)) continue;
        st.boot_restore_mask &= ~(1u << s);
        if (!st.saved_names[s][0]) continue;
        st.apply_slot = s;
        st.apply_force = 0u;
        st.apply_from_boot = 1u;
        afm_cfg_copy(st.apply_name, st.saved_names[s]);
        st.apply_active = 1u;
        st.phase = PH_APPLY;
        return 1;
    }
    return 0;
}

static void advance_idle(void) {
    if (pick_next_dirty_list()) { st.phase = PH_UPDATE_LIST; return; }
    if (st.poll_status_needed && st.svc) { st.phase = PH_STATUS; return; }
    if (st.cfg_dirty && st.cfg) { st.phase = PH_CFG_WR_OPEN; return; }
    if (st.svc && !st.scanned && !st.apply_active && !st.sens_apply_active) { st.phase = PH_SCAN; return; }
    if (st.svc && !st.sens_unsupported && st.sens_boot_pending && !st.sens_apply_active) {
        st.sens_boot_pending = 0u;
        st.sens_req = st.saved_sens;
        st.sens_from_boot = 1u;
        st.sens_apply_active = 1u;
        st.phase = PH_SENS_SET;
        return;
    }
    if (pick_next_boot_restore()) return;
    if (st.now >= st.refresh_due) { st.phase = st.svc ? PH_STATUS : PH_OPEN_SVC; return; }
    st.phase = PH_POLL;
}

/* The master switch was turned off (FX_INTERRUPTED), or off and on again (FX_STALE). The Port has put the
 * stock models back, and Core returns the same dead handle until it is closed. */
static int service_lost(const FxServiceReply *r) {
    if (r->result != FX_STALE && r->result != FX_INTERRUPTED) return 0;
    if (st.phase == PH_APPLY && st.apply_from_boot) {
        st.boot_restore_mask |= 1u << st.apply_slot;
        st.apply_active = 0u;
    } else if (st.phase != PH_APPLY || st.apply_again) {
        st.apply_active = 0u;
    }
    st.apply_again = st.apply_active; /* a menu choice is sent once more on the new handle */
    if (st.phase == PH_SENS_SET && st.sens_from_boot) {
        st.sens_boot_pending = 1u;
        st.sens_apply_active = 0u;
    } else if (st.phase != PH_SENS_SET || st.sens_apply_again) {
        st.sens_apply_active = 0u;
    }
    st.sens_apply_again = st.sens_apply_active;
    st.poll_status_needed = 0u;
    st.status_valid = 0u;
    st.sens_status_valid = 0u;
    st.list_dirty_mask = (1u << AFM_TOTAL_ROWS) - 1u;
    st.phase = PH_CLOSE_SVC;
    return 1;
}

static FxResult submit_cfg(const FxServiceModule *api) {
    if (st.phase == PH_CFG_BIND)
        return fx_sdk_open(&st.client, api, Z502_CFG_BINDING, Z502_CFG_VERSION);
    if (st.phase == PH_CFG_RD_OPEN || st.phase == PH_CFG_WR_OPEN) {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.mode = (st.phase == PH_CFG_RD_OPEN) ? FX_FILE_READ_ONLY : FX_FILE_WRITE_TRUNCATE;
        z502_cfg_name(&req, AFM_CFG_FILE);
        return cfg_call(api, FX_FILE_OPEN, &req, sizeof(req));
    }
    if (st.phase == PH_CFG_RD_READ) {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = st.cfg_file;
        req.bytes = sizeof(AfmCfgRecord);
        return cfg_call(api, FX_FILE_READ, &req, sizeof(req));
    }
    if (st.phase == PH_CFG_WRITE) {
        AfmCfgWrite w;
        z502_cfg_zero(&w, sizeof(w));
        w.req.handle = st.cfg_file;
        w.req.bytes = sizeof(AfmCfgRecord);
        afm_cfg_encode(&w.rec, st.saved_names, st.saved_sens);
        return cfg_call(api, FX_FILE_WRITE, &w, sizeof(w));
    }
    FxFileRequest req;
    z502_cfg_zero(&req, sizeof(req));
    req.handle = st.cfg_file;
    return cfg_call(api, FX_FILE_CLOSE, &req, sizeof(req));
}

static FxResult submit(const FxServiceModule *api) {
    if (st.phase >= PH_CFG_BIND && st.phase <= PH_CFG_WR_CLOSE) return submit_cfg(api);
    switch (st.phase) {
    case PH_OPEN_MENU:
        return fx_sdk_open(&st.client, api, FX_Z63_MENU_BINDING, FX_Z63_MENU_VERSION);
    case PH_REG_ROW: {
        FxZ63Menu2Row row;
        z502_cfg_zero(&row, sizeof(row));
        row.size = sizeof(row);
        row.version = FX_Z63_MENU2_VERSION;
        afm_cfg_copy(row.id, k_rows[st.reg_idx].id);
        row.place = FX_Z63_MENU_PLACE_CAT_FOCUS;
        row.control = FX_Z63_MENU2_CONTROL_LIST;
        row.order = k_rows[st.reg_idx].order;
        row.visible = 1u;
        row.enabled = 1u;
        __builtin_memcpy(row.title_zh, k_rows[st.reg_idx].title_zh, sizeof(row.title_zh));
        __builtin_memcpy(row.title_en, k_rows[st.reg_idx].title_en, sizeof(row.title_en));
        __builtin_memcpy(row.help_zh, k_rows[st.reg_idx].help_zh, sizeof(row.help_zh));
        __builtin_memcpy(row.help_en, k_rows[st.reg_idx].help_en, sizeof(row.help_en));
        return menu_call(api, FX_Z63_MENU2_REGISTER, &row, sizeof(row));
    }
    case PH_OPEN_SVC:
        return fx_sdk_open(&st.client, api, AF_MODELS_NAME, AF_MODELS_VERSION);
    case PH_CLOSE_SVC:
        return fx_sdk_platform(&st.client, api, FX_BIND_CLOSE, st.svc, 0u, 0u, 0, 0u);
    case PH_SCAN:
        return svc_call(api, AF_MODELS_SCAN, 0, 0u);
    case PH_LIST_SLOT:
    case PH_LIST_SLOT2: {
        AfModelsListQuery lq = {
            .slot_filter = st.list_slot,
            .offset = (st.phase == PH_LIST_SLOT) ? 0u : AF_MODELS_LIST_PAGE_MAX
        };
        return svc_call(api, AF_MODELS_LIST, &lq, sizeof(lq));
    }
    case PH_UPDATE_LIST:
        return submit_update_list(api, st.update_slot);
    case PH_APPLY: {
        AfModelsApplyRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.slot = st.apply_slot;
        req.flags = st.apply_force ? AF_MODELS_REQ_FORCE : 0u;
        afm_cfg_copy(req.filename, st.apply_name);
        return svc_call(api, AF_MODELS_APPLY, &req, sizeof(req));
    }
    case PH_STATUS:
        return svc_call(api, AF_MODELS_STATUS, 0, 0u);
    case PH_SENS_SET: {
        AfModelsSensRequest req = { .level = st.sens_req };
        return svc_call(api, AF_MODELS_SENS_SET, &req, sizeof(req));
    }
    case PH_SENS_GET:
        return svc_call(api, AF_MODELS_SENS_GET, 0, 0u);
    case PH_POLL: {
        FxZ63MenuHandle h = { st.handles[st.poll_slot], 0u };
        return menu_call(api, FX_Z63_MENU2_EVENT, &h, sizeof(h));
    }
    default:
        return FX_ARGUMENT;
    }
}

static void consume_cfg(const FxServiceReply *r) {
    if (st.phase == PH_CFG_BIND) {
        st.cfg = (r->result == FX_OK && r->value[0]) ? r->value[0] : 0u;
        st.phase = st.cfg ? PH_CFG_RD_OPEN : PH_OPEN_SVC;
    } else if (st.phase == PH_CFG_RD_OPEN) {
        if (r->result == FX_OK && r->value[0]) {
            st.cfg_file = r->value[0];
            st.cfg_tries = 0u;
            st.phase = PH_CFG_RD_READ;
        } else if (r->result != FX_EMPTY && ++st.cfg_tries < 4u) {
            st.phase = PH_CFG_RD_OPEN;
        } else {
            st.cfg_tries = 0u;
            st.phase = PH_OPEN_SVC;
        }
    } else if (st.phase == PH_CFG_RD_READ) {
        if (r->result == FX_OK && afm_cfg_decode(r->data, r->bytes, st.saved_names, &st.saved_sens)) {
            for (uint32_t s = 0u; s < AF_MODELS_SLOTS; ++s)
                if (st.saved_names[s][0]) st.boot_restore_mask |= 1u << s;
            if (st.saved_sens != AF_MODELS_SENS_STOCK) st.sens_boot_pending = 1u;
        }
        st.phase = PH_CFG_RD_CLOSE;
    } else if (st.phase == PH_CFG_RD_CLOSE) {
        st.cfg_file = 0u;
        st.phase = PH_OPEN_SVC;
    } else if (st.phase == PH_CFG_WR_OPEN) {
        if (r->result == FX_OK && r->value[0]) { st.cfg_file = r->value[0]; st.phase = PH_CFG_WRITE; }
        else { if (++st.cfg_tries >= 3u) st.cfg_dirty = 0u; advance_idle(); }
    } else if (st.phase == PH_CFG_WRITE) {
        if (r->result == FX_OK && r->value[0] == sizeof(AfmCfgRecord)) { st.cfg_dirty = 0u; st.cfg_tries = 0u; }
        else if (++st.cfg_tries >= 3u) st.cfg_dirty = 0u;
        st.phase = PH_CFG_WR_CLOSE;
    } else {
        st.cfg_file = 0u;
        advance_idle();
    }
}

static void consume_status(const FxServiceReply *r) {
    st.refresh_due = st.now + AFM_REFRESH_MS;
    if (r->result == FX_OK && r->bytes == sizeof(AfModelsStatus)) {
        const AfModelsStatus old = st.status;
        const uint32_t had_status = st.status_valid;
        __builtin_memcpy(&st.status, r->data, sizeof(st.status));
        st.status_valid = 1u;
        uint32_t still_busy = 0u;
        for (uint32_t s = 0u; s < AF_MODELS_SLOTS; ++s) {
            if (!had_status || old.state[s] != st.status.state[s] ||
                old.error[s] != st.status.error[s] ||
                !str_eq(old.effective_name[s], st.status.effective_name[s]))
                st.list_dirty_mask |= 1u << s;
            if (st.status.state[s] == AF_MODELS_REQUESTED || st.status.state[s] == AF_MODELS_RESTORE_PENDING)
                still_busy = 1u;
        }
        st.poll_status_needed = still_busy;
        if (st.apply_active && !still_busy) {
            const uint32_t s = st.apply_slot;
            if (!st.apply_from_boot &&
                (st.status.state[s] == AF_MODELS_APPLIED || st.status.state[s] == AF_MODELS_RESTORED ||
                 st.status.state[s] == AF_MODELS_STOCK)) {
                afm_cfg_copy(st.saved_names[s], st.status.effective_name[s]);
                st.cfg_dirty = 1u;
                st.cfg_tries = 0u;
            } else if (st.apply_from_boot &&
                       (st.status.state[s] == AF_MODELS_NOT_READY ||
                        (st.status.state[s] == AF_MODELS_FAILED &&
                         (st.status.error[s] == AF_MODELS_ERR_NOT_READY ||
                          st.status.error[s] == AF_MODELS_ERR_LOCK ||
                          st.status.error[s] == AF_MODELS_ERR_BUSY))) &&
                       st.boot_restore_tries[s] < 5u) {
                ++st.boot_restore_tries[s];
                st.boot_restore_mask |= 1u << s;
                st.restore_due = st.now + AFM_REFRESH_MS;
            }
            st.apply_active = 0u;
            st.list_dirty_mask |= 1u << s;
        } else if (still_busy && st.apply_active) {
            st.list_dirty_mask |= 1u << st.apply_slot;
        }
    } else {
        st.poll_status_needed = 0u;
        st.apply_active = 0u;
    }
    if (st.svc && !st.sens_unsupported && !st.poll_status_needed) { st.phase = PH_SENS_GET; return; }
    advance_idle();
}

static void consume_sens(const FxServiceReply *r, int is_set) {
    if (is_set) st.sens_apply_again = 0u;
    if (r->result == FX_ARGUMENT || r->result == FX_CAPABILITY) {
        if (!st.sens_unsupported) {
            st.sens_unsupported = 1u;
            st.list_dirty_mask |= 1u << AFM_SENS_ROW;
        }
        if (is_set) st.sens_apply_active = 0u;
        advance_idle();
        return;
    }
    if (r->result == FX_OK && r->bytes == sizeof(AfModelsSensStatus)) {
        const AfModelsSensStatus old = st.sens_status;
        const uint32_t had = st.sens_status_valid;
        __builtin_memcpy(&st.sens_status, r->data, sizeof(st.sens_status));
        st.sens_status_valid = 1u;
        if (!had || old.requested != st.sens_status.requested ||
            old.applied != st.sens_status.applied || old.state != st.sens_status.state)
            st.list_dirty_mask |= 1u << AFM_SENS_ROW;
        if (is_set && !st.sens_from_boot) {
            st.saved_sens = st.sens_req;
            st.cfg_dirty = 1u;
            st.cfg_tries = 0u;
        }
    } else if (is_set) {
        st.list_dirty_mask |= 1u << AFM_SENS_ROW;
    }
    if (is_set) st.sens_apply_active = 0u;
    advance_idle();
}

static void consume_list_page(const FxServiceReply *r, int second_page) {
    if (r->result == FX_OK && r->bytes == sizeof(AfModelsListPage)) {
        AfModelsListPage page;
        __builtin_memcpy(&page, r->data, sizeof(page));
        const uint32_t s = st.list_slot;
        if (!second_page) st.slot_count[s] = 0u;
        for (uint32_t i = 0u; i < page.count && i < AF_MODELS_LIST_PAGE_MAX && st.slot_count[s] < AFM_MAX_PER_SLOT; ++i) {
            afm_cfg_copy(st.slot_files[s][st.slot_count[s]++], page.items[i].filename);
        }
        if (!second_page && page.total > AF_MODELS_LIST_PAGE_MAX && st.slot_count[s] < AFM_MAX_PER_SLOT) {
            st.phase = PH_LIST_SLOT2;
            return;
        }
    }
    st.list_dirty_mask |= 1u << st.list_slot;
    if (++st.list_slot < AF_MODELS_SLOTS) { st.phase = PH_LIST_SLOT; return; }
    st.scanned = 1u;
    st.phase = PH_STATUS;
}

static int consume(const FxServiceReply *r) {
    if (st.phase >= PH_CFG_BIND && st.phase <= PH_CFG_WR_CLOSE) { consume_cfg(r); return 1; }
    if (r->result == FX_BUSY && st.retries++ < 3u) return 1;
    st.retries = 0u;
    if (st.phase >= PH_SCAN && st.phase <= PH_SENS_GET && st.phase != PH_UPDATE_LIST && service_lost(r)) return 1;
    switch (st.phase) {
    case PH_OPEN_MENU:
        if (r->result != FX_OK || !r->value[0]) return 0;
        st.menu = r->value[0];
        st.reg_idx = 0u;
        st.phase = PH_REG_ROW;
        return 1;
    case PH_REG_ROW:
        if (r->result != FX_OK || !r->value[0] || r->value[0] > UINT32_MAX) return 0;
        st.handles[st.reg_idx++] = (uint32_t)r->value[0];
        if (st.reg_idx < AFM_TOTAL_ROWS) return 1;
        st.list_dirty_mask = (1u << AFM_TOTAL_ROWS) - 1u;
        st.phase = PH_CFG_BIND;
        return 1;
    case PH_OPEN_SVC:
        st.svc = (r->result == FX_OK && r->value[0]) ? r->value[0] : 0u;
        st.refresh_due = st.now + AFM_REFRESH_MS;
        if (st.svc) {
            st.phase = st.apply_active ? PH_APPLY :
                       st.sens_apply_active ? PH_SENS_SET :
                       st.scanned ? PH_STATUS : PH_SCAN;
        } else {
            if (st.apply_active) st.list_dirty_mask |= 1u << st.apply_slot;
            if (st.sens_apply_active) st.list_dirty_mask |= 1u << AFM_SENS_ROW;
            st.apply_active = st.apply_again = 0u;
            st.sens_apply_active = st.sens_apply_again = 0u;
            advance_idle();
        }
        return 1;
    case PH_CLOSE_SVC:
        st.svc = 0u;
        st.refresh_due = st.now + AFM_REFRESH_MS;
        if (st.apply_active || st.sens_apply_active) st.phase = PH_OPEN_SVC;
        else advance_idle();
        return 1;
    case PH_SCAN:
        if (r->result == FX_OK && r->bytes == sizeof(AfModelsScanSummary)) {
            AfModelsScanSummary sum;
            __builtin_memcpy(&sum, r->data, sizeof(sum));
            st.scan_skipped = sum.skipped;
        } else {
            st.scan_skipped = 0u;
        }
        st.list_slot = 0u;
        st.phase = PH_LIST_SLOT;
        return 1;
    case PH_LIST_SLOT:
        consume_list_page(r, 0);
        return 1;
    case PH_LIST_SLOT2:
        consume_list_page(r, 1);
        return 1;
    case PH_UPDATE_LIST:
        st.list_dirty_mask &= ~(1u << st.update_slot);
        advance_idle();
        return 1;
    case PH_APPLY:
        st.apply_again = 0u;
        if (st.apply_from_boot && (r->result == FX_STATE || r->result == FX_BUSY)) {
            /* The subject detection is not up yet: keep the saved choice and try again later. */
            st.boot_restore_mask |= 1u << st.apply_slot;
            st.restore_due = st.now + AFM_REFRESH_MS;
        }
        if (r->bytes == sizeof(AfModelsStatus)) {
            __builtin_memcpy(&st.status, r->data, sizeof(st.status));
            st.status_valid = 1u;
        }
        if (r->result == FX_OK && r->bytes == sizeof(AfModelsStatus)) {
            st.poll_status_needed = 1u;
            st.list_dirty_mask |= 1u << st.apply_slot;
        } else {
            st.apply_active = 0u;
            st.list_dirty_mask |= 1u << st.apply_slot;
        }
        advance_idle();
        return 1;
    case PH_STATUS:
        consume_status(r);
        return 1;
    case PH_SENS_SET:
        consume_sens(r, 1);
        return 1;
    case PH_SENS_GET:
        consume_sens(r, 0);
        return 1;
    case PH_POLL: {
        const uint32_t s = st.poll_slot;
        st.poll_slot = (st.poll_slot + 1u) % AFM_TOTAL_ROWS;
        if (r->result == FX_EMPTY) { advance_idle(); return 1; }
        if (r->result != FX_OK || r->bytes != sizeof(FxZ63Menu2Event)) { advance_idle(); return 1; }
        FxZ63Menu2Event ev;
        __builtin_memcpy(&ev, r->data, sizeof(ev));
        if (ev.handle != st.handles[s] || ev.event != 1u || ev.reserved) { advance_idle(); return 1; }
        if (s == AFM_SENS_ROW) {
            if (ev.value < AF_MODELS_SENS_COUNT) {
                st.sens_boot_pending = 0u;
                st.sens_apply_again = 0u;
                st.sens_req = ev.value;
                st.sens_from_boot = 0u;
                st.sens_apply_active = 1u;
                st.phase = st.svc ? PH_SENS_SET : PH_OPEN_SVC;
                return 1;
            }
            advance_idle();
            return 1;
        }
        const uint32_t n = st.slot_count[s];
        if (ev.value == 1u + n) {
            st.scanned = 0u;
            st.phase = st.svc ? PH_SCAN : PH_OPEN_SVC;
            return 1;
        }
        if (ev.value <= n) {
            st.boot_restore_mask &= ~(1u << s);
            st.apply_again = 0u;
            st.apply_slot = s;
            st.apply_force = (ev.value > 0u) ? 1u : 0u;
            st.apply_from_boot = 0u;
            if (ev.value == 0u) st.apply_name[0] = '\0';
            else afm_cfg_copy(st.apply_name, st.slot_files[s][ev.value - 1u]);
            st.apply_active = 1u;
            st.phase = st.svc ? PH_APPLY : PH_OPEN_SVC;
            return 1;
        }
        advance_idle();
        return 1;
    }
    default:
        return 0;
    }
}

static FxResult stop(const FxServiceModule *api) {
    st.stopping = 1u;
    st.client.pending = 0u;
    if (st.cfg_file && st.cfg) {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = st.cfg_file;
        st.cfg_file = 0u;
        return cfg_call(api, FX_FILE_CLOSE, &req, sizeof(req));
    }
    uint64_t h = st.svc ? st.svc : st.cfg ? st.cfg : st.menu;
    if (!h) return fx_sdk_submit(&st.client, api, FX_S_EVENT, 0, 0, 0u);
    if (st.svc) st.svc = 0u;
    else if (st.cfg) st.cfg = 0u;
    else st.menu = 0u;
    return fx_sdk_platform(&st.client, api, FX_BIND_CLOSE, h, 0u, 0u, 0, 0u);
}

int fenestra_module_entry(const FxModuleServices *base) {
    if (!base || base->abi != FX_ABI || base->bytes != sizeof(FxServiceModule)) return 1;
    const FxServiceModule *api = (const FxServiceModule *)base;
    if (!api->exchange || api->service_abi != FX_SERVICE_ABI || !api->owner || !api->generation) return 2;
    if (!st.owner) { st.owner = api->owner; st.generation = api->generation; }
    if (st.owner != api->owner || st.generation != api->generation) return 3;
    if (api->event == FX_EVENT_STOP || st.stopping) return stop(api) == FX_OK ? 0 : 4;
    st.now = api->time_ms;
    if (st.client.pending) {
        FxServiceReply reply;
        FxResult rc = fx_sdk_take(&st.client, api, &reply);
        if (rc == FX_BUSY) return 0;
        if (rc != FX_OK || !consume(&reply)) return 5;
    }
    return submit(api) == FX_OK ? 0 : 6;
}
