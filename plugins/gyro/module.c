/* Nikon Z50II Gyroflow gyroscope plugin (gyro.wlm).
 * Binds Slot 23 camera.motion.gyro v1, z63.menu v2 list control, and card.files v1.
 *
 * Modes: Off / Embed in .MOV/.MP4 (GyroflowProtobuf v1) / Sidecar .gcsv / Both.
 * Supports 8 IMU axis orientation presets (XYZ..yxZ) and live status display.
 * Confirmed (mode, orientation) persists to FENESTRA\GYRO.CFG (32-byte CRC-32). */
#include "fenestra_sdk.h"
#include "port_menu.h"
#include "port_gyro.h"
#include "../../common/cfg.h"
#include <stddef.h>
#include <stdint.h>

#define GY_ITEMS        6u
#define GY_ITEM_OFF     0u
#define GY_ITEM_EMBED   1u
#define GY_ITEM_GCSV    2u
#define GY_ITEM_BOTH    3u
#define GY_ITEM_ORIENT  4u
#define GY_ITEM_STATUS  5u
#define GY_CFG_NAME     "GYRO.CFG"

_Static_assert(GY_ITEMS <= FX_Z63_MENU2_LIST_CHUNK, "gyro list fits one chunk");

enum Phase {
    PH_MENU = 0u,
    PH_REGISTER,
    PH_UPDATE,
    PH_POLL,
    PH_UNLOAD_SELF,
    PH_SRV_OPEN,
    PH_SRV_CONFIG,
    PH_SRV_QUERY,
    PH_SRV_CLEAR,
    PH_SRV_CLOSE,
    PH_CFG_BIND,
    PH_CFG_RD_OPEN,
    PH_CFG_RD_READ,
    PH_CFG_RD_CLOSE,
    PH_CFG_WR_OPEN,
    PH_CFG_WRITE,
    PH_CFG_WR_CLOSE
};

static struct {
    FxSdkClient client;
    enum Phase phase;
    uint64_t menu, service, cfg, cfg_file;
    uint32_t owner, generation, row, retries, stopping, failed;
    uint32_t mode, orient, want_mode, want_orient;
    uint32_t cfg_dirty, cfg_tries, cfg_failed, restoring, self_unload;
    FxZ502GyroStatus status;
} st;

static const char k_row_id[] = "z502_gyro";
static const uint16_t k_title_zh[FX_Z63_MENU2_TEXT_UTF16] = u"防震记录 Gyro";
static const uint16_t k_title_en[FX_Z63_MENU2_TEXT_UTF16] = u"Gyroflow gyro";
static const uint16_t k_help_zh[FX_Z63_MENU2_HELP_UTF16] = u"嵌入200Hz动态数据供Gyroflow";
static const uint16_t k_help_en[FX_Z63_MENU2_HELP_UTF16] = u"Embed 200Hz gyro into MOV/MP4";

static const uint16_t k_mode_labels[4][FX_Z63_MENU2_LIST_LABEL_UTF16 - 2u] = {
    [FX_Z502_GYRO_OFF]   = u"关闭",
    [FX_Z502_GYRO_EMBED] = u"内嵌视频 (.MOV)",
    [FX_Z502_GYRO_GCSV]  = u"独立文件 (.gcsv)",
    [FX_Z502_GYRO_BOTH]  = u"双份记录 (.MOV+.gcsv)",
};
static const uint16_t k_off_failed[FX_Z63_MENU2_LIST_LABEL_UTF16 - 2u] = u"关闭 (重试)";
static const char k_orient_names[FX_Z502_GYRO_ORIENT_COUNT][4] = {
    "XYZ", "xYZ", "XyZ", "XYz", "YxZ", "yXZ", "YXz", "yxZ"
};

static void copy_mem(void *dst, const void *src, size_t n) {
    uint8_t *d = dst;
    const uint8_t *s = src;
    for (size_t i = 0u; i < n; ++i) d[i] = s[i];
}

