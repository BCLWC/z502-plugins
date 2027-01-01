/* Menu backgrounds and global UI colour palettes, camera.ui.theme v1.
 * Only module-owned pixels and verified palette entries are passed to the Port.
 * The file stream is read-only and never contains a path or address. */
#include "fenestra_sdk.h"
#include "port_menu.h"
#include "port_ui_theme.h"
#include "../../common/cfg.h"
/* Tab icons for the style Volt are not part of this repository, see README.md. Without them it changes the colours only. */
#if __has_include("icons_volt.h")
#include "icons_volt.h"
#else
enum { ICON_COUNT = 0, ICON_BYTES = 0 };
static const struct { uint32_t number, at, bytes, crc; } icons[1];
static const uint8_t icon_data[1];
#endif

#define CFG_NAME "UITHEME.CFG"
enum {
    W = 720, H = 480, RGB_BYTES = W * H * 3, HEADER = 32,
    BUFFER = 4096, READ_LIMIT = 4096, RETRIES = 12,
    BG_OPTIONS = 4, PALETTES = 9, FONT_OPTIONS = 2,
    /* The rows of the menu. The first PARTS of them make up a look, the last one brings it back at start. */
    BG = 0, PAL, FONT, NUMS, LINES, PARTS, AUTO = PARTS, ROWS,
    /* The files a look can need, in the order in which they are sent. */
    FILE_BG = 0, FILE_LINES, FILE_FONT, FILE_NUMS, FILES_ALL = FILE_NUMS + 4,
    /* The camera's Simplified Chinese menu font, which also draws the Latin letters in those menus. */
    MENU_FONT = 2, CAMERA_FONTS = 24, FONT_BYTES_MIN = 64, FONT_BYTES_MAX = 2 << 20,
    FONT_KEY = 0x464f4e00,
    /* The icon file: its limits, the header of a record, and the largest PNG, which has to fit into the buffer. */
    LINES_MAX = 1500, LINES_ROOM = 512 << 10, LINES_FILE = 600 << 10, RECORD_HEAD = 16, PNG_MIN = 57, PNG_MAX = 4000,
    /* Polls before the saved look comes back at start, so that the other plugins are there first. */
    AUTO_WAIT = 60,
    /* A load keeps away from the card while photos are taken: it asks twice a second, and goes on after 3 quiet ones. */
    LOOK_MS = 500, QUIET_MS = 3000,
    /* A restore that failed comes again: how often, and the polls before it. */
    AGAIN = 4, AGAIN_WAIT = 40,
    /* Polls between two looks at the theme service, which frees what the last change left behind when asked. */
    SWEEP_EVERY = 100,
    /* How often the settings file is opened when the card is not ready yet. */
    CFG_TRIES = 4,
    /* Restore at start in the settings file: 0, as 0.2.0 wrote it, or 1 is on. */
    AUTO_OFF = 2,
    ACCENT_COUNT = 66, CHROME_COUNT = 67,
    PAL_KEY_BASE = 0x50414c00u,
    /* The box behind each menu line. Half transparent over a wallpaper, so that a full page shows it too. */
    ROW_COLOUR = 35, ROW_GRAY = 0x22, ROW_ALPHA = 0x80,
    /* The title bar, and the bar of a line while the tab column has the cursor. */
    TITLE_COLOUR = 39, IDLE_COLOUR = 17,
    /* The style with its own tab icons, and the icon table they were made for. */
    ICON_STYLE = 8, CAMERA_ICONS = 6677
};

static const struct {
    char path[24], name[16];
    uint16_t label[16];
} bg_choices[BG_OPTIONS] = {
    {"", "", u"关闭 Off"},
    {"THEMES/BLUE.FTH",  "Blue Hour", u"蓝色 Blue Hour"},
    {"THEMES/EMBER.FTH", "Ember",     u"红色 Ember"},
    {"THEMES/JADE.FTH",  "Jade",      u"绿色 Jade"}
};

static const struct {
    char name[12];
    uint16_t label[16];
} font_choices[FONT_OPTIONS] = {
    {"", u"默认 Stock"},
    {"Harmony", u"HarmonyOS Sans"}
};

static const uint16_t num_choices[2][16] = {u"默认 Stock", u"HarmonyOS Sans"};
static const uint16_t line_choices[2][16] = {u"默认 Stock", u"细线 Thin lines"};
static const uint16_t auto_choices[2][16] = {u"关闭 Off", u"开启 On"};

/* 0..7 the kind, 8..11 the font number or, for icons, how many, 12..15 for icons the memory they need */
static const struct {
    char path[24], magic[9];
    uint8_t font;
} files[FILES_ALL] = {
    {"", "Z50THM01", 0u},                       /* the path is that of the wallpaper */
    {"THEMES/LINES.ICN", "Z50ICN01", 0u},
    {"THEMES/HARMONY.FNT", "Z50FNT01", MENU_FONT},
    /* the four small fonts of the shooting screen and the viewfinder */
    {"THEMES/NUM18.FNT", "Z50FNT01", 18u}, {"THEMES/NUM19.FNT", "Z50FNT01", 19u},
    {"THEMES/NUM20.FNT", "Z50FNT01", 20u}, {"THEMES/NUM21.FNT", "Z50FNT01", 21u}
};

static const struct {
    char name[12];
    uint16_t label[20];
    uint32_t bright, sheen, mid, deep, dim_lo, dim_hi;
    int8_t tr, tg, tb;
    uint32_t title, row, idle;      /* title bar and lines as RGBA over a wallpaper, idle bar as RGB; 0: not changed */
} pal_choices[PALETTES] = {
    {"Stock",    u"默认黄 Stock",    0x000000u, 0x000000u, 0x000000u, 0x000000u, 0x000000u, 0x000000u,   0,  0,  0, 0u, 0u, 0u},
    {"Glacier",  u"青蓝 Glacier",    0x5ce1ffu, 0xb8f3ffu, 0x38c8f2u, 0x26b0e0u, 0x164e63u, 0x227899u,  -6,  2, 14, 0u, 0u, 0u},
    {"Mint",     u"青绿 Mint",       0x52e89bu, 0xadf7cfu, 0x32cf80u, 0x22b86cu, 0x155233u, 0x228050u,  -6, 10,  2, 0u, 0u, 0u},
    {"Coral",    u"赤红 Coral",      0xff858fu, 0xffc2c7u, 0xf56470u, 0xe8505eu, 0x6b2229u, 0xa33540u,  12, -5, -3, 0u, 0u, 0u},
    {"Violet",   u"星云 Violet",     0xc896ffu, 0xe6ceffu, 0xad70f5u, 0x9858e8u, 0x45266eu, 0x6e3fa8u,   6, -4, 14, 0u, 0u, 0u},
    {"Titanium", u"灰白 Titanium",   0xdce3ecu, 0xf5f8fcu, 0xbcc7d6u, 0xa4b2c4u, 0x474e59u, 0x707b8cu,  -2,  0,  4, 0u, 0u, 0u},
    {"Amber",    u"暖琥珀 Amber",    0xffb347u, 0xffd99eu, 0xf59528u, 0xe67e17u, 0x6b3c0du, 0xa85f16u,  10,  2, -7, 0u, 0u, 0u},
    {"Graphite", u"深灰 Graphite", 0xf2f2f2u, 0xffffffu, 0xd0d0d0u, 0xb8b8b8u, 0x4a4a4au, 0x6a6a6au,   0,  0,  0,
     0x10101099u, 0x10101073u, 0x9a9a9au},
    {"Volt",     u"电光青 Volt",     0x8be9f7u, 0xd4f8ffu, 0x54c8deu, 0x3aaac2u, 0x1c4a58u, 0x2a6878u,  -8,  2, 12,
     0x08182499u, 0x0a1c2a73u, 0x5f9fb0u}
};

