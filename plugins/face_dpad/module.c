#include "../../common/plugin.h"
#include "port_face_dpad.h"

const Plugin plugin = {
    "z502_face_dpad", PORT_FACE_DPAD_SERVICE,
    u"D-pad face select", u"Auto-area AF: D-pad picks face, OK unlocks.",
    PORT_FACE_DPAD_VERSION, FX_Z63_MENU_PLACE_CAT_FOCUS, 0u, 20,
    "FACEDPAD.CFG",
    u"方向按钮选人脸", u"自动区域 AF：四向按钮切人脸，OK 解除锁定"
};

FxResult request(FxSdkClient *client, const FxServiceModule *api, uint64_t handle, uint32_t enable) {
    if (!enable) return fx_sdk_platform(client, api, FX_BIND_CALL, handle, PORT_FACE_DPAD_RESTORE, 0, 0, 0);
    PortFaceDpadSet set = {1u, 0u};
    return fx_sdk_platform(client, api, FX_BIND_CALL, handle, PORT_FACE_DPAD_SET, 0, &set, sizeof(set));
}

int decode(const FxServiceReply *reply, uint32_t enable, Label label) {
    PortFaceDpadStatus status;
    if (reply->bytes != sizeof(status)) return 0;
    copy_bytes(&status, reply->data, sizeof(status));
    text(label, "On");
    return status.abi == PORT_FACE_DPAD_VERSION &&
           status.bytes == sizeof(status) &&
           status.reason == PORT_FACE_DPAD_READY &&
           !status.reserved &&
           status.enabled == enable;
}
