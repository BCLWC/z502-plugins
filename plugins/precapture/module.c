#include "../../common/plugin.h"
#include "port_raw_precapture.h"

const Plugin plugin = {
    "z502_precap", RAW_PRECAPTURE_NAME, u"RAW precapture",
    u"C15/C30 switch; shows confirmed state.",
    RAW_PRECAPTURE_VERSION, FX_Z63_MENU_PLACE_CAT_PHOTO, 500u, 20,
    "PRECAP.CFG",
    u"RAW 预拍摄", u"C15/C30 启用 HE RAW 预拍摄，关闭恢复默认"
};