/* Verified Z50II C1.03 accent indices (0..554). Alpha preserved on 73/408. */
static const uint16_t bright_idx[24] = {
    62, 73, 113, 115, 117, 119, 121, 157, 177, 211, 213, 404,
    407, 408, 416, 425, 431, 466, 483, 535, 542, 543, 544, 550
};
static const uint16_t mid_idx[12] = {
    65, 70, 71, 389, 395, 403, 468, 469, 470, 531, 532, 541
};
static const uint16_t dim_idx[12] = {
    63, 66, 108, 219, 357, 375, 424, 516, 518, 519, 520, 526
};

/* Verified dark neutral menu chrome grays from eg2295_0103d0.bi. */
static const struct {
    uint16_t idx;
    uint8_t luma, alpha;
} chrome_grays[CHROME_COUNT] = {
    { 16, 0x0e, 0xff}, { 18, 0x10, 0xff}, { 24, 0x14, 0xff}, { 33, 0x18, 0xff},
    { 34, 0x1a, 0xff}, { 35, 0x22, 0xff}, { 36, 0x22, 0xcc}, { 37, 0x28, 0xff},
    { 38, 0x2a, 0xff}, { 39, 0x2b, 0xff}, { 40, 0x2b, 0x99}, { 41, 0x2d, 0xff},
    { 42, 0x32, 0xff}, { 43, 0x3c, 0xff}, { 44, 0x40, 0xff}, { 45, 0x46, 0xff},
    { 93, 0x22, 0xff}, { 94, 0x46, 0xff}, { 95, 0x46, 0xff}, {100, 0x40, 0xff},
    {102, 0x40, 0xff}, {135, 0x18, 0xff}, {154, 0x22, 0xff}, {155, 0x44, 0xff},
    {156, 0x22, 0xff}, {158, 0x2a, 0xff}, {159, 0x44, 0xff}, {160, 0x2a, 0xff},
    {162, 0x2b, 0xff}, {164, 0x32, 0xff}, {165, 0x44, 0xff}, {166, 0x3c, 0xff},
    {168, 0x44, 0xff}, {212, 0x18, 0xff}, {274, 0x0e, 0xff}, {275, 0x10, 0xff},
    {277, 0x14, 0xff}, {281, 0x18, 0xff}, {282, 0x1a, 0xff}, {286, 0x22, 0xff},
    {287, 0x22, 0xcc}, {292, 0x28, 0xff}, {294, 0x2a, 0xff}, {295, 0x2b, 0xff},
    {296, 0x2b, 0x99}, {298, 0x2d, 0xff}, {301, 0x32, 0xff}, {305, 0x3c, 0xff},
    {306, 0x3f, 0xd9}, {307, 0x40, 0xff}, {309, 0x44, 0xff}, {310, 0x46, 0xff},
    {445, 0x38, 0xff}, {450, 0x16, 0xff}, {455, 0x3a, 0xff}, {456, 0x3a, 0xff},
    {481, 0x40, 0x80}, {485, 0x0f, 0xff}, {486, 0x12, 0xff}, {488, 0x1c, 0xff},
    {489, 0x1e, 0xff}, {490, 0x20, 0xff}, {492, 0x23, 0xff}, {493, 0x24, 0xff},
    {496, 0x34, 0xff}, {498, 0x3a, 0xff}, {546, 0x15, 0xff}
};

#define LIST_ROW(id_, order_, zh, en, help_zh_, help_en_) { \
    .size = sizeof(FxZ63Menu2Row), .version = FX_Z63_MENU2_VERSION, .id = id_, \
    .place = FX_Z63_MENU_PLACE_CAT_SYSTEM, .control = FX_Z63_MENU2_CONTROL_LIST, .order = order_, \
    .visible = 1u, .enabled = 1u, .title_zh = zh, .title_en = en, .help_zh = help_zh_, .help_en = help_en_ }
static const FxZ63Menu2Row rows[ROWS] = {
    [BG] = LIST_ROW("z502_ui_theme", 90, u"菜单背景", u"Menu background",
                    u"选择后按 OK 确定", u"Press OK to apply. Select Off to restore."),
    [PAL] = LIST_ROW("z502_ui_palette", 89, u"全局配色", u"Global palette",
                     u"选择后按 OK 确定", u"Press OK to apply. Stock restores Nikon yellow."),
    [FONT] = LIST_ROW("z502_ui_font", 91, u"菜单字体", u"Menu font",
                      u"选择后按 OK 确定", u"Press OK to apply. For Chinese menus."),
    [NUMS] = LIST_ROW("z502_ui_numbers", 92, u"拍摄字体", u"Shooting font",
                      u"选择后按 OK 确定", u"Press OK to apply."),
    [LINES] = LIST_ROW("z502_ui_lines", 93, u"拍摄图标", u"Shooting icons",
                       u"选择后按 OK 确定", u"Press OK to apply."),
    [AUTO] = LIST_ROW("z502_ui_auto", 94, u"开机恢复", u"Restore at start",
                      u"选择后按 OK 确定", u"Bring the saved look back at start.")
};
static const uint8_t options[ROWS] = {BG_OPTIONS, PALETTES, FONT_OPTIONS, 2u, 2u, 2u};

enum Phase {
    MENU_BIND, REGISTER, LIST, POLL,
    CFG_BIND, CFG_ROPEN, CFG_READ, CFG_RCLOSE, CFG_WOPEN, CFG_WRITE, CFG_WCLOSE,
    THEME_BIND, THEME_RELEASE, QUERY, FILE_BIND, OPEN, READ_HEADER, BEGIN_TX,
    COLOURS_ACCENT, COLOURS_CHROME, ICONS, BACKGROUND, FONT_LIST, FONT_DATA,
    READ_ITEM, SEND_ITEM, EOF_CHECK, CLOSE_FILE, RELEASE_FILE,
    COMMIT_TX, VERIFY, ABORT_TX, REVERT, SWEEP, LOOK, TELL
};
enum Note { FINE, LOADING, CARD, FORMAT, NO_PORT, FAILED, NOT_SAVED, SKIPPED, NOT_YET };
enum Next { RETURN_MENU, SAVE_CHOICE, SWITCH_TO, READ_AGAIN, NEXT_FILE, DO_COMMIT, DO_REVERT };
typedef struct { uint32_t part[PARTS]; } Choice;

static struct {
    FxSdkClient client;
    uint32_t owner, generation, row[ROWS], at_row, retries, stopping;
    uint64_t menu, cfg, cfg_file, theme, files, file, tx;
    enum Phase phase, after_list, after_poll;
    enum Next next;
    enum Note note;
    Choice active, saved, target, queued, store;    /* store: what goes into the settings file */
    uint32_t bg_crc, saved_crc, store_crc, key, pending_save;
    /* Restore at start. tries counts the starts since the last good one: 1 is set when all data is there, just before
     * the look comes back, and cleared after it. Found at start, 1 means that it did not get that far: this start stays
     * as the camera has it and the next one tries again (3). If that fails too the option goes off. A camera switched
     * off while the files are read does not count. A failure is tried again some seconds later, `again` times. */
    uint32_t autos, tries, store_tries, wait, restoring, unsaved, again, cfg_tries;
    uint64_t now, looked;
    enum Phase look_after;
    uint32_t reread;                                         /* this look is being read a second time */
    uint32_t paused, waiting, attempt, tell;                 /* tell: the note for the Port's report is not sent yet */
    PortThemeNote told;
    struct { uint32_t phase, result, why; } answer; /* the last one, for the note */
    uint32_t busy_row, queued_row, poll_which, polls, can_colour, can_icons, icon, idle;
    /* The files of the look: once only their headers, for the sizes, then the data. */
    uint32_t at_file, sending, fonts_wanted, fonts_known, total, done;
    struct { uint32_t size, crc, count, room; } info[FILES_ALL];
    uint32_t piece, expected, crc, sent, have, at, count, last, reads, progress;
    PortThemeColours col_msg;
    uint8_t buffer[BUFFER];
} s;