static uint32_t put_u16_str(uint16_t *dst, uint32_t pos, uint32_t cap, const uint16_t *src) {
    while (pos + 1u < cap && *src) dst[pos++] = *src++;
    return pos;
}

static uint32_t put_ascii(uint16_t *dst, uint32_t pos, uint32_t cap, const char *src) {
    while (pos + 1u < cap && *src) dst[pos++] = (uint16_t)(uint8_t)*src++;
    return pos;
}

static uint32_t put_u32(uint16_t *dst, uint32_t pos, uint32_t cap, uint32_t v) {
    char tmp[12];
    uint32_t n = 0u;
    if (!v) { if (pos + 1u < cap) dst[pos++] = (uint16_t)'0'; return pos; }
    while (v && n < 12u) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n && pos + 1u < cap) dst[pos++] = (uint16_t)tmp[--n];
    return pos;
}

static FxResult menu_call(const FxServiceModule *api, uint32_t cmd,
                          const void *data, uint32_t bytes) {
    return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.menu,
                           (FX_Z63_MENU2_VERSION << 8) | cmd, 0u, data, bytes);
}

static FxResult cfg_call(const FxServiceModule *api, uint32_t cmd,
                         const void *data, uint32_t bytes) {
    return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.cfg, cmd, 0u, data, bytes);
}

static FxResult submit_list_update(const FxServiceModule *api) {
    FxZ63Menu2ListChunk chunk = {0};
    chunk.handle = st.row;
    chunk.count = chunk.total = GY_ITEMS;
    chunk.selected = st.mode;
    for (uint32_t i = 0u; i < 4u; ++i) {
        chunk.labels[i][0] = i == st.mode ? (uint16_t)'*' : (uint16_t)' ';
        chunk.labels[i][1] = (uint16_t)' ';
        if (i == 0u && st.failed)
            copy_mem(chunk.labels[i] + 2u, k_off_failed, sizeof(k_off_failed));
        else
            copy_mem(chunk.labels[i] + 2u, k_mode_labels[i], sizeof(k_mode_labels[i]));
    }
    uint32_t p = put_u16_str(chunk.labels[GY_ITEM_ORIENT], 0u, FX_Z63_MENU2_LIST_LABEL_UTF16, u"  方向: ");
    (void)put_ascii(chunk.labels[GY_ITEM_ORIENT], p, FX_Z63_MENU2_LIST_LABEL_UTF16,
                    k_orient_names[st.orient < FX_Z502_GYRO_ORIENT_COUNT ? st.orient : 0u]);

    p = put_u16_str(chunk.labels[GY_ITEM_STATUS], 0u, FX_Z63_MENU2_LIST_LABEL_UTF16, u"  状态: ");
    if (st.service && !st.status.chip_ok) {
        (void)put_u16_str(chunk.labels[GY_ITEM_STATUS], p, FX_Z63_MENU2_LIST_LABEL_UTF16, u"无传感器");
    } else if (st.status.state == FX_Z502_GYRO_ST_RECORDING) {
        (void)put_u16_str(chunk.labels[GY_ITEM_STATUS], p, FX_Z63_MENU2_LIST_LABEL_UTF16, u"记录中");
    } else if (st.status.state == FX_Z502_GYRO_ST_EMBEDDING) {
        (void)put_u16_str(chunk.labels[GY_ITEM_STATUS], p, FX_Z63_MENU2_LIST_LABEL_UTF16, u"嵌入中");
    } else if (st.status.clips_embedded > 0u) {
        p = put_u16_str(chunk.labels[GY_ITEM_STATUS], p, FX_Z63_MENU2_LIST_LABEL_UTF16, u"已嵌");
        p = put_u32(chunk.labels[GY_ITEM_STATUS], p, FX_Z63_MENU2_LIST_LABEL_UTF16, st.status.clips_embedded);
        p = put_u16_str(chunk.labels[GY_ITEM_STATUS], p, FX_Z63_MENU2_LIST_LABEL_UTF16, u"段");
        if (st.status.dropped) {
            p = put_u16_str(chunk.labels[GY_ITEM_STATUS], p, FX_Z63_MENU2_LIST_LABEL_UTF16, u" 丢");
            (void)put_u32(chunk.labels[GY_ITEM_STATUS], p, FX_Z63_MENU2_LIST_LABEL_UTF16, st.status.dropped);
        }
    } else {
        (void)put_u16_str(chunk.labels[GY_ITEM_STATUS], p, FX_Z63_MENU2_LIST_LABEL_UTF16,
                          st.mode ? u"待机" : u"已关闭");
    }
    return menu_call(api, FX_Z63_MENU2_LIST_SET, &chunk, (uint32_t)sizeof(chunk));
}

