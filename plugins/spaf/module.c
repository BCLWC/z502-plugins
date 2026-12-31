#include "../../common/plugin.h"
#include "port_spaf.h"

const Plugin plugin = {
    "z502_spaf", FX_SPAF_SVC,
    u"Single-pt subject AF", u"Subject detection in Single-point AF.",
    FX_SPAF_VERSION, FX_Z63_MENU_PLACE_CAT_FOCUS, 0u, 25,
    "SPAF.CFG",
    u"单点 AF 主体识别", u"单点 AF 开启主体识别（1x1/3x3 保持与双框）"
};

const Label choices[] = {
    u"Off",
    u"3x3 + Dual",
    u"1x1 + Dual",
    u"3x3 Single",
    u"1x1 Single"
};

static const FxSpafConfig configs[] = {
    {0u, FX_SPAF_HYST_3X3, 1u, 0u},
    {1u, FX_SPAF_HYST_3X3, 1u, 0u},
    {1u, FX_SPAF_HYST_1X1, 1u, 0u},
    {1u, FX_SPAF_HYST_3X3, 0u, 0u},
    {1u, FX_SPAF_HYST_1X1, 0u, 0u},
};

enum { COUNT = sizeof(choices) / sizeof(choices[0]) };
const uint32_t choice_count = COUNT;
_Static_assert(COUNT == sizeof(configs) / sizeof(configs[0]) && COUNT <= FX_Z63_MENU2_LIST_CHUNK,
               "Each SPAF choice must fit in one list update");

FxResult request(FxSdkClient *client, const FxServiceModule *api, uint64_t handle, uint32_t choice) {
    if (choice >= COUNT) return FX_ARGUMENT;
    if (choice == 0u) {
        return fx_sdk_platform(client, api, FX_BIND_CALL, handle, FX_SPAF_RESTORE, 0, 0, 0);
    }
    FxSpafConfig cfg = configs[choice];
    return fx_sdk_platform(client, api, FX_BIND_CALL, handle, FX_SPAF_SET, 0, &cfg, sizeof(cfg));
}

int decode(const FxServiceReply *reply, uint32_t choice, Label label) {
    FxSpafStatus st;
    if (choice >= COUNT || reply->bytes != sizeof(st)) return 0;
    copy_bytes(&st, reply->data, sizeof(st));
    const FxSpafConfig want = configs[choice];
    if (st.config.reserved != 0u || st.config.enabled != want.enabled) return 0;
    if (choice != 0u && (st.config.hysteresis_mode != want.hysteresis_mode ||
                         st.config.dual_box != want.dual_box)) return 0;
    copy_bytes(label, choices[choice], sizeof(Label));
    return 1;
}