static uint32_t with_icons(void) {
    return ICON_COUNT && s.target.part[PAL] == ICON_STYLE && s.can_icons;
}

static uint32_t any(const Choice *c) {
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < PARTS; ++i) n |= c->part[i];
    return n;
}

static uint32_t needed(uint32_t file) {
    return file == FILE_BG ? s.target.part[BG] : file == FILE_LINES ? s.target.part[LINES] :
           file == FILE_FONT ? s.target.part[FONT] : s.target.part[NUMS];
}

/* the place of a font in the list for the Port */
static uint32_t font_entry(uint32_t file) {
    uint32_t n = 0u;
    for (uint32_t i = FILE_FONT; i < file; ++i) n += !!needed(i);
    return n;
}

static const char *path_of(uint32_t file) {
    return file == FILE_BG ? bg_choices[s.target.part[BG]].path : files[file].path;
}

static uint32_t rgba_of(uint32_t rgb, uint8_t alpha) {
    return (rgb << 8) | alpha;
}

static uint32_t rgb_mid(uint32_t a, uint32_t b) {
    uint32_t r = (((a >> 16) & 0xffu) + ((b >> 16) & 0xffu)) / 2u;
    uint32_t g = (((a >> 8) & 0xffu) + ((b >> 8) & 0xffu)) / 2u;
    uint32_t bl = ((a & 0xffu) + (b & 0xffu)) / 2u;
    return (r << 16) | (g << 8) | bl;
}

static uint8_t tint_chan(uint8_t luma, int8_t tint) {
    int v = (int)luma + ((int)tint * (int)luma) / 48;
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    return (uint8_t)v;
}

static uint32_t compute_key(uint32_t bg, uint32_t bg_crc, uint32_t pal) {
    if (!bg) return PAL_KEY_BASE | pal;
    if (!pal) return bg_crc;
    uint32_t k = bg_crc ^ (PAL_KEY_BASE | pal);
    return k ? k : 1u;
}

static uint32_t full_key(const Choice *c, uint32_t bg_crc) {
    uint32_t key = compute_key(c->part[BG], bg_crc, c->part[PAL]);
    const uint32_t more = c->part[FONT] | c->part[NUMS] << 4 | c->part[LINES] << 5;
    if (more) key ^= FONT_KEY | more;
    return key ? key : 1u;
}

static void format_name(char out[40], const Choice *c) {
    const char *const names[PARTS] = {
        c->part[PAL] ? pal_choices[c->part[PAL]].name : "", c->part[BG] ? bg_choices[c->part[BG]].name : "",
        c->part[FONT] ? font_choices[c->part[FONT]].name : "", c->part[NUMS] ? "Numbers" : "", c->part[LINES] ? "Lines" : ""
    };
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < 40u; ++i) out[i] = 0;
    for (uint32_t k = 0u; k < PARTS; ++k) {
        if (names[k][0] && n && n + 1u < 40u) out[n++] = '+';
        for (uint32_t i = 0u; names[k][i] && n + 1u < 40u; ++i) out[n++] = names[k][i];
    }
}

static uint32_t build_accent(uint32_t pal) {
    const uint32_t bright = pal_choices[pal].bright;
    const uint32_t sheen  = pal_choices[pal].sheen;
    const uint32_t mid    = pal_choices[pal].mid;
    const uint32_t deep   = pal_choices[pal].deep;
    const uint32_t dim_lo = pal_choices[pal].dim_lo;
    const uint32_t dim_hi = pal_choices[pal].dim_hi;
    const uint32_t dim_md = rgb_mid(dim_lo, dim_hi);
    const struct { uint32_t num, rgb; } grad[18] = {
        {PORT_THEME_GRADIENT +  0u, bright}, {PORT_THEME_GRADIENT +  1u, sheen},  {PORT_THEME_GRADIENT +  3u, mid},
        {PORT_THEME_GRADIENT +  4u, deep},   {PORT_THEME_GRADIENT +  5u, bright}, {PORT_THEME_GRADIENT +  7u, mid},
        {PORT_THEME_GRADIENT +  8u, dim_lo}, {PORT_THEME_GRADIENT +  9u, dim_hi}, {PORT_THEME_GRADIENT + 11u, dim_md},
        {PORT_THEME_GRADIENT + 12u, dim_lo}, {PORT_THEME_GRADIENT + 13u, dim_hi}, {PORT_THEME_GRADIENT + 15u, dim_lo},
        {PORT_THEME_GRADIENT + 16u, deep},   {PORT_THEME_GRADIENT + 17u, sheen},  {PORT_THEME_GRADIENT + 19u, bright},
        {PORT_THEME_GRADIENT + 20u, deep},   {PORT_THEME_GRADIENT + 21u, bright}, {PORT_THEME_GRADIENT + 23u, mid}
    };
    uint32_t n = 0u;
    s.col_msg.transaction = s.tx;
    s.col_msg.reserved = 0u;
    for (uint32_t i = 0u; i < 18u; ++i)
        s.col_msg.colour[n++] = (PortThemeColour){grad[i].num, rgba_of(grad[i].rgb, 0xffu)};
    for (uint32_t i = 0u; i < 24u; ++i) {
        uint16_t idx = bright_idx[i];
        uint8_t a = (idx == 73u || idx == 408u) ? 0xccu : 0xffu;
        s.col_msg.colour[n++] = (PortThemeColour){idx, rgba_of(bright, a)};
    }
    for (uint32_t i = 0u; i < 12u; ++i)
        s.col_msg.colour[n++] = (PortThemeColour){mid_idx[i], rgba_of(mid, 0xffu)};
    for (uint32_t i = 0u; i < 12u; ++i)
        s.col_msg.colour[n++] = (PortThemeColour){dim_idx[i], rgba_of(dim_hi, 0xffu)};
    s.col_msg.count = n;
    return 16u + 8u * n;
}

static uint32_t build_chrome(uint32_t pal, uint32_t bg) {
    if (!pal) {
        s.col_msg.transaction = s.tx;
        s.col_msg.reserved = 0u;
        s.col_msg.colour[0] = (PortThemeColour){ROW_COLOUR, rgba_of(ROW_GRAY * 0x10101u, ROW_ALPHA)};
        s.col_msg.count = 1u;
        return 16u + 8u;
    }
    const int8_t tr = pal_choices[pal].tr, tg = pal_choices[pal].tg, tb = pal_choices[pal].tb;
    s.col_msg.transaction = s.tx;
    s.col_msg.reserved = 0u;
    for (uint32_t i = 0u; i < CHROME_COUNT; ++i) {
        uint8_t l = chrome_grays[i].luma;
        uint32_t rgb = ((uint32_t)tint_chan(l, tr) << 16) |
                       ((uint32_t)tint_chan(l, tg) << 8)  |
                        (uint32_t)tint_chan(l, tb);
        s.col_msg.colour[i] = (PortThemeColour){chrome_grays[i].idx, rgba_of(rgb,
            bg && chrome_grays[i].idx == ROW_COLOUR ? ROW_ALPHA : chrome_grays[i].alpha)};
        const uint32_t own = chrome_grays[i].idx == TITLE_COLOUR ? pal_choices[pal].title :
                             chrome_grays[i].idx == ROW_COLOUR ? pal_choices[pal].row : 0u;
        /* Nothing lies behind the menu without a wallpaper: opaque there. */
        if (own) s.col_msg.colour[i].rgba = bg ? own : own | 0xffu;
    }
    uint32_t n = CHROME_COUNT;
    if (pal_choices[pal].idle)
        s.col_msg.colour[n++] = (PortThemeColour){IDLE_COLOUR, rgba_of(pal_choices[pal].idle, 0xffu)};
    s.col_msg.count = n;
    return 16u + 8u * n;
}

