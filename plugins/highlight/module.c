#include "../../common/plugin.h"
#include "port_highlight_metering.h"

const Plugin plugin = {
    "z502_highlight", HIGHLIGHT_NAME, u"Highlight trim", u"Adds EV only in highlight-weighted metering.",
    HIGHLIGHT_VERSION, FX_Z63_MENU_PLACE_CAT_PHOTO, 0u, 10,
    "HILIGHT.CFG",
    u"高光测光微调", u"仅在高光重点测光下增减曝光补偿"
};

const Label choices[] = {
    u"Off", u"-1/3 EV", u"-1 EV", u"-2 EV", u"+1/3 EV", u"+1 EV", u"+2 EV"
};
static const int32_t sixths[] = {0, -2, -6, -12, 2, 6, 12};
enum { COUNT = sizeof(choices) / sizeof(choices[0]) };
const uint32_t choice_count = COUNT;
_Static_assert(COUNT == sizeof(sixths) / sizeof(sixths[0]) && COUNT <= FX_Z63_MENU2_LIST_CHUNK,
               "Each EV choice must fit in one list update");

FxResult request(FxSdkClient *client, const FxServiceModule *api, uint64_t handle, uint32_t choice) {
    if (choice >= COUNT) return FX_ARGUMENT;
    HighlightSet setting = {sixths[choice], 0};
    return fx_sdk_platform(client, api, FX_BIND_CALL, handle, HIGHLIGHT_SET, 0,
                           &setting, sizeof(setting));
}

int decode(const FxServiceReply *reply, uint32_t choice, Label label) {
    HighlightStatus st;
    if (choice >= COUNT || reply->bytes != sizeof(st)) return 0;
    copy_bytes(&st, reply->data, sizeof(st));
    if (st.reason != HIGHLIGHT_READY || st.reserved || st.extra != sixths[choice] ||
        st.photo > HIGHLIGHT_UNKNOWN || st.video > HIGHLIGHT_UNKNOWN ||
        st.extra_max < 0 || st.total_max < st.extra_max ||
        st.extra < -st.extra_max || st.extra > st.extra_max) return 0;
    copy_bytes(label, choices[choice], sizeof(Label));
    return 1;
}
