#include "../../common/plugin.h"
#include "port_wav_shutter.h"

const Plugin plugin = {
    "z502_shutter", FX_Z63_WAV_SHUTTER_BINDING, u"Shutter sound",
    u"Auto-scans SND/*.WAV; volume cycles 1-5.",
    WAVS_VERSION, FX_Z63_MENU_PLACE_CAT_PHOTO, 0u, 25, "SHUTTR.CFG",
    u"自定义快门声", u"自动扫描 FENESTRA/SND 下所有 WAV，末项调音量，关闭恢复默认"
};

/* Menu text. The Port localizes the row title/help; list chunks carry one label set for every UI
 * language. File labels show each discovered WAV's filename stem; the last entry cycles volume 1..5.
 * The truncation mark replaces tail characters only when a WAV exceeded 196,608 bytes. */
const uint16_t wav_title_zh[FX_Z63_MENU2_TEXT_UTF16] = u"自定义快门声";
const uint16_t wav_help_zh[FX_Z63_MENU2_HELP_UTF16] = u"自动扫描 FENESTRA/SND 下所有 WAV，末项调音量，关闭恢复默认";
const uint16_t wav_off_failed[FX_Z63_MENU2_OPTION_UTF16] = u"关闭（重试）";
const uint16_t wav_off_read_failed[FX_Z63_MENU2_OPTION_UTF16] = u"关闭（读取失败）";
const uint16_t wav_off_bad_format[FX_Z63_MENU2_OPTION_UTF16] = u"关闭（格式不支持）";
const uint16_t wav_no_files[FX_Z63_MENU2_LIST_LABEL_UTF16] = u"无WAV(放SND文件夹)";
const uint16_t wav_cut_mark[] = u"（截断）";
const uint16_t wav_off[FX_Z63_MENU2_LIST_LABEL_UTF16] = u"关闭";
const uint16_t wav_volume[FX_Z502_WAV_VOLUME_MAX][FX_Z63_MENU2_LIST_LABEL_UTF16] = {
    u"音量 1级", u"音量 2级", u"音量 3级", u"音量 4级", u"音量 5级"
};
const uint16_t wav_volume_failed[FX_Z502_WAV_VOLUME_MAX][FX_Z63_MENU2_LIST_LABEL_UTF16] = {
    u"音量 1级!", u"音量 2级!", u"音量 3级!", u"音量 4级!", u"音量 5级!"
};
const char wav_silent_row_id[] = "z502_eshut";
const uint16_t wav_silent_title_zh[FX_Z63_MENU2_TEXT_UTF16] = u"电子快门声音";
const uint16_t wav_silent_title_en[FX_Z63_MENU2_TEXT_UTF16] = u"E-shutter sound";
const uint16_t wav_silent_help_zh[FX_Z63_MENU2_HELP_UTF16] = u"静音模式下仍发电子快门声 (类似 Z8)";
const uint16_t wav_silent_help_en[FX_Z63_MENU2_HELP_UTF16] = u"E-shutter sound in Silent Mode (like Z8).";
const uint16_t wav_silent_off[FX_Z63_MENU2_OPTION_UTF16] = u"关";
const uint16_t wav_silent_on[FX_Z63_MENU2_OPTION_UTF16] = u"开";
const uint16_t wav_silent_off_failed[FX_Z63_MENU2_OPTION_UTF16] = u"关（重试）";
_Static_assert(FX_Z502_WAV_VOLUME_MAX == 5u, "five live volume choices");
_Static_assert(sizeof(wav_title_zh) <= sizeof(((FxZ63Menu2Row *)0)->title_zh) &&
               sizeof(wav_help_zh) <= sizeof(((FxZ63Menu2Row *)0)->help_zh),
               "Localized row text fits the register message");