static FxResult call(const FxServiceModule *a, uint64_t h, uint32_t op, const void *data, uint32_t bytes) {
    return fx_sdk_platform(&s.client, a, FX_BIND_CALL, h, op, 0u, data, bytes);
}

static FxResult menu(const FxServiceModule *a, uint32_t op, const void *data, uint32_t bytes) {
    return call(a, s.menu, (FX_Z63_MENU2_VERSION << 8) | op, data, bytes);
}

static FxResult release(const FxServiceModule *a, uint64_t h) {
    return fx_sdk_platform(&s.client, a, FX_BIND_CLOSE, h, 0u, 0u, 0, 0u);
}

static const uint16_t *label_of(uint32_t row, uint32_t i) {
    return row == BG ? bg_choices[i].label : row == PAL ? pal_choices[i].label : row == FONT ? font_choices[i].label :
           row == NUMS ? num_choices[i] : row == LINES ? line_choices[i] : auto_choices[i];
}

static FxResult labels(const FxServiceModule *a, uint32_t row) {
    static const uint16_t notes[][9] = {
        u"", u"", u" 卡错误", u" 文件无效", u" 不可用", u" 失败", u" 未保存", u" 已跳过", u" 未恢复"
    };
    static const uint16_t pct[][8] = {u" 0%", u" 25%", u" 50%", u" 75%"};
    const uint32_t total  = options[row];
    const uint32_t active = row == AUTO ? s.autos : s.active.part[row];
    const uint32_t saved  = row == AUTO ? s.autos : s.saved.part[row];
    const uint32_t target = row == AUTO ? s.autos : s.target.part[row];
    const uint32_t show_note = (s.busy_row == row) && (s.note != FINE);
    FxZ63Menu2ListChunk list = {
        .handle = s.row[row],
        .total = total, .count = total,
        .selected = active ? active : saved
    };
    for (uint32_t i = 0u; i < total; ++i) {
        uint16_t *t = list.labels[i];
        t[0] = i == active ? '*' : (i == saved && i ? '+' : ' ');
        if (show_note && i == target && i != active)
            t[0] = s.note == LOADING ? '>' : '!';
        t[1] = ' ';
        const uint16_t *src = label_of(row, i);
        uint32_t n = 2u;
        for (uint32_t k = 0u; src[k]; ++k) t[n++] = src[k];
        if (show_note && i == target) {
            const uint16_t *suffix = s.note == LOADING ? pct[s.progress] : notes[s.note];
            for (uint32_t k = 0u; n + 1u < FX_Z63_MENU2_LIST_LABEL_UTF16 && suffix[k]; ++k)
                t[n++] = suffix[k];
        }
    }
    return menu(a, FX_Z63_MENU2_LIST_SET, &list, sizeof list);
}

static uint32_t wanted(void) {
    if (s.phase == EOF_CHECK) return 1u;
    if (s.phase == READ_HEADER) return HEADER - s.have;
    const uint32_t left = s.info[s.at_file].size - s.sent;
    const uint32_t piece = s.at_file == FILE_LINES ? BUFFER : s.piece;
    const uint32_t n = (left < piece ? left : piece) - s.have;
    return n < FX_SERVICE_BYTES ? n : FX_SERVICE_BYTES;
}

static FxResult submit(const FxServiceModule *a) {
    FxFileRequest r = {0};
    switch (s.phase) {
    case MENU_BIND:
        return fx_sdk_open(&s.client, a, FX_Z63_MENU_BINDING, FX_Z63_MENU_VERSION);
    case REGISTER:
        return menu(a, FX_Z63_MENU2_REGISTER, &rows[s.at_row], sizeof rows[0]);
    case LIST:
        return labels(a, s.at_row);
    case POLL: {
        FxZ63MenuHandle h = {s.row[s.poll_which], 0u};
        return menu(a, FX_Z63_MENU2_EVENT, &h, sizeof h);
    }
    case CFG_BIND:
        return fx_sdk_open(&s.client, a, Z502_CFG_BINDING, Z502_CFG_VERSION);
    case CFG_ROPEN:
    case CFG_WOPEN:
        r.mode = s.phase == CFG_ROPEN ? FX_FILE_READ_ONLY : FX_FILE_WRITE_TRUNCATE;
        z502_cfg_name(&r, CFG_NAME);
        return call(a, s.cfg, FX_FILE_OPEN, &r, sizeof r);
    case CFG_READ:
        r.handle = s.cfg_file;
        r.bytes = Z502_CFG_BYTES + 1u;
        return call(a, s.cfg, FX_FILE_READ, &r, sizeof r);
    case CFG_WRITE: {
        Z502CfgWrite w = {0};
        w.req.handle = s.cfg_file;
        w.req.bytes = Z502_CFG_BYTES;
        z502_cfg_encode(w.record, CFG_NAME, s.store.part[BG], s.store.part[BG] ? s.store_crc : 0u,
                        s.store.part[PAL] | s.store.part[FONT] << 8 | s.store.part[NUMS] << 12 |
                        s.store.part[LINES] << 16 | (s.autos ? 0u : (uint32_t)AUTO_OFF) << 20 | s.store_tries << 24);
        return call(a, s.cfg, FX_FILE_WRITE, &w, sizeof w);
    }
    case CFG_RCLOSE:
    case CFG_WCLOSE:
        r.handle = s.cfg_file;
        return call(a, s.cfg, FX_FILE_CLOSE, &r, sizeof r);
    case THEME_BIND:
        return fx_sdk_open(&s.client, a, PORT_THEME_SERVICE, PORT_THEME_VERSION);
    case QUERY:
    case VERIFY:
    case SWEEP:
    case LOOK:
        return call(a, s.theme, PORT_THEME_QUERY, 0, 0u);
    case TELL:
        return call(a, s.theme, PORT_THEME_NOTE, &s.told, sizeof s.told);
    case FILE_BIND:
        return fx_sdk_open(&s.client, a, "z63.file", 1u);
    case OPEN:
        r.mode = FX_FILE_READ_ONLY;
        z502_cfg_name(&r, path_of(s.at_file));
        return call(a, s.files, FX_FILE_OPEN, &r, sizeof r);
    case READ_HEADER:
    case READ_ITEM:
    case EOF_CHECK:
        r.handle = s.file;
        r.bytes = wanted();
        return call(a, s.files, FX_FILE_READ, &r, sizeof r);
    case BEGIN_TX: {
        PortThemeBegin b = {.key = s.expected,
                            .icons = (with_icons() ? ICON_COUNT : 0u) + (s.target.part[LINES] ? s.info[FILE_LINES].count : 0u),
                            .data_bytes = (s.target.part[BG] ? RGB_BYTES : 0u) + (with_icons() ? ICON_BYTES : 0u) +
                                          (s.target.part[LINES] ? s.info[FILE_LINES].room : 0u)};
        format_name(b.name, &s.target);
        return call(a, s.theme, PORT_THEME_BEGIN, &b, sizeof b);
    }
    case COLOURS_ACCENT:
        return call(a, s.theme, PORT_THEME_COLOURS, &s.col_msg, build_accent(s.target.part[PAL]));
    case COLOURS_CHROME:
        return call(a, s.theme, PORT_THEME_COLOURS, &s.col_msg, build_chrome(s.target.part[PAL], s.target.part[BG]));
    case ICONS: {
        PortThemeIcon icon = {.transaction = s.tx, .icon = icons[s.icon].number,
                              .first = {(uintptr_t)(icon_data + icons[s.icon].at), icons[s.icon].bytes, 0u},
                              .bytes = icons[s.icon].bytes, .crc = icons[s.icon].crc};
        return call(a, s.theme, PORT_THEME_ICON, &icon, sizeof icon);
    }
    case BACKGROUND: {
        PortThemeBackground bg = {.transaction = s.tx, .part = PORT_THEME_PICTURE_PIXELS,
                                  .bytes = RGB_BYTES, .crc = s.info[FILE_BG].crc};
        return call(a, s.theme, PORT_THEME_BACKGROUND, &bg, sizeof bg);
    }
    case FONT_LIST: {
        struct { uint64_t transaction; uint32_t count, reserved; PortThemeFontUse font[FILES_ALL - FILE_FONT]; } f =
            {.transaction = s.tx};
        for (uint32_t i = FILE_FONT; i < FILES_ALL; ++i)
            if (needed(i)) f.font[f.count++] = (PortThemeFontUse){files[i].font, 0u, s.info[i].size, s.info[i].crc};
        return call(a, s.theme, PORT_THEME_FONTS, &f, 16u + f.count * (uint32_t)sizeof f.font[0]);
    }
    case FONT_DATA: {
        PortThemeFont f = {.transaction = s.tx, .entry = font_entry(s.at_file)};
        return call(a, s.theme, PORT_THEME_FONT, &f, sizeof f);
    }
    case SEND_ITEM: {
        if (s.at_file == FILE_LINES) {
            const uint8_t *p = s.buffer + s.at;
            PortThemeIcon icon = {.transaction = s.tx, .icon = z502_cfg_get32(p), .mask = 1u,
                                  .first = {(uintptr_t)(p + RECORD_HEAD), z502_cfg_get32(p + 4), 0u},
                                  .bytes = z502_cfg_get32(p + 4), .crc = z502_cfg_get32(p + 8)};
            return call(a, s.theme, PORT_THEME_ICON, &icon, sizeof icon);
        }
        PortThemeData d = {.transaction = s.tx, .piece = {(uintptr_t)s.buffer, s.have, 0u}};
        return call(a, s.theme, PORT_THEME_DATA, &d, sizeof d);
    }
    case CLOSE_FILE:
        r.handle = s.file;
        return call(a, s.files, FX_FILE_CLOSE, &r, sizeof r);
    case RELEASE_FILE:
        return release(a, s.files);
    case COMMIT_TX:
    case ABORT_TX: {
        PortThemeEnd end = {s.tx};
        return call(a, s.theme, s.phase == COMMIT_TX ? PORT_THEME_COMMIT : PORT_THEME_ABORT,
                    &end, sizeof end);
    }
    case REVERT:
        return call(a, s.theme, PORT_THEME_REVERT, 0, 0u);
    case THEME_RELEASE:
        return release(a, s.theme);
    }
    return FX_STATE;
}

