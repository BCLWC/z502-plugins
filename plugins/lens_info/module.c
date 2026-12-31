#include "../../common/plugin.h"
#include "port_lens_info.h"

const Plugin plugin = {
    "z502_lens_info", FX_LENS_INFO_SVC,
    u"Focal & Distance", u"Live focal length and focus distance HUD",
    FX_LENS_INFO_VERSION, FX_Z63_MENU_PLACE_CAT_ASSIST, 0u, 15,
    "LENSINFO.CFG",
    u"焦距与对焦距离", u"取景画面实时叠加焦距与对焦距离"
};

const Label choices[] = {
    u"Off",
    u"Top-L (m)",
    u"Top-R (m)",
    u"Bot-L (m)",
    u"Bot-R (m)",
    u"Top-L (35eq/m)",
    u"Top-R (35eq/m)",
    u"Bot-L (35eq/m)",
    u"Top-L (ft)",
    u"Top-R (ft)"
};

static const FxLensInfoConfig configs[] = {
    {0u, FX_LENS_UNIT_METERS, 0u, FX_LENS_POS_TL},
    {1u, FX_LENS_UNIT_METERS, 0u, FX_LENS_POS_TL},
    {1u, FX_LENS_UNIT_METERS, 0u, FX_LENS_POS_TR},
    {1u, FX_LENS_UNIT_METERS, 0u, FX_LENS_POS_BL},
    {1u, FX_LENS_UNIT_METERS, 0u, FX_LENS_POS_BR},
    {1u, FX_LENS_UNIT_METERS, 1u, FX_LENS_POS_TL},
    {1u, FX_LENS_UNIT_METERS, 1u, FX_LENS_POS_TR},
    {1u, FX_LENS_UNIT_METERS, 1u, FX_LENS_POS_BL},
    {1u, FX_LENS_UNIT_FEET,   0u, FX_LENS_POS_TL},
    {1u, FX_LENS_UNIT_FEET,   0u, FX_LENS_POS_TR},
};

enum { COUNT = sizeof(choices) / sizeof(choices[0]) };
const uint32_t choice_count = COUNT;
_Static_assert(COUNT == sizeof(configs) / sizeof(configs[0]) && COUNT <= FX_Z63_MENU2_LIST_CHUNK,
               "Each lens_info choice must fit in one list update");

FxResult request(FxSdkClient *client, const FxServiceModule *api, uint64_t handle, uint32_t choice) {
    if (choice >= COUNT) return FX_ARGUMENT;
    if (choice == 0u) {
        return fx_sdk_platform(client, api, FX_BIND_CALL, handle, FX_LENS_INFO_RESTORE, 0, 0, 0);
    }
    FxLensInfoConfig cfg = configs[choice];
    return fx_sdk_platform(client, api, FX_BIND_CALL, handle, FX_LENS_INFO_SET, 0, &cfg, sizeof(cfg));
}

int decode(const FxServiceReply *reply, uint32_t choice, Label label) {
    FxLensInfoStatus st;
    if (choice >= COUNT || reply->bytes != sizeof(st)) return 0;
    copy_bytes(&st, reply->data, sizeof(st));
    if (st.abi != FX_LENS_INFO_VERSION || st.bytes != sizeof(st) || st.reserved != 0u) return 0;
    const FxLensInfoConfig want = configs[choice];
    if (st.config.enabled != want.enabled) return 0;
    if (choice != 0u && (st.config.unit != want.unit ||
                         st.config.eq35 != want.eq35 ||
                         st.config.position != want.position)) return 0;
    copy_bytes(label, choices[choice], sizeof(Label));
    return 1;
}