static void cfg_open_req(FxFileRequest *req, uint32_t mode) {
    z502_cfg_zero(req, sizeof(*req));
    req->mode = mode;
    z502_cfg_name(req, GY_CFG_NAME);
}

static void finish_cfg_read(void) {
    st.cfg_file = 0u;
    if (st.want_mode != FX_Z502_GYRO_OFF) {
        st.restoring = 1u;
        st.phase = PH_SRV_OPEN;
    } else {
        st.mode = FX_Z502_GYRO_OFF;
        st.orient = st.want_orient;
        st.phase = PH_UPDATE;
    }
}

static void finish_cfg_write(int ok) {
    st.cfg_file = 0u;
    if (ok) { st.cfg_dirty = 0u; st.cfg_tries = 0u; st.cfg_failed = 0u; }
    else if (++st.cfg_tries >= 3u) { st.cfg_dirty = 0u; st.cfg_failed = 1u; }
    st.phase = PH_UPDATE;
}

static void rollback(void) {
    st.failed = 1u;
    st.restoring = 0u;
    st.mode = FX_Z502_GYRO_OFF;
    st.want_mode = FX_Z502_GYRO_OFF;
    st.want_orient = st.orient;
    st.status.state = FX_Z502_GYRO_ST_IDLE;
    st.cfg_dirty = 0u;
    st.phase = st.service ? PH_SRV_CLOSE : PH_UPDATE;
}