static void show(enum Phase after) {
    s.phase = LIST;
    s.at_row = 0u;
    s.after_list = after;
    s.after_poll = POLL;
}

static void choose(const Choice *target, uint32_t busy_row);
static void next_file(void);

/* the note for the Port's report: what the last answer was to */
static void note_down(uint32_t what) {
    static const char steps[][12] = {
        [THEME_BIND] = "service", [QUERY] = "query", [FILE_BIND] = "files", [OPEN] = "open", [READ_HEADER] = "header",
        [BEGIN_TX] = "begin", [COLOURS_ACCENT] = "colours", [COLOURS_CHROME] = "colours", [ICONS] = "icons",
        [BACKGROUND] = "picture", [FONT_LIST] = "fonts", [FONT_DATA] = "font", [READ_ITEM] = "read", [SEND_ITEM] = "send",
        [EOF_CHECK] = "end of file", [CLOSE_FILE] = "close", [COMMIT_TX] = "commit", [VERIFY] = "verify",
        [CFG_WOPEN] = "settings", [CFG_WCLOSE] = "settings", [LOOK] = "look"};
    if (s.tell) return;                             /* the first reason, not what followed from it */
    s.told = (PortThemeNote){.what = what, .restore = s.restoring, .attempt = s.attempt, .pauses = s.paused};
    s.tell = 1u;
    if (what == PORT_THEME_NOTE_SHOWN) {
        static const char twice[] = "read twice";
        if (s.reread) __builtin_memcpy(s.told.step, twice, sizeof twice);
        return;
    }
    s.told.result = s.answer.result;
    s.told.why = s.answer.why;
    s.told.at = s.sent + s.have;
    if (s.answer.phase < sizeof steps / sizeof *steps)
        for (uint32_t i = 0u; i + 1u < sizeof s.told.step; ++i) s.told.step[i] = steps[s.answer.phase][i];
    if (s.at_file < FILES_ALL && needed(s.at_file)) {
        const char *path = path_of(s.at_file);
        for (uint32_t i = 0u; path[i] && i + 1u < sizeof s.told.file; ++i) s.told.file[i] = path[i];
    }
}

/* the settings file: this look, and how many starts did not get through */
static void save(const Choice *look, uint32_t crc, uint32_t tries) {
    s.store = *look;
    s.store_crc = crc;
    s.store_tries = tries;
    s.unsaved = 0u;
    s.phase = CFG_WOPEN;
}

static void advance(void) {
    if (s.tx && s.next != DO_COMMIT && s.next != NEXT_FILE) s.phase = ABORT_TX;
    else if (s.file) s.phase = CLOSE_FILE;
    else if (s.next == NEXT_FILE) next_file();
    else if (s.files) s.phase = RELEASE_FILE;
    else if (s.next == DO_COMMIT) {
        if (s.restoring && !(s.tries & 1u)) save(&s.saved, s.saved_crc, s.tries + 1u);     /* then the commit */
        else s.phase = COMMIT_TX;
    }
    else if (s.next == DO_REVERT) s.phase = REVERT;
    else if (s.next == READ_AGAIN) { const Choice c = s.queued; choose(&c, s.queued_row); }
    else if (s.next == SWITCH_TO) { const Choice c = s.queued; s.restoring = s.tell = 0u; choose(&c, s.queued_row); }
    else if (s.tell && s.theme) {
        if (s.told.what == PORT_THEME_NOTE_FAILED && s.restoring && s.again && s.autos) s.told.what = PORT_THEME_NOTE_AGAIN;
        s.phase = TELL;
    } else {
        const int again = s.restoring && s.next == RETURN_MENU && s.note != FINE && s.again && s.autos;
        s.restoring = s.tell = 0u;
        if (again) {
            --s.again;
            s.wait = AGAIN_WAIT;
            s.note = NOT_YET;
        }
        const uint32_t due = s.next == SAVE_CHOICE || s.unsaved || (again ? s.tries & 1u : s.tries);
        if (due && s.cfg) {
            if (s.next == SAVE_CHOICE) save(&s.active, s.bg_crc, 0u);
            else save(&s.saved, s.saved_crc, 0u);
        } else {
            if (due) s.note = NOT_SAVED;
            s.unsaved = s.tries = 0u;
            show(POLL);
        }
    }
}

static void fail(enum Note note) {
    note_down(PORT_THEME_NOTE_FAILED);
    s.note = note;
    s.next = RETURN_MENU;
    advance();
}

/* What came from the card is not right. The file may still be: the whole look is read once more, at once. */
static void misread(enum Note note) {
    if (s.reread) { fail(note); return; }
    s.queued = s.target;
    s.queued_row = s.busy_row;
    s.next = READ_AGAIN;
    advance();
}

/* The next file of the look: in the first round its header is read, in the second its data is sent. A font that the
 * Port still has is not read again. */
static void next_file(void) {
    for (; s.at_file < FILES_ALL; ++s.at_file) {
        if (!needed(s.at_file)) continue;
        if (s.sending && s.at_file >= FILE_FONT) {
            if (!s.fonts_known) { s.phase = FONT_LIST; return; }
            if (!(s.fonts_wanted >> font_entry(s.at_file) & 1u)) continue;
        }
        s.sent = s.have = s.at = s.count = s.reads = 0u;
        s.crc = UINT32_MAX;
        s.phase = s.files ? OPEN : FILE_BIND;
        return;
    }
    if (s.sending) { s.next = DO_COMMIT; advance(); return; }
    s.expected = full_key(&s.target, s.info[FILE_BG].crc);
    s.phase = BEGIN_TX;
}

