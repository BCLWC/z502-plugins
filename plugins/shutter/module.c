#include "../../common/plugin.h"
#include "port_wav_shutter.h"

const Plugin plugin = {
    "z502_shutter", FX_Z63_WAV_SHUTTER_BINDING, u"Shutter sound",
    u"SHUT1-8.WAV; volume entry cycles 1-5.",
    WAVS_VERSION, FX_Z63_MENU_PLACE_CAT_PHOTO, 0u, 20
};

/* Menu text. The Port localizes the row title/help; list chunks carry one label set for every UI
 * language. File labels show the playlist's filename stem; the last entry cycles volume 1..5.
 * The truncation mark replaces tail characters only when a WAV exceeded 196,608 bytes. */
const uint16_t wav_title_zh[FX_Z63_MENU2_TEXT_UTF16] = u"自定义快门声";
const uint16_t wav_help_zh[FX_Z63_MENU2_HELP_UTF16] = u"选卡上 SHUT1-8.WAV 作快门声；末项切换音量；关闭恢复原厂。";
const uint16_t wav_off_failed[FX_Z63_MENU2_OPTION_UTF16] = u"关闭（重试）";
const uint16_t wav_cut_mark[] = u"（截断）";
const uint16_t wav_off[FX_Z63_MENU2_LIST_LABEL_UTF16] = u"关闭";
const uint16_t wav_volume[FX_Z502_WAV_VOLUME_MAX][FX_Z63_MENU2_LIST_LABEL_UTF16] = {
    u"音量 1级", u"音量 2级", u"音量 3级", u"音量 4级", u"音量 5级"
};
const uint16_t wav_volume_failed[FX_Z502_WAV_VOLUME_MAX][FX_Z63_MENU2_LIST_LABEL_UTF16] = {
    u"音量 1级!", u"音量 2级!", u"音量 3级!", u"音量 4级!", u"音量 5级!"
};
_Static_assert(FX_Z502_WAV_VOLUME_MAX == 5u, "five live volume choices");
_Static_assert(1u + 8u + 1u <= FX_Z63_MENU2_LIST_CHUNK, "one list message per update");
_Static_assert(sizeof(wav_title_zh) <= sizeof(((FxZ63Menu2Row *)0)->title_zh) &&
               sizeof(wav_help_zh) <= sizeof(((FxZ63Menu2Row *)0)->help_zh),
               "Localized row text fits the register message");