static FxResult submit(const FxServiceModule *api) {
    switch (st.phase) {
    case PH_MENU:
        return fx_sdk_open(&st.client, api, FX_Z63_MENU_BINDING, FX_Z63_MENU_VERSION);
    case PH_REGISTER: {
        FxZ63Menu2Row row = {0};
        row.size = sizeof(row);
        row.version = FX_Z63_MENU2_VERSION;
        row.place = FX_Z63_MENU_PLACE_CAT_VIDEO;
        row.control = FX_Z63_MENU2_CONTROL_LIST;
        row.order = 26u;
        row.visible = row.enabled = 1u;
        copy_mem(row.id, k_row_id, sizeof(k_row_id));
        copy_mem(row.title_zh, k_title_zh, sizeof(k_title_zh));
        copy_mem(row.title_en, k_title_en, sizeof(k_title_en));
        copy_mem(row.help_zh, k_help_zh, sizeof(k_help_zh));
        copy_mem(row.help_en, k_help_en, sizeof(k_help_en));
        return menu_call(api, FX_Z63_MENU2_REGISTER, &row, (uint32_t)sizeof(row));
    }
    case PH_UPDATE:
        return submit_list_update(api);
    case PH_POLL: {
        FxZ63MenuHandle h = {st.row, 0u};
        return menu_call(api, FX_Z63_MENU2_EVENT, &h, (uint32_t)sizeof(h));
    }
    case PH_SRV_OPEN:
        return fx_sdk_open(&st.client, api, FX_Z502_GYRO_BINDING, FX_Z502_GYRO_VERSION);
    case PH_SRV_CONFIG: {
        FxZ502GyroConfig cfg = {st.want_mode, st.want_orient, {0u, 0u}};
        return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.service,
                               FX_Z502_GYRO_OP_CONFIG_SET, 0u, &cfg, (uint32_t)sizeof(cfg));
    }
    case PH_SRV_QUERY:
        return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.service,
                               FX_Z502_GYRO_OP_QUERY, 0u, 0, 0u);
    case PH_SRV_CLEAR:
        return fx_sdk_platform(&st.client, api, FX_BIND_CALL, st.service,
                               FX_Z502_GYRO_OP_CLEAR, 0u, 0, 0u);
    case PH_SRV_CLOSE:
        return fx_sdk_platform(&st.client, api, FX_BIND_CLOSE, st.service, 0u, 0u, 0, 0u);
    case PH_UNLOAD_SELF:
        return menu_call(api, FX_Z63_MENU2_UNLOAD_SELF, 0, 0u);
    case PH_CFG_BIND:
        return fx_sdk_open(&st.client, api, Z502_CFG_BINDING, Z502_CFG_VERSION);
    case PH_CFG_RD_OPEN: {
        FxFileRequest req;
        cfg_open_req(&req, FX_FILE_READ_ONLY);
        return cfg_call(api, FX_FILE_OPEN, &req, (uint32_t)sizeof(req));
    }
    case PH_CFG_RD_READ: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = st.cfg_file;
        req.bytes = Z502_CFG_BYTES;
        return cfg_call(api, FX_FILE_READ, &req, (uint32_t)sizeof(req));
    }
    case PH_CFG_RD_CLOSE: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = st.cfg_file;
        return cfg_call(api, FX_FILE_CLOSE, &req, (uint32_t)sizeof(req));
    }
    case PH_CFG_WR_OPEN: {
        FxFileRequest req;
        cfg_open_req(&req, FX_FILE_WRITE_TRUNCATE);
        return cfg_call(api, FX_FILE_OPEN, &req, (uint32_t)sizeof(req));
    }
    case PH_CFG_WRITE: {
        Z502CfgWrite w;
        z502_cfg_zero(&w, sizeof(w));
        w.req.handle = st.cfg_file;
        w.req.bytes = Z502_CFG_BYTES;
        z502_cfg_encode(w.record, GY_CFG_NAME, st.mode, st.orient, 0u);
        return cfg_call(api, FX_FILE_WRITE, &w, (uint32_t)sizeof(w));
    }
    case PH_CFG_WR_CLOSE: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof(req));
        req.handle = st.cfg_file;
        return cfg_call(api, FX_FILE_CLOSE, &req, (uint32_t)sizeof(req));
    }
    default:
        return FX_ARGUMENT;
    }
}

static void start_cfg_write(void) {
    st.cfg_tries = 0u;
    st.cfg_failed = 0u;
    st.cfg_dirty = 1u;
    st.phase = st.cfg ? PH_CFG_WR_OPEN : PH_UPDATE;
}

static int handle_menu_event(const FxServiceReply *reply) {
    FxZ63Menu2Event ev;
    if (reply->bytes != sizeof(ev)) return 0;
    copy_mem(&ev, reply->data, sizeof(ev));
    if (ev.handle != st.row || ev.reserved || ev.event != 1u || ev.value >= GY_ITEMS) {
        if (st.cfg_dirty && st.cfg) { st.phase = PH_CFG_WR_OPEN; return 1; }
        st.phase = PH_POLL;
        return 1;
    }
    uint32_t item = ev.value;
    st.failed = 0u;
    if (item <= GY_ITEM_BOTH) {
        st.want_mode = item;
        st.want_orient = st.orient;
        if (item == FX_Z502_GYRO_OFF) {
            st.mode = FX_Z502_GYRO_OFF;
            st.status.state = FX_Z502_GYRO_ST_IDLE;
            st.self_unload = 1u;
            start_cfg_write();
            if (st.service) st.phase = PH_SRV_CLEAR;
        } else {
            st.self_unload = 0u;
            st.phase = st.service ? PH_SRV_CONFIG : PH_SRV_OPEN;
        }
        return 1;
    }
    if (item == GY_ITEM_ORIENT) {
        st.self_unload = 0u;
        st.want_orient = (st.orient + 1u) % FX_Z502_GYRO_ORIENT_COUNT;
        st.want_mode = st.mode;
        if (st.service && st.mode != FX_Z502_GYRO_OFF) {
            st.phase = PH_SRV_CONFIG;
        } else {
            st.orient = st.want_orient;
            start_cfg_write();
        }
        return 1;
    }
    if (item == GY_ITEM_STATUS) {
        st.phase = st.service ? PH_SRV_QUERY : PH_UPDATE;
        return 1;
    }
    st.phase = PH_POLL;
    return 1;
}

