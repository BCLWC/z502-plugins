#include "../../common/number.h"
#include "port_shutter_count.h"

const Plugin plugin = {
    "z502_shutrcnt", PORT_SHUTTER_COUNT_SERVICE,
    u"Shutter (All/Mech)", u"Read total and mechanical shutter releases",
    PORT_SHUTTER_COUNT_VERSION, FX_Z63_MENU_PLACE_CAT_SYSTEM, 2000u, 25,
    "SHUTRCNT.CFG",
    u"快门次数 (总/机)", u"实时查看总快门与机械快门次数 (差值为电子快门)"
};

FxResult request(FxSdkClient *client, const FxServiceModule *api, uint64_t handle, uint32_t enable) {
    if (!enable) return FX_ARGUMENT;
    return fx_sdk_platform(client, api, FX_BIND_CALL, handle, PORT_SHUTTER_COUNT_READ, 0, 0, 0);
}

int decode(const FxServiceReply *reply, uint32_t enable, Label label) {
    PortShutterCountInfo status;
    if (!enable || reply->bytes != sizeof(status)) return 0;
    copy_bytes(&status, reply->data, sizeof(status));
    if (status.abi != PORT_SHUTTER_COUNT_VERSION || status.bytes != sizeof(status) ||
        status.reserved || status.pad || !(status.flags & PORT_SHUTTER_COUNT_FLAG_TOTAL))
        return 0;
    if ((status.flags & PORT_SHUTTER_COUNT_FLAG_ELECTRONIC) &&
        status.electronic != (status.total >= status.mechanical ? status.total - status.mechanical : 0u))
        return 0;
    if ((status.flags & PORT_SHUTTER_COUNT_FLAG_MECHANICAL) &&
        status.total < 10000000u && status.mechanical < 10000000u) {
        size_t n = number(label, 0, status.total);
        label[n++] = '/';
        (void)number(label, n, status.mechanical);
    } else {
        (void)number(label, 0, status.total);
    }
    return 1;
}
