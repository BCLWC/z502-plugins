#include "../../common/number.h"
#include "port_module_memory.h"

const Plugin plugin = {
    "z502_memory", PORT_MEMORY_SERVICE, u"Pool / max (KiB)", u"Lendable total / largest block. Query only.",
    PORT_MEMORY_VERSION, FX_Z63_MENU_PLACE_CAT_SYSTEM, 5000u, 30,
    "MEMORY.CFG",
    u"内存池状态 (KiB)", u"查看可用内存总量与最大连续空间"
};

FxResult request(FxSdkClient *client, const FxServiceModule *api, uint64_t handle, uint32_t enable) {
    if (!enable) return FX_ARGUMENT;
    return fx_sdk_platform(client, api, FX_BIND_CALL, handle, PORT_MEMORY_QUERY, 0, 0, 0);
}

int decode(const FxServiceReply *reply, uint32_t enable, Label label) {
    PortMemoryInfo status;
    if (!enable || reply->bytes != sizeof(status)) return 0;
    copy_bytes(&status, reply->data, sizeof(status));
    if (status.abi != PORT_MEMORY_VERSION || status.bytes != sizeof(status) || status.reserved ||
        status.largest > status.lendable || status.largest > PORT_MEMORY_PIECE_MAX) return 0;
    size_t n = number(label, 0, status.lendable / 1024u);
    label[n++] = '/';
    (void)number(label, n, status.largest / 1024u);
    return 1;
}
