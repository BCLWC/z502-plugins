#include "../../common/plugin.h"
#include "port_grid.h"

const Plugin plugin = {
    "z502_grid", GRID_NAME, u"Unlock grids", u"Photo and video grids for this session",
    GRID_VERSION, FX_Z63_MENU_PLACE_CAT_ASSIST, 0u, 10,
    "GRID.CFG",
    u"解锁构图网格", u"解锁照片与视频更多构图网格"
};

FxResult request(FxSdkClient *client, const FxServiceModule *api, uint64_t handle, uint32_t enable) {
    /* Start from the current stock values in both modes. */
    GridUnlock unlock = {enable, GRID_OFF, GRID_OFF, 0};
    return fx_sdk_platform(client, api, FX_BIND_CALL, handle, GRID_SET_UNLOCK, 0,
                           &unlock, sizeof(unlock));
}

int decode(const FxServiceReply *reply, uint32_t enable, Label label) {
    GridStatus status;
    if (reply->bytes != sizeof(status)) return 0;
    copy_bytes(&status, reply->data, sizeof(status));
    if (status.reason != GRID_READY || status.unlocked != enable) return 0;
    text(label, "On");
    if (!enable) return status.photo == GRID_OFF && status.video == GRID_OFF;
    return status.photo < GRID_COUNT && status.video < GRID_COUNT;
}