static int consume_cfg(const FxServiceReply *reply) {
    if (st.phase == PH_CFG_BIND) {
        if (reply->result != FX_OK || !reply->value[0]) { st.cfg = 0u; finish_cfg_read(); return 1; }
        st.cfg = reply->value[0];
        st.phase = PH_CFG_RD_OPEN;
        return 1;
    }
    if (st.phase == PH_CFG_RD_OPEN) {
        if (reply->result == FX_OK && reply->value[0]) {
            st.cfg_tries = 0u;
            st.cfg_file = reply->value[0];
            st.phase = PH_CFG_RD_READ;
        } else if (reply->result != FX_EMPTY && st.cfg_tries < 4u) {
            ++st.cfg_tries;
        } else {
            st.cfg_tries = 0u;
            finish_cfg_read();
        }
        return 1;
    }
    if (st.phase == PH_CFG_RD_READ) {
        uint32_t vals[3];
        if (reply->result == FX_OK && z502_cfg_decode(reply->data, reply->bytes, GY_CFG_NAME, vals) &&
            vals[0] <= FX_Z502_GYRO_BOTH && vals[1] < FX_Z502_GYRO_ORIENT_COUNT) {
            st.want_mode = vals[0];
            st.want_orient = vals[1];
        } else {
            st.want_mode = FX_Z502_GYRO_OFF;
            st.want_orient = FX_Z502_GYRO_ORIENT_XYZ;
        }
        st.phase = PH_CFG_RD_CLOSE;
        return 1;
    }
    if (st.phase == PH_CFG_RD_CLOSE) { finish_cfg_read(); return 1; }
    if (st.phase == PH_CFG_WR_OPEN) {
        if (reply->result != FX_OK || !reply->value[0]) { finish_cfg_write(0); return 1; }
        st.cfg_file = reply->value[0];
        st.phase = PH_CFG_WRITE;
        return 1;
    }
    if (st.phase == PH_CFG_WRITE) {
        st.cfg_failed = (reply->result != FX_OK || reply->value[0] != Z502_CFG_BYTES);
        st.phase = PH_CFG_WR_CLOSE;
        return 1;
    }
    if (st.phase == PH_CFG_WR_CLOSE) {
        finish_cfg_write(reply->result == FX_OK && !st.cfg_failed);
        return 1;
    }
    return 0;
}

