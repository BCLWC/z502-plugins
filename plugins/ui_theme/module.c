/* Menu backgrounds and global UI colour palettes, camera.ui.theme v1.
 * Only module-owned pixels and verified palette entries are passed to the Port.
 * The file stream is read-only and never contains a path or address. */
#include "fenestra_sdk.h"
#include "port_menu.h"
#include "port_ui_theme.h"
#include "../../common/cfg.h"

#define CFG_NAME "UITHEME.CFG"
enum {
    W = 720, H = 480, RGB_BYTES = W * H * 3, HEADER = 32,
    BUFFER = 4096, READ_LIMIT = 4096, RETRIES = 12,
    BG_OPTIONS = 4, PALETTES = 7,
    ACCENT_COUNT = 66, CHROME_COUNT = 67,
    PAL_KEY_BASE = 0x50414c00u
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
    uint32_t bright, sheen, mid, deep, dim_lo, dim_hi;
    int8_t tr, tg, tb;
} pal_choices[PALETTES] = {
    {"Stock",    u"默认黄 Stock",    0x000000u, 0x000000u, 0x000000u, 0x000000u, 0x000000u, 0x000000u,   0,  0,  0},
    {"Glacier",  u"青蓝 Glacier",    0x5ce1ffu, 0xb8f3ffu, 0x38c8f2u, 0x26b0e0u, 0x164e63u, 0x227899u,  -6,  2, 14},
    {"Mint",     u"青绿 Mint",       0x52e89bu, 0xadf7cfu, 0x32cf80u, 0x22b86cu, 0x155233u, 0x228050u,  -6, 10,  2},
    {"Coral",    u"赤红 Coral",      0xff858fu, 0xffc2c7u, 0xf56470u, 0xe8505eu, 0x6b2229u, 0xa33540u,  12, -5, -3},
    {"Violet",   u"星云 Violet",     0xc896ffu, 0xe6ceffu, 0xad70f5u, 0x9858e8u, 0x45266eu, 0x6e3fa8u,   6, -4, 14},
    {"Titanium", u"灰白 Titanium",   0xdce3ecu, 0xf5f8fcu, 0xbcc7d6u, 0xa4b2c4u, 0x474e59u, 0x707b8cu,  -2,  0,  4},
    {"Amber",    u"暖琥珀 Amber",    0xffb347u, 0xffd99eu, 0xf59528u, 0xe67e17u, 0x6b3c0du, 0xa85f16u,  10,  2, -7}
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

static const FxZ63Menu2Row row_pal = {
    .size = sizeof(FxZ63Menu2Row), .version = FX_Z63_MENU2_VERSION,
    .id = "z502_ui_palette", .place = FX_Z63_MENU_PLACE_CAT_SYSTEM,
    .control = FX_Z63_MENU2_CONTROL_LIST, .order = 89,
    .visible = 1u, .enabled = 1u,
    .title_zh = u"全局配色", .title_en = u"Global palette",
    .help_zh = u"选择后按 OK 确定", .help_en = u"Press OK to apply. Stock restores Nikon yellow."
};

static const FxZ63Menu2Row row_bg = {
    .size = sizeof(FxZ63Menu2Row), .version = FX_Z63_MENU2_VERSION,
    .id = "z502_ui_theme", .place = FX_Z63_MENU_PLACE_CAT_SYSTEM,
    .control = FX_Z63_MENU2_CONTROL_LIST, .order = 90,
    .visible = 1u, .enabled = 1u,
    .title_zh = u"菜单背景", .title_en = u"Menu background",
    .help_zh = u"选择后按 OK 确定", .help_en = u"Press OK to apply. Select Off to restore."
};

enum Phase {
    MENU_BIND, REGISTER_PAL, REGISTER_BG, LIST_PAL, LIST_BG, POLL,
    CFG_BIND, CFG_ROPEN, CFG_READ, CFG_RCLOSE, CFG_WOPEN, CFG_WRITE, CFG_WCLOSE,
    THEME_BIND, QUERY, FILE_BIND, OPEN, READ_HEADER, BEGIN_TX,
    COLOURS_ACCENT, COLOURS_CHROME, BACKGROUND,
    READ_RGB, SEND_RGB, EOF_CHECK, CLOSE_FILE, RELEASE_FILE,
    COMMIT_TX, VERIFY, ABORT_TX, REVERT, RELEASE_THEME
};
enum Note { FINE, LOADING, CARD, FORMAT, NO_PORT, FAILED, NOT_SAVED };
enum Next { RETURN_MENU, SAVE_CHOICE, SWITCH_TO, DO_COMMIT, DO_REVERT };

static struct {
    FxSdkClient client;
    uint32_t owner, generation, row_pal, row_bg, retries, stopping;
    uint64_t menu, cfg, cfg_file, theme, files, file, tx;
    enum Phase phase, after_list, after_poll;
    enum Next next;
    enum Note note;
    uint32_t active_bg, active_pal, bg_crc, key;
    uint32_t saved_bg, saved_pal, pending_save;
    uint32_t restoring, restore_wait, restore_tries, cfg_rd_tries;
    uint32_t target_bg, target_pal, queued_bg, queued_pal;
    uint32_t busy_row, queued_row, poll_which;
    uint32_t piece, file_crc, expected, crc, sent, have, reads, progress;
    PortThemeColours col_msg;
    uint8_t buffer[BUFFER];
} s;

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

static void format_name(char out[40], uint32_t bg, uint32_t pal) {
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < 40u; ++i) out[i] = 0;
    if (pal) {
        for (uint32_t i = 0u; pal_choices[pal].name[i] && n + 1u < 40u; ++i)
            out[n++] = pal_choices[pal].name[i];
    }
    if (bg && pal && n + 1u < 40u) out[n++] = '+';
    if (bg) {
        for (uint32_t i = 0u; bg_choices[bg].name[i] && n + 1u < 40u; ++i)
            out[n++] = bg_choices[bg].name[i];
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

static uint32_t build_chrome(uint32_t pal) {
    const int8_t tr = pal_choices[pal].tr, tg = pal_choices[pal].tg, tb = pal_choices[pal].tb;
    s.col_msg.transaction = s.tx;
    s.col_msg.reserved = 0u;
    for (uint32_t i = 0u; i < CHROME_COUNT; ++i) {
        uint8_t l = chrome_grays[i].luma;
        uint32_t rgb = ((uint32_t)tint_chan(l, tr) << 16) |
                       ((uint32_t)tint_chan(l, tg) << 8)  |
                        (uint32_t)tint_chan(l, tb);
        s.col_msg.colour[i] = (PortThemeColour){chrome_grays[i].idx, rgba_of(rgb, chrome_grays[i].alpha)};
    }
    s.col_msg.count = CHROME_COUNT;
    return 16u + 8u * CHROME_COUNT;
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

static FxResult labels(const FxServiceModule *a, uint32_t is_pal) {
    static const uint16_t notes[][9] = {
        u"", u"", u" 卡错误", u" 文件无效", u" 不可用", u" 失败", u" 未保存"
    };
    static const uint16_t pct[][8] = {u" 0%", u" 25%", u" 50%", u" 75%"};
    const uint32_t total  = is_pal ? PALETTES : BG_OPTIONS;
    const uint32_t active = is_pal ? s.active_pal : s.active_bg;
    const uint32_t saved  = is_pal ? s.saved_pal : s.saved_bg;
    const uint32_t target = is_pal ? s.target_pal : s.target_bg;
    const uint32_t show_note = (s.busy_row == is_pal) && (s.note != FINE);
    FxZ63Menu2ListChunk list = {
        .handle = is_pal ? s.row_pal : s.row_bg,
        .total = total, .count = total,
        .selected = active ? active : saved
    };
    for (uint32_t i = 0u; i < total; ++i) {
        uint16_t *t = list.labels[i];
        t[0] = i == active ? '*' : (i == saved && i ? '+' : ' ');
        if (show_note && i == target && i != active)
            t[0] = s.note == LOADING ? '>' : '!';
        t[1] = ' ';
        const uint16_t *src = is_pal ? pal_choices[i].label : bg_choices[i].label;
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
    uint32_t left = RGB_BYTES - s.sent;
    uint32_t n = (left < s.piece ? left : s.piece) - s.have;
    return n < FX_SERVICE_BYTES ? n : FX_SERVICE_BYTES;
}

static FxResult submit(const FxServiceModule *a) {
    FxFileRequest r = {0};
    switch (s.phase) {
    case MENU_BIND:
        return fx_sdk_open(&s.client, a, FX_Z63_MENU_BINDING, FX_Z63_MENU_VERSION);
    case REGISTER_PAL:
        return menu(a, FX_Z63_MENU2_REGISTER, &row_pal, sizeof row_pal);
    case REGISTER_BG:
        return menu(a, FX_Z63_MENU2_REGISTER, &row_bg, sizeof row_bg);
    case LIST_PAL:
        return labels(a, 1u);
    case LIST_BG:
        return labels(a, 0u);
    case POLL: {
        FxZ63MenuHandle h = {s.poll_which ? s.row_pal : s.row_bg, 0u};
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
        z502_cfg_encode(w.record, CFG_NAME, s.active_bg, s.active_bg ? s.bg_crc : 0u, s.active_pal);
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
        return call(a, s.theme, PORT_THEME_QUERY, 0, 0u);
    case FILE_BIND:
        return fx_sdk_open(&s.client, a, "z63.file", 1u);
    case OPEN:
        r.mode = FX_FILE_READ_ONLY;
        z502_cfg_name(&r, bg_choices[s.target_bg].path);
        return call(a, s.files, FX_FILE_OPEN, &r, sizeof r);
    case READ_HEADER:
    case READ_RGB:
    case EOF_CHECK:
        r.handle = s.file;
        r.bytes = wanted();
        return call(a, s.files, FX_FILE_READ, &r, sizeof r);
    case BEGIN_TX: {
        PortThemeBegin b = {.key = s.expected, .data_bytes = s.target_bg ? RGB_BYTES : 0u};
        format_name(b.name, s.target_bg, s.target_pal);
        return call(a, s.theme, PORT_THEME_BEGIN, &b, sizeof b);
    }
    case COLOURS_ACCENT:
        return call(a, s.theme, PORT_THEME_COLOURS, &s.col_msg, build_accent(s.target_pal));
    case COLOURS_CHROME:
        return call(a, s.theme, PORT_THEME_COLOURS, &s.col_msg, build_chrome(s.target_pal));
    case BACKGROUND: {
        PortThemeBackground bg = {.transaction = s.tx, .part = PORT_THEME_PICTURE_PIXELS,
                                  .bytes = RGB_BYTES, .crc = s.file_crc};
        return call(a, s.theme, PORT_THEME_BACKGROUND, &bg, sizeof bg);
    }
    case SEND_RGB: {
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
    case RELEASE_THEME:
        return release(a, s.theme);
    }
    return FX_STATE;
}

static void show(enum Phase after) {
    s.phase = LIST_PAL;
    s.after_list = after;
    s.after_poll = POLL;
}

static void choose(uint32_t target_bg, uint32_t target_pal, uint32_t busy_row);

static void advance(void) {
    if (s.tx && s.next != DO_COMMIT) s.phase = ABORT_TX;
    else if (s.file) s.phase = CLOSE_FILE;
    else if (s.files) s.phase = RELEASE_FILE;
    else if (s.next == DO_COMMIT) s.phase = COMMIT_TX;
    else if (s.next == DO_REVERT) s.phase = REVERT;
    else if (s.next == SWITCH_TO) choose(s.queued_bg, s.queued_pal, s.queued_row);
    else if (s.theme && !s.active_bg && !s.active_pal) s.phase = RELEASE_THEME;
    else if (s.next == SAVE_CHOICE && s.cfg) s.phase = CFG_WOPEN;
    else {
        if (s.next == SAVE_CHOICE) s.note = NOT_SAVED;
        show(POLL);
    }
}

static void fail(enum Note note) {
    s.restoring = s.restore_wait = s.restore_tries = 0u;
    s.note = note;
    s.next = RETURN_MENU;
    advance();
}

static void choose(uint32_t target_bg, uint32_t target_pal, uint32_t busy_row) {
    s.target_bg = target_bg;
    s.target_pal = target_pal;
    s.busy_row = busy_row;
    s.next = RETURN_MENU;
    s.note = FINE;
    if (!target_bg && !target_pal) {
        if (s.active_bg || s.active_pal) s.next = DO_REVERT;
        else if (s.saved_bg || s.saved_pal) s.next = SAVE_CHOICE;
        advance();
        return;
    }
    s.sent = s.have = s.reads = s.progress = s.file_crc = 0u;
    s.crc = UINT32_MAX;
    if (target_bg) s.note = LOADING;
    show(s.theme ? QUERY : THEME_BIND);
}

static int header_ok(void) {
    const uint8_t *p = s.buffer;
    const char magic[] = "Z50THM01";
    for (uint32_t i = 0u; i < 8u; ++i) if (p[i] != (uint8_t)magic[i]) return 0;
    s.file_crc = z502_cfg_get32(p + 20);
    s.expected = compute_key(s.target_bg, s.file_crc, s.target_pal);
    return s.file_crc && z502_cfg_get32(p + 8) == W && z502_cfg_get32(p + 12) == H &&
           z502_cfg_get32(p + 16) == RGB_BYTES && !z502_cfg_get32(p + 24) && !z502_cfg_get32(p + 28);
}

static void receive(const FxServiceReply *r) {
    if (r->result != FX_OK || ++s.reads > READ_LIMIT) { fail(CARD); return; }
    if (s.phase == EOF_CHECK) {
        if (r->bytes || ~s.crc != s.file_crc) { fail(FORMAT); return; }
        s.next = DO_COMMIT;
        advance();
        return;
    }
    if (!r->bytes || r->bytes > wanted()) { fail(FORMAT); return; }
    __builtin_memcpy(s.buffer + s.have, r->data, r->bytes);
    s.have += r->bytes;
    if (s.phase == READ_HEADER) {
        if (s.have < HEADER) return;
        if (!header_ok()) { fail(FORMAT); return; }
        s.have = 0u;
        s.phase = BEGIN_TX;
        return;
    }
    for (uint32_t i = 0u; i < r->bytes; ++i) {
        s.crc ^= r->data[i];
        for (uint32_t k = 0u; k < 8u; ++k)
            s.crc = (s.crc >> 1) ^ ((s.crc & 1u) ? UINT32_C(0xedb88320) : 0u);
    }
    if (!wanted()) {
        if (s.sent + s.have == RGB_BYTES && ~s.crc != s.file_crc) fail(FORMAT);
        else s.phase = SEND_RGB;
    }
}

static void consume_poll(const FxServiceReply *r) {
    enum Phase next = s.after_poll;
    s.poll_which ^= 1u;
    s.phase = next;
    if (r->result != FX_OK || r->bytes != sizeof(FxZ63Menu2Event)) {
        if (next == POLL && s.restoring && s.restore_wait && --s.restore_wait == 0u)
            choose(s.saved_bg, s.saved_pal, s.saved_bg ? 0u : 1u);
        return;
    }
    FxZ63Menu2Event ev;
    __builtin_memcpy(&ev, r->data, sizeof ev);
    if (ev.event != 1u || ev.reserved) return;
    uint32_t nbg, npal, row;
    if (ev.handle == s.row_pal && ev.value < PALETTES) {
        nbg = s.active_bg; npal = ev.value; row = 1u;
    } else if (ev.handle == s.row_bg && ev.value < BG_OPTIONS) {
        nbg = ev.value; npal = s.active_pal; row = 0u;
    } else return;
    s.restoring = s.restore_wait = s.restore_tries = 0u;
    if (next == POLL) choose(nbg, npal, row);
    else if (nbg != s.target_bg || npal != s.target_pal) {
        s.queued_bg = nbg;
        s.queued_pal = npal;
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
    if (s.target_bg) {
        valid = valid && info.picture_width == W && info.picture_height == H &&
                (info.parts & PORT_THEME_PART_BACKGROUND) && info.piece_max >= 4096u;
    }
    if (s.target_pal) {
        valid = valid && (info.parts & PORT_THEME_PART_COLOURS) &&
                info.colours >= 555u && info.gradient_colours >= 24u;
    }
    const int ours = (s.active_bg || s.active_pal) &&
                     info.look == PORT_THEME_LOOK_THEME && info.key == s.key;
    if (s.phase == VERIFY) {
        if (!valid || info.look != PORT_THEME_LOOK_THEME || info.key != s.expected) {
            s.restoring = s.restore_wait = s.restore_tries = 0u;
            s.note = FAILED;
            s.next = DO_REVERT;
        } else {
            s.active_bg = s.target_bg;
            s.active_pal = s.target_pal;
            if (s.target_bg) s.bg_crc = s.file_crc;
            else s.bg_crc = 0u;
            s.key = s.expected;
            s.note = FINE;
            s.next = s.restoring ? RETURN_MENU : SAVE_CHOICE;
            s.restoring = s.restore_wait = s.restore_tries = 0u;
        }
        advance();
    } else if (s.restoring && r->result == FX_OK && r->bytes == sizeof info &&
               info.abi == PORT_THEME_VERSION && info.bytes == sizeof info &&
               info.why == PORT_THEME_WHY_OTHER && s.restore_tries < 8u) {
        ++s.restore_tries;
        s.restore_wait = 4u;
        s.note = FINE;
        s.next = RETURN_MENU;
        advance();
    } else if (!valid || (info.look != PORT_THEME_LOOK_STOCK && !ours)) {
        fail(NO_PORT);
    } else {
        if (info.look == PORT_THEME_LOOK_STOCK) {
            s.active_bg = s.active_pal = s.bg_crc = s.key = 0u;
        } else if (s.active_bg && s.target_bg) {
            /* Free the active wallpaper before allocating the next one to halve peak RAM. */
            s.queued_bg = s.target_bg;
            s.queued_pal = s.target_pal;
            s.queued_row = s.busy_row;
            s.next = SWITCH_TO;
            s.phase = REVERT;
            return;
        }
        if (s.target_bg) {
            s.piece = info.piece_max < BUFFER ? info.piece_max : BUFFER;
            s.phase = FILE_BIND;
        } else {
            s.expected = compute_key(0u, 0u, s.target_pal);
            s.phase = BEGIN_TX;
        }
    }
}

static int consume(const FxServiceReply *r) {
    if (r->result == FX_BUSY && s.retries++ < RETRIES) return 1;
    s.retries = 0u;
    const int ok = r->result == FX_OK;
    const uint64_t v = r->value[0];
    switch (s.phase) {
    case MENU_BIND:
        if (!ok || !v) return 0;
        s.menu = v;
        s.phase = REGISTER_PAL;
        break;
    case REGISTER_PAL:
        if (!ok || !v || v > UINT32_MAX) return 0;
        s.row_pal = (uint32_t)v;
        s.phase = REGISTER_BG;
        break;
    case REGISTER_BG:
        if (!ok || !v || v > UINT32_MAX) return 0;
        s.row_bg = (uint32_t)v;
        show(CFG_BIND);
        break;
    case LIST_PAL:
        if (!ok) return 0;
        s.phase = LIST_BG;
        break;
    case LIST_BG:
        if (!ok) return 0;
        s.phase = s.after_list;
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
        if (ok && v) { s.cfg_file = v; s.cfg_rd_tries = 0u; s.phase = CFG_READ; }
        else if (r->result != FX_EMPTY && ++s.cfg_rd_tries < 4u) s.phase = CFG_ROPEN;
        else { s.cfg_rd_tries = 0u; show(POLL); }
        break;
    case CFG_READ: {
        uint32_t words[3];
        if (ok && z502_cfg_decode(r->data, r->bytes, CFG_NAME, words) &&
            words[0] < BG_OPTIONS && (!!words[0] == !!words[1]) && words[2] < PALETTES) {
            s.saved_bg = words[0];
            s.saved_pal = words[2];
        }
        s.phase = CFG_RCLOSE;
        break;
    }
    case CFG_RCLOSE:
        s.cfg_file = 0u;
        if (!ok) s.saved_bg = s.saved_pal = 0u;
        if (s.saved_bg || s.saved_pal) {
            s.restoring = 1u;
            s.restore_tries = 0u;
            s.restore_wait = 0u;
            choose(s.saved_bg, s.saved_pal, s.saved_bg ? 0u : 1u);
        } else {
            show(POLL);
        }
        break;
    case CFG_WOPEN:
        if (ok && v) { s.cfg_file = v; s.phase = CFG_WRITE; }
        else { s.note = NOT_SAVED; show(POLL); }
        break;
    case CFG_WRITE:
        s.pending_save = ok && v == Z502_CFG_BYTES;
        s.phase = CFG_WCLOSE;
        break;
    case CFG_WCLOSE:
        s.cfg_file = 0u;
        if (ok && s.pending_save) { s.saved_bg = s.active_bg; s.saved_pal = s.active_pal; }
        else { s.saved_bg = s.saved_pal = 0u; s.note = NOT_SAVED; }
        show(POLL);
        break;
    case THEME_BIND:
        if (ok && v) { s.theme = v; s.phase = QUERY; }
        else if (s.restoring && (r->result == FX_INTERRUPTED || r->result == FX_BUSY) &&
                 s.restore_tries < 8u) {
            ++s.restore_tries;
            s.restore_wait = 4u;
            s.note = FINE;
            s.next = RETURN_MENU;
            advance();
        } else fail(NO_PORT);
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
    case READ_RGB:
    case EOF_CHECK:
        receive(r);
        break;
    case BEGIN_TX:
        if (ok && v) {
            s.tx = v;
            s.phase = s.target_pal ? COLOURS_ACCENT : BACKGROUND;
        } else fail(FAILED);
        break;
    case COLOURS_ACCENT:
        if (ok) s.phase = COLOURS_CHROME;
        else fail(FAILED);
        break;
    case COLOURS_CHROME:
        if (!ok) { fail(FAILED); break; }
        if (s.target_bg) s.phase = BACKGROUND;
        else { s.next = DO_COMMIT; advance(); }
        break;
    case BACKGROUND:
        if (ok && v == RGB_BYTES) s.phase = READ_RGB;
        else fail(FAILED);
        break;
    case SEND_RGB: {
        if (!ok || v != RGB_BYTES - s.sent - s.have) { fail(FAILED); break; }
        s.sent += s.have;
        s.have = 0u;
        s.phase = v ? READ_RGB : EOF_CHECK;
        uint32_t stage = 4u * s.sent / RGB_BYTES;
        if (v && stage > s.progress) {
            s.progress = stage;
            show(POLL);
            s.after_poll = READ_RGB;
        }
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
        if (v || r->value[1]) {
            s.restoring = s.restore_wait = s.restore_tries = 0u;
            s.note = FAILED;
            s.next = DO_REVERT;
            advance();
        } else s.phase = VERIFY;
        break;
    case ABORT_TX:
        if (!ok && r->result != FX_STALE) return 0;
        s.tx = 0u;
        advance();
        break;
    case REVERT:
        if (!ok) return 0;
        s.active_bg = s.active_pal = s.bg_crc = s.key = 0u;
        if (s.next != SWITCH_TO)
            s.next = (s.target_bg || s.target_pal) ? RETURN_MENU : SAVE_CHOICE;
        advance();
        break;
    case RELEASE_THEME:
        if (!ok) return 0;
        s.theme = 0u;
        advance();
        break;
    }
    return 1;
}

static FxResult stop(const FxServiceModule *a) {
    s.client.pending = 0u;
    if (!s.stopping) {
        s.stopping = 1u;
        if (s.phase == RELEASE_THEME) s.theme = 0u;
        if (s.phase == RELEASE_FILE) s.files = 0u;
        if (s.theme && (s.active_bg || s.active_pal || s.tx || s.phase == VERIFY || s.phase == REVERT))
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
    if (!s.owner) { s.owner = a->owner; s.generation = a->generation; }
    if (s.owner != a->owner || s.generation != a->generation) return 3;
    if (a->event == FX_EVENT_STOP || s.stopping) return stop(a) == FX_OK ? 0 : 4;
    if (s.client.pending) {
        FxServiceReply reply;
        FxResult rc = fx_sdk_take(&s.client, a, &reply);
        if (rc == FX_BUSY) return 0;
        if (rc != FX_OK || !consume(&reply)) return 5;
    }
    return submit(a) == FX_OK ? 0 : 6;
}
