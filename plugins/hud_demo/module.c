/* The command array must outlive the entry that submits its address. */
#include "../../common/plugin.h"
#include "port_scene_view.h"

enum Phase { MENU, REGISTER, POLL, OPEN, VIEW, DRAW, HIDE, CLOSE, UPDATE };
static FxSdkClient client;
static enum Phase phase;
static uint64_t menu, scene;
static uint32_t row, owner, generation, stopping, retries, painted;
static volatile FxSceneView view; /* Last complete reply for debugger inspection. */
static FxSceneCommand boxes[8];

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

static int consume(const FxServiceReply *r)
{
    if (r->result == FX_BUSY && retries++ < 3u) return 1;
    retries = 0;
    if (phase == POLL && r->result == FX_EMPTY) { phase = scene ? VIEW : POLL; return 1; }
    if (phase == DRAW && r->result == FX_STATE) { painted = 0; phase = POLL; return 1; }
    if (r->result != FX_OK) {
        if (phase == OPEN) phase = UPDATE;
        else if (phase == DRAW || phase == VIEW || phase == HIDE) phase = CLOSE;
        else return 0;
        return 1;
    }
    switch (phase) {
    case MENU: menu = r->value[0]; phase = REGISTER; return menu != 0;
    case REGISTER:
        row = (uint32_t)r->value[0]; phase = POLL;
        return row != 0 && row == r->value[0];
    case POLL: {
        FxZ63Menu2Event event;
        if (r->bytes != sizeof event) return 0;
        copy_bytes(&event, r->data, sizeof event);
        if (event.handle != row || event.reserved || event.event != 1 || event.value > 1) return 0;
        if (event.value) phase = scene ? UPDATE : OPEN;
        else phase = scene ? HIDE : UPDATE;
        break;
    }
    case OPEN: scene = r->value[0]; painted = 0; phase = UPDATE; return scene != 0;
    case VIEW: if (!layout(r)) phase = CLOSE; break;
    case DRAW: painted = 1; phase = POLL; break;
    case HIDE: phase = CLOSE; break;
    case CLOSE: scene = 0; painted = 0; phase = UPDATE; break;
    case UPDATE: phase = POLL; break;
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
            .title_zh = u"HUD demo", .title_en = u"HUD demo",
            .help_zh = u"Frame and crosshair for this session", .help_en = u"Frame and crosshair for this session",
            .option_count = 2, .options = {u"Off", u"On"}
        };
        return fx_sdk_platform(&client, api, FX_BIND_CALL, menu, version | FX_Z63_MENU2_REGISTER, 0, &item, sizeof item);
    }
    case POLL: {
        FxZ63MenuHandle handle = {row, 0};
        return fx_sdk_platform(&client, api, FX_BIND_CALL, menu, version | FX_Z63_MENU2_EVENT, 0, &handle, sizeof handle);
    }
    case UPDATE: {
        FxZ63Menu2Update update = {.handle = row, .visible = 1, .enabled = 1, .value = scene != 0,
                                   .options = {u"Off", u"On"}};
        return fx_sdk_platform(&client, api, FX_BIND_CALL, menu, version | FX_Z63_MENU2_UPDATE, 0, &update, sizeof update);
    }
    case OPEN: return fx_sdk_open(&client, api, "camera.display.scene", 1);
    case VIEW: return fx_sdk_scene_view(&client, api, scene);
    case DRAW: return fx_sdk_scene_submit_global(&client, api, scene, view.width, view.height, boxes, 8);
    case HIDE: return fx_sdk_platform(&client, api, FX_BIND_CALL, scene, FX_SCENE_HIDE, 0, 0, 0);
    case CLOSE: return fx_sdk_platform(&client, api, FX_BIND_CLOSE, scene, 0, 0, 0, 0);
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
        uint64_t token = scene ? scene : menu;
        if (!token) return fx_sdk_submit(&client, api, FX_S_EVENT, 0, 0, 0) != FX_OK;
        if (scene) scene = 0; else menu = 0;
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
