/* The command array must outlive the entry that submits its address.
 *
 * The On/Off choice is saved in <boot>:\FENESTRA\HUDDEMO.CFG through card.files
 * and restored at boot; an unavailable binding or invalid file means Off. */
#include "../../common/plugin.h"
#include "port_scene_view.h"

#define HUD_CFG_NAME "HUDDEMO.CFG"

enum Phase {
    MENU, REGISTER, POLL, UNLOAD_SELF, OPEN, VIEW, DRAW, HIDE, CLOSE, UPDATE,
    CFG_BIND, CFG_RD_OPEN, CFG_RD_READ, CFG_RD_CLOSE,
    CFG_WR_OPEN, CFG_WRITE, CFG_WR_CLOSE
};
static FxSdkClient client;
static enum Phase phase;
static uint64_t menu, scene, cfg;
static uint32_t row, owner, generation, stopping, retries, painted, want_on, self_unload;
static uint64_t cfg_file;
static uint32_t cfg_dirty, cfg_tries, cfg_failed;
static volatile FxSceneView view; /* Last complete reply for debugger inspection. */
static FxSceneCommand boxes[8];

static FxResult cfg_call(const FxServiceModule *api, uint32_t command,
                         const void *data, uint32_t bytes)
{
    return fx_sdk_platform(&client, api, FX_BIND_CALL, cfg, command, 0, data, bytes);
}

static int layout(const FxServiceReply *reply)
{
    FxSceneView v;
    if (fx_sdk_scene_take_view(reply, &v) != FX_OK || !v.width || !v.height ||
        v.width > FX_SCENE_EXTENT || v.height > FX_SCENE_EXTENT) return 0;
    int same = painted && v.width == view.width && v.height == view.height &&
               v.x == view.x && v.y == view.y && v.w == view.w && v.h == view.h;
    view = v;
    if (!(v.flags & FX_SCENE_VIEW_LIVE)) {
        painted = 0;
        phase = POLL;
        return 1;
    }
    if (v.w < 128 || v.h < 128 || v.x + v.w > v.width || v.y + v.h > v.height) return 0;
    if (same) { phase = POLL; return 1; }

    /* Inset frame, high-contrast reticle and amber status swatch. */
    uint16_t x = (uint16_t)(v.x + v.w / 10), y = (uint16_t)(v.y + v.h / 10);
    uint16_t w = (uint16_t)(v.w - 2 * (v.w / 10)), h = (uint16_t)(v.h - 2 * (v.h / 10));
    uint16_t cx = (uint16_t)(v.x + v.w / 2), cy = (uint16_t)(v.y + v.h / 2);
    boxes[0] = (FxSceneCommand){.kind = FX_SCENE_CLEAR, .scale = FX_SCENE_CLEAR_TRANSPARENT};
    boxes[1] = fx_scene_rectangle(x, y, w, 3, 0x52ffde);
    boxes[2] = fx_scene_rectangle(x, (uint16_t)(y + h - 3), w, 3, 0x52ffde);
    boxes[3] = fx_scene_rectangle(x, y, 4, h, 0x52ffde);
    boxes[4] = fx_scene_rectangle((uint16_t)(x + w - 4), y, 4, h, 0x52ffde);
    boxes[5] = fx_scene_rectangle(cx - 32, cy - 2, 64, 4, 0xffffff);
    boxes[6] = fx_scene_rectangle(cx - 2, cy - 32, 4, 64, 0xffffff);
    boxes[7] = fx_scene_rectangle((uint16_t)(x + w - 48), y + 12, 36, 14, 0xffb02e);
    phase = DRAW;
    return 1;
}

static void mark_dirty(void)
{
    cfg_dirty = cfg ? 1u : 0u;
    cfg_tries = 0u;
}

/* Reading the saved choice finished: apply On or settle on Off. */
static void restore_done(void)
{
    if (want_on) phase = scene ? UPDATE : OPEN;
    else phase = POLL;
}

