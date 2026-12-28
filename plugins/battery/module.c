#include "../../common/number.h"
#include "port_power_status.h"

const Plugin plugin = {
    "z502_battery", PORT_POWER_SERVICE, u"Battery", u"Read power source and available charge",
    PORT_POWER_VERSION, FX_Z63_MENU_PLACE_CAT_SYSTEM, 5000u, 20,
    "BATTERY.CFG",
    u"电池状态", u"实时读取电源类型与剩余电量"
};

FxResult request(FxSdkClient *client, const FxServiceModule *api, uint64_t handle, uint32_t enable) {
    if (!enable) return FX_ARGUMENT;
    return fx_sdk_platform(client, api, FX_BIND_CALL, handle, PORT_POWER_READ, 0, 0, 0);
}

int decode(const FxServiceReply *reply, uint32_t enable, Label label) {
    PortPowerInfo status;
    if (!enable || reply->bytes != sizeof(status)) return 0;
    copy_bytes(&status, reply->data, sizeof(status));
    if (status.abi != PORT_POWER_VERSION || status.bytes != sizeof(status) || status.reserved)
        return 0;
    if (status.source == PORT_POWER_EXTERNAL) text(label, "External");
    else if (status.source != PORT_POWER_BATTERY) text(label, "Unknown");
    else if (status.flags & PORT_POWER_EXHAUSTED) text(label, "Empty");
    else if (status.percent > 100u) text(label, "--");
    else {
        size_t n = number(label, 0, status.percent);
        label[n++] = '%';
        label[n] = 0;
    }
    return 1;
}