/* the colours and tab icons are in, or there are none: the files, or the end */
static void rest(void) {
    s.sending = 1u;
    s.at_file = 0u;
    s.next = NEXT_FILE;
    advance();
}

static void file_done(void) {
    if (s.sending) s.done += s.info[s.at_file].size;
    ++s.at_file;
    s.next = NEXT_FILE;
    advance();
}

static void choose(const Choice *target, uint32_t busy_row) {
    s.target = *target;
    s.busy_row = busy_row;
    s.reread = s.next == READ_AGAIN;
    s.next = RETURN_MENU;
    s.note = FINE;
    s.wait = s.tell = s.paused = s.waiting = 0u;
    s.looked = 0u;
    if (!s.restoring) s.attempt = 1u;
    if (!any(&s.target)) {
        if (any(&s.active)) s.next = DO_REVERT;
        else if (any(&s.saved)) s.next = SAVE_CHOICE;
        advance();
        return;
    }
    s.at_file = s.sending = s.fonts_known = s.fonts_wanted = s.total = s.done = s.progress = 0u;
    __builtin_memset(s.info, 0, sizeof s.info);
    for (uint32_t i = 0u; i < FILES_ALL; ++i) if (needed(i)) s.note = LOADING;
    show(s.theme ? QUERY : THEME_BIND);
}

static int header_ok(void) {
    const uint8_t *p = s.buffer;
    const uint32_t f = s.at_file;
    for (uint32_t i = 0u; i < 8u; ++i) if (p[i] != (uint8_t)files[f].magic[i]) return 0;
    const uint32_t a = z502_cfg_get32(p + 8), b = z502_cfg_get32(p + 12), size = z502_cfg_get32(p + 16), crc = z502_cfg_get32(p + 20);
    if (!crc || z502_cfg_get32(p + 24) || z502_cfg_get32(p + 28)) return 0;
    if (f == FILE_BG) {
        if (a != W || b != H || size != RGB_BYTES) return 0;
    } else if (f == FILE_LINES) {
        if (!a || a > LINES_MAX || b > LINES_ROOM || size > LINES_FILE || size < a * (RECORD_HEAD + PNG_MIN)) return 0;
    } else if (a != files[f].font || b || size < FONT_BYTES_MIN || size > FONT_BYTES_MAX) return 0;
    if (s.sending)      /* the same file as in the first round */
        return a == s.info[f].count && b == s.info[f].room && size == s.info[f].size && crc == s.info[f].crc;
    s.info[f].count = a; s.info[f].room = b; s.info[f].size = size; s.info[f].crc = crc;
    s.total += size;
    return 1;
}

/* A complete icon in the buffer is sent from there. Else the start of the next one moves to the front and the rest is
 * read. The Port checks the PNG itself. */
static void next_icon(void) {
    const uint32_t left = s.have - s.at;
    const uint8_t *p = s.buffer + s.at;
    if (left >= RECORD_HEAD) {
        const uint32_t number = z502_cfg_get32(p), bytes = z502_cfg_get32(p + 4);
        if (bytes < PNG_MIN || bytes > PNG_MAX || number >= CAMERA_ICONS || z502_cfg_get32(p + 12) ||
            (s.count && number <= s.last) || s.count >= s.info[FILE_LINES].count) { misread(FORMAT); return; }
        if (left >= RECORD_HEAD + ((bytes + 3u) & ~3u)) { s.last = number; s.phase = SEND_ITEM; return; }
    }
    s.sent += s.at;
    for (uint32_t i = 0u; i < left; ++i) s.buffer[i] = p[i];
    s.have = left;
    s.at = 0u;
    s.phase = READ_ITEM;
    if (s.sent + left == s.info[FILE_LINES].size) {
        if (left || s.count != s.info[FILE_LINES].count) misread(FORMAT);
        else s.phase = EOF_CHECK;
    }
}

static void receive(const FxServiceReply *r) {
    if (r->result != FX_OK || ++s.reads > READ_LIMIT) { misread(CARD); return; }
    if (s.phase == EOF_CHECK) {
        if (r->bytes || ~s.crc != s.info[s.at_file].crc) fail(FORMAT);          /* the sum was right: the file is too long */
        else file_done();
        return;
    }
    if (!r->bytes || r->bytes > wanted()) { misread(FORMAT); return; }
    __builtin_memcpy(s.buffer + s.have, r->data, r->bytes);
    s.have += r->bytes;
    if (s.phase == READ_HEADER) {
        if (s.have < HEADER) return;
        if (!header_ok()) { misread(FORMAT); return; }
        s.have = 0u;
        if (!s.sending) file_done();
        else s.phase = s.at_file == FILE_BG ? BACKGROUND : s.at_file == FILE_LINES ? READ_ITEM : FONT_DATA;
        return;
    }
    for (uint32_t i = 0u; i < r->bytes; ++i) {
        s.crc ^= r->data[i];
        for (uint32_t k = 0u; k < 8u; ++k)
            s.crc = (s.crc >> 1) ^ ((s.crc & 1u) ? UINT32_C(0xedb88320) : 0u);
    }
    if (!wanted()) {
        if (s.sent + s.have == s.info[s.at_file].size && ~s.crc != s.info[s.at_file].crc) misread(FORMAT);
        else if (s.at_file == FILE_LINES) next_icon();
        else s.phase = SEND_ITEM;
    }
}

/* the list shows how far it is, and a look at all rows lets another choice in */
static void progress(void) {
    const uint32_t stage = s.total ? 4u * (s.done + s.sent) / s.total : 0u;
    if (stage <= s.progress || stage > 3u) return;
    const enum Phase after = s.phase;
    s.progress = stage;
    s.polls = ROWS;
    show(POLL);
    s.after_poll = after;
}

/* The saved look comes back once after start, if the user wants that and the last time went well. */
static void restore(void) {
    s.busy_row = AUTO;
    if (s.tries & 1u) {
        s.note = SKIPPED;
        if (s.tries == 3u) s.autos = 0u;
        s.tries = s.tries == 1u ? 2u : 0u;
        save(&s.saved, s.saved_crc, s.tries);
    } else {
        s.restoring = 1u;
        ++s.attempt;
        const Choice c = s.saved;
        choose(&c, AUTO);
    }
}

static void consume_poll(const FxServiceReply *r) {
    const uint32_t row = s.poll_which;
    const int idle = s.after_poll == POLL;
    s.poll_which = (row + 1u) % ROWS;
    if (idle) {
        s.phase = POLL;
        if (s.theme && ++s.idle >= SWEEP_EVERY) { s.idle = 0u; s.phase = SWEEP; }
    } else s.phase = --s.polls ? POLL : s.after_poll;
    if (r->result != FX_OK || r->bytes != sizeof(FxZ63Menu2Event)) {
        if (idle && s.wait && !--s.wait) restore();
        return;
    }
    FxZ63Menu2Event ev;
    __builtin_memcpy(&ev, r->data, sizeof ev);
    if (ev.event != 1u || ev.reserved || ev.handle != s.row[row] || ev.value >= options[row]) return;
    if (row == AUTO) {
        if (ev.value == s.autos) return;
        s.autos = ev.value;
        s.unsaved = 1u;
        s.wait = 0u;
        if (!idle) return;                      /* saved with the look that is being loaded */
        s.busy_row = AUTO;
        s.note = FINE;
        s.next = RETURN_MENU;
        advance();
        return;
    }
    Choice c = idle ? s.active : s.target;
    if (!idle && c.part[row] == ev.value) return;
    c.part[row] = ev.value;
    if (idle) {
        /* What is shown and saved already is not loaded again. */
        if (s.active.part[row] != ev.value || s.saved.part[row] != ev.value || s.note != FINE) choose(&c, row);
    } else {
        s.queued = c;
        s.queued_row = row;
        s.next = SWITCH_TO;
        advance();
    }
}