static int consume(const FxServiceReply *r)
{
    if (r->result == FX_BUSY && retries++ < 3u) return 1;
    retries = 0;
    if (phase == CFG_BIND) {
        if (r->result == FX_OK && r->value[0]) {
            cfg = r->value[0];
            phase = CFG_RD_OPEN;
        } else {
            cfg = 0;
            want_on = 0;
            restore_done();
        }
        return 1;
    }
    if (phase == CFG_RD_OPEN) {
        if (r->result == FX_OK && r->value[0]) {
            cfg_file = r->value[0];
            cfg_tries = 0u;
            phase = CFG_RD_READ;
        } else if (r->result != FX_EMPTY && ++cfg_tries < 4u) {
            phase = CFG_RD_OPEN;
        } else {
            cfg_tries = 0u;
            want_on = 0;
            restore_done(); /* absent or unreadable: keep the default */
        }
        return 1;
    }
    if (phase == CFG_RD_READ) {
        uint32_t v[3] = {0u, 0u, 0u};
        if (r->result == FX_OK && r->bytes <= FX_SERVICE_BYTES &&
            z502_cfg_decode(r->data, r->bytes, HUD_CFG_NAME, v) && v[0] <= 1u)
            want_on = v[0];
        phase = CFG_RD_CLOSE;
        return 1;
    }
    if (phase == CFG_RD_CLOSE) {
        /* The value was already copied or rejected; read-only close failure
         * must not suppress the menu. */
        cfg_file = 0;
        restore_done();
        return 1;
    }
    if (phase == CFG_WR_OPEN) {
        if (r->result == FX_OK && r->value[0]) {
            cfg_file = r->value[0];
            phase = CFG_WRITE;
        } else {
            if (++cfg_tries >= 3u) { cfg_dirty = 0; cfg_tries = 0; }
            phase = POLL;
        }
        return 1;
    }
    if (phase == CFG_WRITE) {
        cfg_failed = (r->result != FX_OK || r->value[0] != Z502_CFG_BYTES) ? 1u : 0u;
        phase = CFG_WR_CLOSE;
        return 1;
    }
    if (phase == CFG_WR_CLOSE) {
        cfg_file = 0;
        if (cfg_failed || r->result != FX_OK) {
            cfg_failed = 0;
            if (++cfg_tries >= 3u) { cfg_dirty = 0; cfg_tries = 0; }
        } else {
            cfg_dirty = 0;
            cfg_tries = 0;
        }
        phase = POLL;
        return 1;
    }
    if (phase == UNLOAD_SELF) {
        phase = POLL;
        return 1;
    }
    if (phase == POLL && r->result == FX_EMPTY) {
        if (cfg_dirty && cfg && cfg_tries < 3u) {
            cfg_failed = 0;
            phase = CFG_WR_OPEN;
            return 1;
        }
        if (self_unload && !want_on && !scene) {
            self_unload = 0;
            phase = UNLOAD_SELF;
            return 1;
        }
        phase = scene ? VIEW : POLL;
        return 1;
    }
    if (phase == DRAW && r->result == FX_STATE) { painted = 0; phase = POLL; return 1; }
    if (r->result != FX_OK) {
        /* A service/layout refusal is not a saved choice. Clear only the
         * pending write; an explicit Off still reaches CLOSE/HIDE below. */
        if (phase == OPEN) { want_on = 0; cfg_dirty = 0; cfg_tries = 0; phase = UPDATE; }
        else if (phase == DRAW || phase == VIEW) {
            want_on = 0; cfg_dirty = 0; cfg_tries = 0; phase = CLOSE;
        }
        else if (phase == HIDE) phase = CLOSE;
        else return 0;
        return 1;
    }
    switch (phase) {
    case MENU: menu = r->value[0]; phase = REGISTER; return menu != 0;
    case REGISTER:
        row = (uint32_t)r->value[0];
        phase = CFG_BIND;
        return row != 0 && row == r->value[0];
    case POLL: {
        FxZ63Menu2Event event;
        if (r->bytes != sizeof event) return 0;
        copy_bytes(&event, r->data, sizeof event);
        if (event.handle != row || event.reserved || event.event != 1 || event.value > 1) return 0;
        want_on = event.value ? 1u : 0u;
        self_unload = event.value ? 0u : 1u;
        mark_dirty();
        if (event.value) phase = scene ? UPDATE : OPEN;
        else phase = scene ? HIDE : UPDATE;
        break;
    }
    case OPEN: scene = r->value[0]; painted = 0; phase = UPDATE; return scene != 0;
    case VIEW: if (!layout(r)) {
        want_on = 0; cfg_dirty = 0; cfg_tries = 0; phase = CLOSE;
    } break;
    case DRAW: painted = 1; phase = POLL; break;
    case HIDE: phase = CLOSE; break;
    case CLOSE: scene = 0; painted = 0; phase = UPDATE; break;
    case UPDATE: phase = POLL; break;
    default: return 0;
    }
    return 1;
}