static int consume(const FxServiceReply *reply) {
    if (reply->result == FX_BUSY && st.retries++ < 3u) return 1;
    st.retries = 0u;
    if (st.phase >= PH_CFG_BIND) return consume_cfg(reply);
    if (st.phase == PH_UNLOAD_SELF) {
        st.phase = PH_POLL;
        return 1;
    }
    if (st.phase == PH_POLL && reply->result == FX_EMPTY) {
        if (st.cfg_dirty && st.cfg && st.cfg_tries < 3u) {
            st.cfg_failed = 0u;
            st.phase = PH_CFG_WR_OPEN;
        } else if (st.self_unload && st.mode == FX_Z502_GYRO_OFF && !st.service) {
            st.self_unload = 0u;
            st.phase = PH_UNLOAD_SELF;
        }
        return 1;
    }
    if (reply->result != FX_OK) {
        if (st.phase == PH_SRV_QUERY) {
            if (reply->result == FX_STALE || reply->result == FX_INTERRUPTED) rollback();
            else st.phase = PH_UPDATE;
            return 1;
        }
        if (st.phase == PH_SRV_OPEN || st.phase == PH_SRV_CONFIG) {
            rollback();
            return 1;
        }
        if (st.phase == PH_SRV_CLEAR) { st.phase = PH_SRV_CLOSE; return 1; }
        if (st.phase == PH_SRV_CLOSE) { st.service = 0u; st.phase = PH_UPDATE; return 1; }
        return 0;
    }
    switch (st.phase) {
    case PH_MENU:
        if (!reply->value[0]) return 0;
        st.menu = reply->value[0];
        st.phase = PH_REGISTER;
        return 1;
    case PH_REGISTER:
        if (!reply->value[0] || reply->value[0] > UINT32_MAX) return 0;
        st.row = (uint32_t)reply->value[0];
        st.phase = PH_CFG_BIND;
        return 1;
    case PH_UPDATE:
        st.phase = PH_POLL;
        return 1;
    case PH_POLL:
        return handle_menu_event(reply);
    case PH_SRV_OPEN:
        if (!reply->value[0]) { rollback(); return 1; }
        st.service = reply->value[0];
        st.phase = PH_SRV_CONFIG;
        return 1;
    case PH_SRV_CONFIG: {
        FxZ502GyroStatus status;
        if (reply->bytes != sizeof(status)) { rollback(); return 1; }
        copy_mem(&status, reply->data, sizeof(status));
        if (!status.ready || status.mode != st.want_mode || status.orientation != st.want_orient) {
            rollback();
            return 1;
        }
        st.status = status;
        st.mode = status.mode;
        st.orient = status.orientation;
        int was_restore = (st.restoring != 0u);
        st.restoring = 0u;
        if (was_restore) st.phase = PH_UPDATE;
        else start_cfg_write();
        return 1;
    }
    case PH_SRV_QUERY: {
        FxZ502GyroStatus status;
        if (reply->bytes == sizeof(status)) {
            copy_mem(&status, reply->data, sizeof(status));
            st.status = status;
        }
        st.phase = PH_UPDATE;
        return 1;
    }
    case PH_SRV_CLEAR:
        st.mode = FX_Z502_GYRO_OFF;
        st.status.state = FX_Z502_GYRO_ST_IDLE;
        st.phase = PH_SRV_CLOSE;
        return 1;
    case PH_SRV_CLOSE:
        st.service = 0u;
        if (st.cfg_dirty && st.cfg) st.phase = PH_CFG_WR_OPEN;
        else st.phase = PH_UPDATE;
        return 1;
    default:
        return 0;
    }
}

static FxResult stop(const FxServiceModule *api) {
    st.stopping = 1u;
    st.client.pending = 0u;
    uint64_t handle = 0u;
    if (st.service) { handle = st.service; st.service = 0u; }
    else if (st.cfg) { handle = st.cfg; st.cfg = 0u; st.cfg_file = 0u; }
    else if (st.menu) { handle = st.menu; st.menu = 0u; }
    if (!handle) return fx_sdk_submit(&st.client, api, FX_S_EVENT, 0u, 0u, 0u);
    return fx_sdk_platform(&st.client, api, FX_BIND_CLOSE, handle, 0u, 0u, 0, 0u);
}

int fenestra_module_entry(const FxModuleServices *base) {
    if (!base || base->bytes != sizeof(FxServiceModule) || base->abi != FX_ABI) return 1;
    const FxServiceModule *api = (const FxServiceModule *)base;
    if (!api->exchange || api->service_abi != FX_SERVICE_ABI || !api->owner || !api->generation)
        return 2;
    if (!st.owner) { st.owner = api->owner; st.generation = api->generation; }
    if (api->owner != st.owner || api->generation != st.generation) return 3;
    if (api->event == FX_EVENT_STOP || st.stopping) return stop(api) == FX_OK ? 0 : 4;
    if (st.client.pending) {
        FxServiceReply reply;
        FxResult rc = fx_sdk_take(&st.client, api, &reply);
        if (rc == FX_BUSY) return 0;
        if (rc != FX_OK || !consume(&reply)) return 5;
    }
    return submit(api) == FX_OK ? 0 : 6;
}
