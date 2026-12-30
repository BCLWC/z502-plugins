#include "../../common/plugin.h"
#include "port_iso_double.h"

const Plugin plugin = {
    "z502_iso_double", PORT_ISO_DOUBLE_SERVICE,
    u"Double-press ISO", u"Double-press ISO button to toggle Auto ISO.",
    PORT_ISO_DOUBLE_VERSION, FX_Z63_MENU_PLACE_CAT_PHOTO, 0u, 15,
    "ISOAUTO.CFG",
    u"双按 ISO 切换自动", u"拍摄画面连按两次 ISO 快速切换自动 ISO"
};

FxResult request(FxSdkClient *client, const FxServiceModule *api, uint64_t handle, uint32_t enable) {
    if (!enable) return fx_sdk_platform(client, api, FX_BIND_CALL, handle, PORT_ISO_DOUBLE_RESTORE, 0, 0, 0);
    PortIsoDoubleSet set = {1u, 0u};
    return fx_sdk_platform(client, api, FX_BIND_CALL, handle, PORT_ISO_DOUBLE_SET, 0, &set, sizeof(set));
}

int decode(const FxServiceReply *reply, uint32_t enable, Label label) {
    PortIsoDoubleStatus status;
    if (reply->bytes != sizeof(status)) return 0;
    copy_bytes(&status, reply->data, sizeof(status));
    text(label, "On");
    return status.abi == PORT_ISO_DOUBLE_VERSION &&
           status.bytes == sizeof(status) &&
           status.reason == PORT_ISO_DOUBLE_READY &&
           !status.reserved &&
           status.enabled == enable;
}