static FxResult send_request(const FxServiceModule *api)
{
    const uint32_t version = FX_Z63_MENU2_VERSION << 8;
    switch (phase) {
    case MENU: return fx_sdk_open(&client, api, FX_Z63_MENU_BINDING, FX_Z63_MENU_VERSION);
    case REGISTER: {
        FxZ63Menu2Row item = {
            .size = sizeof item, .version = FX_Z63_MENU2_VERSION,
            .id = "z502_huddemo", .place = FX_Z63_MENU_PLACE_CAT_ASSIST, .order = 20,
            .control = FX_Z63_MENU2_CONTROL_CHOICE, .visible = 1, .enabled = 1,
            .title_zh = u"取景 HUD 叠加", .title_en = u"HUD demo",
            .help_zh = u"取景画面叠加显示自定义信息", .help_en = u"Frame and crosshair; saved on card",
            .option_count = 2, .options = {u"关闭", u"开启"}
        };
        return fx_sdk_platform(&client, api, FX_BIND_CALL, menu, version | FX_Z63_MENU2_REGISTER, 0, &item, sizeof item);
    }
    case POLL: {
        FxZ63MenuHandle handle = {row, 0};
        return fx_sdk_platform(&client, api, FX_BIND_CALL, menu, version | FX_Z63_MENU2_EVENT, 0, &handle, sizeof handle);
    }
    case UNLOAD_SELF:
        return fx_sdk_platform(&client, api, FX_BIND_CALL, menu, version | FX_Z63_MENU2_UNLOAD_SELF, 0, 0, 0);
    case UPDATE: {
        FxZ63Menu2Update update = {.handle = row, .visible = 1, .enabled = 1, .value = want_on,
                                   .options = {u"关闭", u"开启"}};
        return fx_sdk_platform(&client, api, FX_BIND_CALL, menu, version | FX_Z63_MENU2_UPDATE, 0, &update, sizeof update);
    }
    case OPEN: return fx_sdk_open(&client, api, "camera.display.scene", 1);
    case VIEW: return fx_sdk_scene_view(&client, api, scene);
    case DRAW: return fx_sdk_scene_submit_global(&client, api, scene, view.width, view.height, boxes, 8);
    case HIDE: return fx_sdk_platform(&client, api, FX_BIND_CALL, scene, FX_SCENE_HIDE, 0, 0, 0);
    case CLOSE: return fx_sdk_platform(&client, api, FX_BIND_CLOSE, scene, 0, 0, 0, 0);
    case CFG_BIND: return fx_sdk_open(&client, api, Z502_CFG_BINDING, Z502_CFG_VERSION);
    case CFG_RD_OPEN: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof req);
        req.mode = FX_FILE_READ_ONLY;
        z502_cfg_name(&req, HUD_CFG_NAME);
        return cfg_call(api, FX_FILE_OPEN, &req, sizeof req);
    }
    case CFG_RD_READ: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof req);
        req.handle = cfg_file;
        req.bytes = Z502_CFG_BYTES;
        return cfg_call(api, FX_FILE_READ, &req, sizeof req);
    }
    case CFG_RD_CLOSE: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof req);
        req.handle = cfg_file;
        return cfg_call(api, FX_FILE_CLOSE, &req, sizeof req);
    }
    case CFG_WR_OPEN: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof req);
        req.mode = FX_FILE_WRITE_TRUNCATE;
        z502_cfg_name(&req, HUD_CFG_NAME);
        return cfg_call(api, FX_FILE_OPEN, &req, sizeof req);
    }
    case CFG_WRITE: {
        Z502CfgWrite w;
        z502_cfg_zero(&w, sizeof w);
        w.req.handle = cfg_file;
        w.req.bytes = Z502_CFG_BYTES;
        z502_cfg_encode(w.record, HUD_CFG_NAME, want_on, 0u, 0u);
        return cfg_call(api, FX_FILE_WRITE, &w, sizeof w);
    }
    case CFG_WR_CLOSE: {
        FxFileRequest req;
        z502_cfg_zero(&req, sizeof req);
        req.handle = cfg_file;
        return cfg_call(api, FX_FILE_CLOSE, &req, sizeof req);
    }
    }
    return FX_STATE;
}

int fenestra_module_entry(const FxModuleServices *base)
{
    if (!base || base->bytes != sizeof(FxServiceModule) || base->abi != FX_ABI) return 1;
    const FxServiceModule *api = (const FxServiceModule *)base;
    if (!api->exchange || api->service_abi != FX_SERVICE_ABI || !api->owner || !api->generation) return 2;
    if (!owner) { owner = api->owner; generation = api->generation; }
    if (api->owner != owner || api->generation != generation) return 3;
    if (api->event == FX_EVENT_STOP || stopping) {
        stopping = 1;
        client.pending = 0;
        uint64_t token = scene ? scene : (cfg ? cfg : menu);
        if (!token) return fx_sdk_submit(&client, api, FX_S_EVENT, 0, 0, 0) != FX_OK;
        if (scene) scene = 0;
        else if (cfg) { cfg = 0; cfg_file = 0; }
        else menu = 0;
        return fx_sdk_platform(&client, api, FX_BIND_CLOSE, token, 0, 0, 0, 0) != FX_OK;
    }
    if (client.pending) {
        FxServiceReply r;
        FxResult rc = fx_sdk_take(&client, api, &r);
        if (rc == FX_BUSY) return 0;
        if (rc != FX_OK || !consume(&r)) return 4;
    }
    return send_request(api) != FX_OK;
}