static void consume_query(const FxServiceReply *r) {
    PortThemeInfo info = {0};
    if (r->result == FX_OK && r->bytes == sizeof info)
        __builtin_memcpy(&info, r->data, sizeof info);
    int valid = info.abi == PORT_THEME_VERSION && info.bytes == sizeof info && !info.why;
    if (s.target.part[BG]) {
        valid = valid && info.picture_width == W && info.picture_height == H &&
                (info.parts & PORT_THEME_PART_BACKGROUND) && info.piece_max >= 4096u;
    }
    s.can_colour = (info.parts & PORT_THEME_PART_COLOURS) && info.colours >= 555u;
    s.can_icons = (info.parts & PORT_THEME_PART_ICONS) && info.icons == CAMERA_ICONS &&
                  info.icon_table_crc == UINT32_C(0x06e7335a);
    if (s.target.part[FONT] || s.target.part[NUMS])
        valid = valid && (info.parts & PORT_THEME_PART_FONTS) && info.fonts == CAMERA_FONTS && info.piece_max >= 4096u;
    if (s.target.part[LINES]) valid = valid && s.can_icons && info.piece_max >= 4096u;
    if (s.target.part[PAL]) valid = valid && s.can_colour && info.gradient_colours >= 24u;
    const int ours = any(&s.active) &&
                     info.look == PORT_THEME_LOOK_THEME && info.key == s.key;
    if (s.phase == VERIFY) {
        if (!valid || info.look != PORT_THEME_LOOK_THEME || info.key != s.expected) {
            note_down(PORT_THEME_NOTE_FAILED);
            s.note = FAILED;
            s.next = DO_REVERT;
        } else {
            note_down(PORT_THEME_NOTE_SHOWN);
            s.active = s.target;
            s.bg_crc = s.target.part[BG] ? s.info[FILE_BG].crc : 0u;
            s.key = s.expected;
            s.note = FINE;
            s.next = SAVE_CHOICE;
        }
        advance();
    } else if (!valid || (info.look != PORT_THEME_LOOK_STOCK && !ours)) {
        fail(NO_PORT);
    } else {
        if (info.look == PORT_THEME_LOOK_STOCK) {
            s.active = (Choice){0};
            s.bg_crc = s.key = 0u;
        } else if (s.active.part[BG] && s.target.part[BG]) {
            /* Free the active wallpaper before allocating the next one to halve peak RAM. */
            s.queued = s.target;
            s.queued_row = s.busy_row;
            s.next = SWITCH_TO;
            s.phase = REVERT;
            return;
        }
        s.piece = info.piece_max < BUFFER ? info.piece_max : BUFFER;
        s.next = NEXT_FILE;
        advance();
    }
}

/* Photos have the card and the memory first. The menu's rows are asked meanwhile, so that another choice gets in. */
static void consume_look(const FxServiceReply *r) {
    PortThemeInfo info = {0};
    if (r->result == FX_OK && r->bytes == sizeof info) __builtin_memcpy(&info, r->data, sizeof info);
    if (info.photo_ms && info.photo_ms < QUIET_MS) {
        if (!s.waiting) ++s.paused;
        s.waiting = 1u;
        s.polls = ROWS;
        s.after_poll = LOOK;
        s.phase = POLL;
        return;
    }
    s.waiting = 0u;
    s.looked = s.now;
    s.phase = s.look_after;
}

/* before a file is touched, and before the camera's tables are */
static void look_first(void) {
    const int card = s.phase == OPEN || s.phase == READ_HEADER || s.phase == READ_ITEM;
    const int last = s.restoring ? s.phase == CFG_WOPEN : s.phase == COMMIT_TX;
    if ((!card && !last) || s.retries || (s.looked && s.now - s.looked < LOOK_MS)) return;
    s.look_after = s.phase;
    s.phase = LOOK;
}

