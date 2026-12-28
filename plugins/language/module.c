#include "../../common/plugin.h"
#include "port_language.h"

const Plugin plugin = {
    "z502_language", LANGUAGE_NAME, u"Unlock languages", u"Keep the current language. Session only.",
    LANGUAGE_VERSION, FX_Z63_MENU_PLACE_CAT_SYSTEM, 0u, 10,
    "LANG.CFG",
    u"解锁机身语言", u"解锁多国菜单语言，保持当前语言"
};

FxResult request(FxSdkClient *client, const FxServiceModule *api, uint64_t handle, uint32_t enable) {
    if (!enable) return fx_sdk_platform(client, api, FX_BIND_CALL, handle, LANG_RESTORE, 0, 0, 0);
    LanguageSet set = {LANG_PRESET_UNLOCK_ONLY, 0};
    return fx_sdk_platform(client, api, FX_BIND_CALL, handle, LANG_SET, 0, &set, sizeof(set));
}

int decode(const FxServiceReply *reply, uint32_t enable, Label label) {
    LanguageStatus status;
    if (reply->bytes != sizeof(status)) return 0;
    copy_bytes(&status, reply->data, sizeof(status));
    text(label, "On");
    return status.reason == LANG_READY && !status.reserved && status.unlocked == enable &&
           status.preset == (enable ? LANG_PRESET_UNLOCK_ONLY : LANG_PRESET_OFF);
}
