#include "../../common/plugin.h"
#include "port_orientation.h"

const Plugin plugin = {
    "z502_orientation", ORIENTATION_NAME, u"Video orientation", u"New movies only. Off uses the stock matrix.",
    ORIENTATION_VERSION, FX_Z63_MENU_PLACE_CAT_VIDEO, 0u, 10,
    "ORIENT.CFG",
    u"视频方向标记", u"仅对新录视频生效，关闭使用默认方向"
};

const Label choices[] = {
    [ORIENTATION_OFF] = u"Off",
    [ORIENTATION_CW90] = u"90 CW",
    [ORIENTATION_CCW90] = u"90 CCW",
    [ORIENTATION_180] = u"180",
    [ORIENTATION_AUTO] = u"Auto"
};
const uint32_t choice_count = sizeof(choices) / sizeof(choices[0]);
_Static_assert(ORIENTATION_AUTO < FX_Z63_MENU2_LIST_CHUNK, "One list message per update");

FxResult request(FxSdkClient *client, const FxServiceModule *api, uint64_t handle, uint32_t direction) {
    if (direction >= choice_count) return FX_ARGUMENT;
    OrientationSet setting = {direction, 0};
    return fx_sdk_platform(client, api, FX_BIND_CALL, handle, ORIENTATION_SET, 0,
                           &setting, sizeof(setting));
}

int decode(const FxServiceReply *reply, uint32_t direction, Label label) {
    OrientationStatus status;
    if (direction >= choice_count || reply->bytes != sizeof(status)) return 0;
    copy_bytes(&status, reply->data, sizeof(status));
    if (status.reason != ORIENTATION_READY || status.direction != direction ||
        status.reserved || status.posture > POSTURE_UNKNOWN) return 0;
    copy_bytes(label, choices[direction], sizeof(Label));
    return 1;
}