static int consume(const FxServiceReply *r) {
    if (r->result == FX_BUSY && s.retries++ < RETRIES) return 1;
    s.retries = 0u;
    s.answer.phase = s.phase;
    s.answer.result = r->result;
    s.answer.why = r->result != FX_OK ? (uint32_t)r->value[1] :
                   s.phase == COMMIT_TX ? (uint32_t)(r->value[0] << 8 | r->value[1]) : 0u;       /* what was left out, and why */
    const int ok = r->result == FX_OK;
    const uint64_t v = r->value[0];
    const int theme_phase =
        s.phase == QUERY || s.phase == VERIFY || s.phase == BEGIN_TX ||
        s.phase == COLOURS_ACCENT || s.phase == COLOURS_CHROME || s.phase == ICONS ||
        s.phase == BACKGROUND || s.phase == FONT_LIST || s.phase == FONT_DATA ||
        s.phase == SEND_ITEM || s.phase == COMMIT_TX || s.phase == ABORT_TX ||
        s.phase == REVERT || s.phase == SWEEP || s.phase == LOOK || s.phase == TELL;
    const int theme_non_tx =
        s.phase == QUERY || s.phase == VERIFY || s.phase == BEGIN_TX ||
        s.phase == REVERT || s.phase == SWEEP || s.phase == LOOK || s.phase == TELL;
    if (s.theme && theme_phase &&
        (r->result == FX_INTERRUPTED || (r->result == FX_STALE && theme_non_tx))) {
        s.tx = 0u;
        s.phase = THEME_RELEASE;
        return 1;
    }
    switch (s.phase) {
    case MENU_BIND:
        if (!ok || !v) return 0;
        s.menu = v;
        s.phase = REGISTER;
        break;
    case REGISTER:
        if (!ok || !v || v > UINT32_MAX) return 0;
        s.row[s.at_row] = (uint32_t)v;
        if (++s.at_row == ROWS) show(CFG_BIND);
        break;
    case LIST:
        if (!ok) return 0;
        if (++s.at_row == ROWS) s.phase = s.after_list;
        break;
    case POLL:
        if (!ok && r->result != FX_EMPTY && r->result != FX_BUSY) return 0;
        consume_poll(r);
        break;
    case CFG_BIND:
        if (ok && v) { s.cfg = v; s.phase = CFG_ROPEN; }
        else show(POLL);
        break;
    case CFG_ROPEN:
        if (ok && v) { s.cfg_file = v; s.phase = CFG_READ; }
        else if (r->result == FX_EMPTY || ++s.cfg_tries >= CFG_TRIES) show(POLL);       /* no file, or none to be had */
        break;
    case CFG_READ: {
        uint32_t words[3];
        if (ok && z502_cfg_decode(r->data, r->bytes, CFG_NAME, words)) {
            const uint32_t w = words[2];
            const Choice c = {{words[0], w & 255u, w >> 8 & 15u, w >> 12 & 15u, w >> 16 & 15u}};
            uint32_t good = !!words[0] == !!words[1] && (w >> 20 & 15u) <= AUTO_OFF && w >> 24 < 4u;
            for (uint32_t i = 0u; i < PARTS; ++i) good &= c.part[i] < options[i];
            if (good) {
                s.saved = c;
                s.saved_crc = words[1];
                s.autos = (w >> 20 & 15u) != AUTO_OFF;
                s.tries = w >> 24;
            }
        }
        s.phase = CFG_RCLOSE;
        break;
    }
    case CFG_RCLOSE:
        s.cfg_file = 0u;
        if (!ok) { s.saved = (Choice){0}; s.saved_crc = s.tries = 0u; s.autos = 1u; }
        if (s.autos && any(&s.saved)) { s.wait = AUTO_WAIT; s.again = AGAIN; }
        else s.tries = 0u;
        show(POLL);
        break;
    case CFG_WOPEN:
        if (ok && v) { s.cfg_file = v; s.phase = CFG_WRITE; }
        else if (s.restoring) fail(NOT_SAVED);
        else { s.note = NOT_SAVED; s.wait = s.tries = 0u; show(POLL); }
        break;
    case CFG_WRITE:
        s.pending_save = ok && v == Z502_CFG_BYTES;
        s.phase = CFG_WCLOSE;
        break;
    case CFG_WCLOSE:
        s.cfg_file = 0u;
        if (ok && s.pending_save) {
            s.saved = s.store;
            s.saved_crc = s.store_crc;
            s.tries = s.store_tries;
            if (s.restoring) { s.phase = COMMIT_TX; break; }
            s.tries = 0u;                       /* written, and of no more use until the next start */
        } else if (s.restoring) { fail(NOT_SAVED); break; }
        else {
            s.saved = (Choice){0};
            s.note = NOT_SAVED;
            s.saved_crc = s.tries = s.wait = 0u;
        }
        show(POLL);
        break;
    case THEME_BIND:
        if (ok && v) { s.theme = v; s.phase = QUERY; }
        else fail(NO_PORT);
        break;
    case QUERY:
    case VERIFY:
        consume_query(r);
        break;
    case FILE_BIND:
        if (ok && v) { s.files = v; s.phase = OPEN; }
        else fail(CARD);
        break;
    case OPEN:
        if (ok && v) { s.file = v; s.phase = READ_HEADER; }
        else fail(CARD);
        break;
    case READ_HEADER:
    case READ_ITEM:
    case EOF_CHECK:
        receive(r);
        break;
    case BEGIN_TX:
        if (ok && v) {
            s.tx = v;
            if (s.target.part[PAL]) s.phase = COLOURS_ACCENT;
            else if (s.target.part[BG] && s.can_colour) s.phase = COLOURS_CHROME;
            else rest();
        } else fail(FAILED);
        break;
    case COLOURS_ACCENT:
        if (ok) s.phase = COLOURS_CHROME;
        else fail(FAILED);
        break;
    case COLOURS_CHROME:
        if (!ok) { fail(FAILED); break; }
        s.icon = 0u;
        if (with_icons()) s.phase = ICONS;
        else rest();
        break;
    case ICONS:
        if (!ok || v) { fail(FAILED); break; }
        if (++s.icon < ICON_COUNT) break;
        rest();
        break;
    case BACKGROUND:
        if (ok && v == RGB_BYTES) s.phase = READ_ITEM;
        else fail(FAILED);
        break;
    case FONT_LIST:
        /* a bit for each font whose data it wants; the others it still has, or leaves out, which COMMIT tells */
        if (!ok || v >> font_entry(FILES_ALL)) { fail(FAILED); break; }
        s.fonts_known = 1u;
        s.fonts_wanted = (uint32_t)v;
        next_file();
        break;
    case FONT_DATA:
        if (ok && v == s.info[s.at_file].size) s.phase = READ_ITEM;
        else if (ok && !v && !s.restoring) file_done();         /* no memory for it: COMMIT tells */
        else fail(FAILED);
        break;
    case SEND_ITEM: {
        if (s.at_file == FILE_LINES) {
            if (r->result == FX_INTEGRITY) { misread(FAILED); break; }
            if (!ok || v) { fail(FAILED); break; }
            s.at += RECORD_HEAD + ((z502_cfg_get32(s.buffer + s.at + 4u) + 3u) & ~3u);
            ++s.count;
            next_icon();
            if (s.phase == READ_ITEM) progress();
            break;
        }
        if (!ok || v != s.info[s.at_file].size - s.sent - s.have) { fail(FAILED); break; }
        s.sent += s.have;
        s.have = 0u;
        s.phase = v ? READ_ITEM : EOF_CHECK;
        if (v) progress();
        break;
    }
    case CLOSE_FILE:
        s.file = 0u;
        if (!ok) fail(CARD);
        else advance();
        break;
    case RELEASE_FILE:
        if (!ok) return 0;
        s.files = 0u;
        advance();
        break;
    case COMMIT_TX:
        if (!ok) { fail(FAILED); break; }
        s.tx = 0u;
        if (v || r->value[1]) { note_down(PORT_THEME_NOTE_FAILED); s.note = FAILED; s.next = DO_REVERT; advance(); }
        else s.phase = VERIFY;
        break;
    case ABORT_TX:
        if (!ok && r->result != FX_STALE) return 0;
        s.tx = 0u;
        advance();
        break;
    case REVERT:
        if (!ok) return 0;
        s.active = (Choice){0};
        s.bg_crc = s.key = 0u;
        if (s.next != SWITCH_TO)
            s.next = any(&s.target) ? RETURN_MENU : SAVE_CHOICE;
        advance();
        break;
    case THEME_RELEASE:
        s.theme = 0u;
        s.tx = 0u;
        s.active = (Choice){0};
        s.bg_crc = s.key = 0u;
        if (!any(&s.target)) { s.next = SAVE_CHOICE; s.note = FINE; advance(); }
        else fail(NO_PORT);
        break;
    case SWEEP:
        s.phase = POLL;
        break;
    case LOOK:
        consume_look(r);
        break;
    case TELL:                                  /* a Port without a report says no, which is as good */
        s.tell = 0u;
        advance();
        break;
    }
    return 1;
}

static FxResult stop(const FxServiceModule *a) {
    s.client.pending = 0u;
    if (!s.stopping) {
        s.stopping = 1u;
        if (s.phase == RELEASE_FILE) s.files = 0u;
        if (s.theme && (any(&s.active) || s.tx || s.phase == VERIFY || s.phase == REVERT))
            return call(a, s.theme, PORT_THEME_REVERT, 0, 0u);
    }
    if (s.theme) { uint64_t h = s.theme; s.theme = 0u; return release(a, h); }
    if (s.file && s.phase != CLOSE_FILE) {
        FxFileRequest r = {.handle = s.file};
        s.file = 0u;
        return call(a, s.files, FX_FILE_CLOSE, &r, sizeof r);
    }
    if (s.files) { uint64_t h = s.files; s.files = 0u; return release(a, h); }
    if (s.cfg_file && s.phase != CFG_RCLOSE && s.phase != CFG_WCLOSE) {
        FxFileRequest r = {.handle = s.cfg_file};
        s.cfg_file = 0u;
        return call(a, s.cfg, FX_FILE_CLOSE, &r, sizeof r);
    }
    if (s.cfg) { uint64_t h = s.cfg; s.cfg = 0u; return release(a, h); }
    if (s.menu) { uint64_t h = s.menu; s.menu = 0u; return release(a, h); }
    return fx_sdk_submit(&s.client, a, FX_S_EVENT, 0, 0, 0u);
}

int fenestra_module_entry(const FxModuleServices *base) {
    if (!base || base->abi != FX_ABI || base->bytes != sizeof(FxServiceModule)) return 1;
    const FxServiceModule *a = (const FxServiceModule *)base;
    if (!a->exchange || a->service_abi != FX_SERVICE_ABI || !a->owner || !a->generation) return 2;
    if (!s.owner) { s.owner = a->owner; s.generation = a->generation; s.autos = 1u; }
    if (s.owner != a->owner || s.generation != a->generation) return 3;
    if (a->event == FX_EVENT_STOP || s.stopping) return stop(a) == FX_OK ? 0 : 4;
    s.now = a->time_ms;
    if (s.client.pending) {
        FxServiceReply reply;
        FxResult rc = fx_sdk_take(&s.client, a, &reply);
        if (rc == FX_BUSY) return 0;
        if (rc != FX_OK || !consume(&reply)) return 5;
    }
    look_first();
    return submit(a) == FX_OK ? 0 : 6;
}
