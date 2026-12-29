/* Drive the actual WLM entry and its copied request/reply protocol for both
 * global UI colour palettes and SD-card menu backgrounds.
 * Optional argv[1..3] are the three real FTH files in menu order. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../module.c"

enum { MENU = 1, CFG, FILES, THEME, ROW_FIRST = 11, ROW_BG = ROW_FIRST + BG, ROW_PAL = ROW_FIRST + PAL, ROW_FONT = ROW_FIRST + FONT,
       ROW_NUMS = ROW_FIRST + NUMS, ROW_LINES = ROW_FIRST + LINES, ROW_AUTO = ROW_FIRST + AUTO, LINE_COUNT = 90, NO_EVENT = 100, FONT_SIZE = 9001 };
#define FD UINT64_C(0x500000001)
#define TX UINT64_C(0x600000001)
static uint8_t image[HEADER + RGB_BYTES + 1u], font_images[5][HEADER + FONT_SIZE + 1u], line_image[HEADER + LINES_FILE];
#define font_image font_images[0]
static FxServiceExchange ex;
static FxServiceModule api;
static struct {
    uint8_t record[Z502_CFG_BYTES + 1u];
    uint32_t len, choice, choice_row, wrong, file_size, limit, position, max_piece;
    uint32_t ready, registered;                      /* a bit for each row */
    /* the fonts of a look: which file each entry is, 1 wanted 2 coming 3 there 9 left out; what the Port keeps */
    uint32_t font_count, font_of[5], font_state[5], font_now, font_sent, font_loads, font_live, font_kept[5], font_file, queries;
    uint32_t opens[FILES_ALL], lines_missing, bad_line, open_file, lines, line_bytes, line_file;
    uint32_t service_opens, reads, writes, commits, reverts, aborts;
    uint32_t goal, goal_data, offset, live, receiving, test_busy, held, cfg_handle, src_handle;
    uint32_t colour_batches, accent_count, chrome_count, icons;
    int no_fonts, fonts_full, font_no_memory, font_missing, no_icons, bad_icon, unsupported, no_colours, unavailable, missing, bad_ack, bad_commit, partial, mismatch, bad_close;
    int write_failed, write_close_failed, read_close_failed, writing, bad_colours;
    /* photos every 0.8 s between two times; card errors to come; the notes for the report */
    uint64_t shoot_from, shoot_to;
    uint32_t read_errors, notes, no_notes;
    uint32_t cfg_errors, cfg_opens;                           /* the settings file: errors to come, how often opened */
    uint32_t flips, flipped, flip_file, flip_at;              /* so often this byte of this file arrives wrong */
    PortThemeNote note[8];
    FxZ63Menu2ListChunk list[ROWS];
} m;

static uint32_t photo_ms(void) {
    const uint64_t now = api.time_ms;
    if (!m.shoot_from || now < m.shoot_from) return 0u;
    const uint64_t last = now < m.shoot_to ? now : m.shoot_to;
    return (uint32_t)(now - last + (last - m.shoot_from) % 800u + 1u);
}
/* The camera needs the card: nothing of ours may touch it. It takes the plugin half a second to notice. */
static void card_is_free(void) {
    assert(!m.shoot_from || api.time_ms < m.shoot_from + LOOK_MS + 200u || photo_ms() >= QUIET_MS);
}

static void init(void) {
    memset(&s, 0, sizeof s);
    memset(&ex, 0, sizeof ex);
    memset(&m, 0, sizeof m);
    m.choice = NO_EVENT;
    m.choice_row = ROW_BG;
    m.limit = FX_SERVICE_BYTES;
    m.file_size = HEADER + RGB_BYTES;
    m.font_file = HEADER + FONT_SIZE;
    m.max_piece = 65536u;
    api = (FxServiceModule){.base = {.abi = FX_ABI, .bytes = sizeof api}, .service_abi = FX_SERVICE_ABI,
                            .owner = 77u, .generation = 2u, .event = FX_EVENT_TICK, .exchange = &ex};
}

static void synthetic(uint32_t salt) {
    memset(image, 0, HEADER);
    memcpy(image, "Z50THM01", 8u);
    for (uint32_t i = 0u; i < RGB_BYTES; ++i) image[HEADER + i] = (uint8_t)(i * salt + i / W);
    z502_cfg_put32(image + 8, W);
    z502_cfg_put32(image + 12, H);
    z502_cfg_put32(image + 16, RGB_BYTES);
    z502_cfg_put32(image + 20, z502_cfg_crc32(image + HEADER, RGB_BYTES));
}

static void synthetic_fonts(void) {
    for (uint32_t f = 0u; f < 5u; ++f) {
        uint8_t *p = font_images[f];
        memset(p, 0, HEADER);
        memcpy(p, "Z50FNT01", 8u);
        memcpy(p + HEADER, "hif\1", 4u);
        for (uint32_t i = 4u; i < FONT_SIZE; ++i) p[HEADER + i] = (uint8_t)(i * 29u + i / 251u + f);
        z502_cfg_put32(p + 8, f ? 17u + f : 2u);
        z502_cfg_put32(p + 16, FONT_SIZE);
        z502_cfg_put32(p + 20, z502_cfg_crc32(p + HEADER, FONT_SIZE));
    }
}
#define synthetic_font synthetic_fonts

static void line_crc(void) {
    z502_cfg_put32(line_image + 20, z502_cfg_crc32(line_image + HEADER, z502_cfg_get32(line_image + 16)));
}

/* icons of all sizes, the smallest and the largest too */
static uint32_t line_size(uint32_t i) { return i == 40u ? PNG_MAX : i % 7u ? 57u + i * 11u : 57u; }
static void synthetic_lines(void) {
    uint8_t *p = line_image + HEADER;
    uint32_t room = 0u;
    memset(line_image, 0, sizeof line_image);
    for (uint32_t i = 0u; i < LINE_COUNT; ++i) {
        const uint32_t n = line_size(i);
        for (uint32_t k = 0u; k < n; ++k) p[RECORD_HEAD + k] = (uint8_t)(k * 13u + i);
        z502_cfg_put32(p, 700u + i * 3u);
        z502_cfg_put32(p + 4, n);
        z502_cfg_put32(p + 8, z502_cfg_crc32(p + RECORD_HEAD, n));
        p += RECORD_HEAD + ((n + 3u) & ~3u);
        room += (n + 15u) & ~15u;
    }
    memcpy(line_image, "Z50ICN01", 8u);
    z502_cfg_put32(line_image + 8, LINE_COUNT);
    z502_cfg_put32(line_image + 12, room);
    z502_cfg_put32(line_image + 16, (uint32_t)(p - line_image) - HEADER);
    line_crc();
    m.line_file = (uint32_t)(p - line_image);
}

static Choice look(uint32_t bg, uint32_t pal, uint32_t font, uint32_t nums, uint32_t lines) {
    return (Choice){{[BG] = bg, [PAL] = pal, [FONT] = font, [NUMS] = nums, [LINES] = lines}};
}
static int same(const Choice *a, Choice b) { return !memcmp(a, &b, sizeof b); }
static uint32_t word2(uint32_t pal, uint32_t font, uint32_t nums, uint32_t lines, uint32_t autos, uint32_t tries) {
    return pal | font << 8 | nums << 12 | lines << 16 | (autos == 1u ? 0u : autos ? autos + 1u : 2u) << 20 | tries << 24;
}

#define GET(T, what) T what; assert(q->bytes == sizeof(T)); memcpy(&what, q->data, sizeof(T))
#define GIVE(what) do { memcpy(r->data, &(what), sizeof(what)); r->bytes = sizeof(what); } while (0)

static void menu_mock(uint32_t op, const FxServiceRequest *q, FxServiceReply *r) {
    assert((op >> 8) == FX_Z63_MENU2_VERSION);
    switch (op & 255u) {
    case FX_Z63_MENU2_REGISTER: {
        GET(FxZ63Menu2Row, item);
        assert(item.control == FX_Z63_MENU2_CONTROL_LIST && item.visible && item.enabled);
        assert(item.place == FX_Z63_MENU_PLACE_CAT_SYSTEM);
        static const struct { const char *id; int order; } known[ROWS] = {
            [BG] = {"z502_ui_theme", 90}, [PAL] = {"z502_ui_palette", 89}, [FONT] = {"z502_ui_font", 91},
            [NUMS] = {"z502_ui_numbers", 92}, [LINES] = {"z502_ui_lines", 93}, [AUTO] = {"z502_ui_auto", 94}};
        uint32_t i = 0u;
        while (i < ROWS && strcmp(item.id, known[i].id)) ++i;
        assert(i < ROWS && !(m.registered >> i & 1u) && item.order == known[i].order && item.title_zh[0] && item.title_en[0]);
        m.registered |= 1u << i;
        r->value[0] = ROW_FIRST + i;
        break;
    }
    case FX_Z63_MENU2_LIST_SET: {
        GET(FxZ63Menu2ListChunk, list);
        const uint32_t i = list.handle - ROW_FIRST;
        static const uint32_t counts[ROWS] = {4u, 9u, 2u, 2u, 2u, 2u};
        assert(i < ROWS && m.registered == (1u << ROWS) - 1u && list.count == counts[i] && list.total == counts[i] && list.selected < counts[i]);
        for (size_t k = 0u; k < list.count; ++k) assert(list.labels[k][FX_Z63_MENU2_LIST_LABEL_UTF16 - 1u] == 0u);
        m.list[i] = list;
        m.ready |= 1u << i;
        break;
    }
    case FX_Z63_MENU2_EVENT: {
        GET(FxZ63MenuHandle, item);
        assert(item.handle >= ROW_FIRST && item.handle < ROW_FIRST + ROWS && m.ready == (1u << ROWS) - 1u);
        if (m.choice == NO_EVENT || item.handle != m.choice_row) { r->result = FX_EMPTY; return; }
        FxZ63Menu2Event ev = {item.handle, 1u, m.choice, m.wrong};
        m.choice = NO_EVENT;
        m.wrong = 0u;
        GIVE(ev);
        break;
    }
    default: assert(0);
    }
}

static void cfg_mock(uint32_t op, const FxServiceRequest *q, FxServiceReply *r) {
    if (op == FX_FILE_WRITE) {
        GET(Z502CfgWrite, w);
        assert(m.writing && m.cfg_handle && w.req.handle == FD && w.req.bytes == Z502_CFG_BYTES);
        assert(!m.src_handle && (!m.receiving || s.restoring));      /* the mark comes when all data is there */
        card_is_free();
        uint32_t vals[3];
        assert(z502_cfg_decode(w.record, sizeof w.record, CFG_NAME, vals));
        const Choice *c = &s.store;
        assert(vals[0] == c->part[BG] && vals[1] == (c->part[BG] ? s.store_crc : 0u));
        assert(vals[2] == word2(c->part[PAL], c->part[FONT], c->part[NUMS], c->part[LINES], s.autos, s.store_tries));
        assert(!memcmp(c, &s.active, sizeof *c) || !memcmp(c, &s.saved, sizeof *c));
        m.len = m.write_failed ? 31u : 32u;
        memcpy(m.record, w.record, m.len);
        r->value[0] = m.len;
        ++m.writes;
        return;
    }
    GET(FxFileRequest, file);
    if (op == FX_FILE_OPEN) {
        assert(!m.cfg_handle && m.ready == (1u << ROWS) - 1u && !strcmp(file.name, "UITHEME.CFG"));
        assert(file.mode == FX_FILE_READ_ONLY || file.mode == FX_FILE_WRITE_TRUNCATE);
        m.writing = file.mode == FX_FILE_WRITE_TRUNCATE;
        if (!m.writing) ++m.cfg_opens;
        if (!m.writing && m.cfg_errors) { --m.cfg_errors; r->result = FX_IO; return; }
        if (!m.writing && !m.len) { r->result = FX_EMPTY; return; }
        m.cfg_handle = 1u;
        r->value[0] = FD;
    } else if (op == FX_FILE_READ) {
        assert(m.cfg_handle && !m.writing && file.handle == FD && file.bytes >= m.len);
        r->bytes = m.len;
        memcpy(r->data, m.record, m.len);
    } else {
        assert(op == FX_FILE_CLOSE && m.cfg_handle && file.handle == FD);
        m.cfg_handle = 0u;
        if (m.writing ? m.write_close_failed : m.read_close_failed) r->result = FX_CLOSE;
    }
}

static void file_mock(uint32_t op, const FxServiceRequest *q, FxServiceReply *r) {
    GET(FxFileRequest, file);
    assert(file.mode == FX_FILE_READ_ONLY);
    if (op != FX_FILE_CLOSE) card_is_free();
    if (op == FX_FILE_OPEN) {
        assert(!m.src_handle);
        uint32_t f = 0u;
        while (f < FILES_ALL && strcmp(file.name, f ? files[f].path : bg_choices[s.target.part[BG]].path)) ++f;
        assert(f < FILES_ALL && f == s.at_file && needed(f));
        m.open_file = f;
        ++m.opens[f];
        if (f == FILE_BG ? m.missing : f == FILE_LINES ? m.lines_missing : m.font_missing) { r->result = FX_EMPTY; return; }
        m.position = 0u;
        m.src_handle = 1u;
        r->value[0] = 3u;
    } else if (op == FX_FILE_READ) {
        assert(m.src_handle && file.handle == 3u && file.bytes && file.bytes <= FX_SERVICE_BYTES);
        if (m.read_errors && s.phase == READ_ITEM) { --m.read_errors; r->result = FX_IO; return; }
        const uint8_t *from = m.open_file == FILE_BG ? image : m.open_file == FILE_LINES ? line_image : font_images[m.open_file - FILE_FONT];
        uint32_t n = (m.open_file == FILE_BG ? m.file_size : m.open_file == FILE_LINES ? m.line_file : m.font_file) - m.position;
        if (n > file.bytes) n = file.bytes;
        if (n > m.limit) n = m.limit;
        if (m.limit < FX_SERVICE_BYTES && m.position < HEADER && n > 7u) n = 7u;
        ++m.reads;
        memcpy(r->data, from + m.position, n);
        if (m.flips && m.open_file == m.flip_file && m.flip_at - m.position < n) { --m.flips; m.flipped = 1u; r->data[m.flip_at - m.position] ^= 0x10u; }
        m.position += n;
        r->bytes = n;
    } else {
        assert(op == FX_FILE_CLOSE && m.src_handle && file.handle == 3u);
        m.src_handle = 0u;
        if (m.bad_close) r->result = FX_CLOSE;
    }
}

static void verify_colour_batch(const PortThemeColours *c, uint32_t bytes) {
    assert(c->transaction == TX && !c->reserved && c->count && c->count <= PORT_THEME_COLOURS_MAX);
    assert(bytes == 16u + 8u * c->count);
    for (uint32_t i = 0u; i < c->count; ++i) {
        uint32_t num = c->colour[i].number, rgba = c->colour[i].rgba;
        uint8_t alpha = (uint8_t)(rgba & 0xffu);
        if (num >= PORT_THEME_GRADIENT) {
            uint32_t g = num - PORT_THEME_GRADIENT;
            assert(g < 24u && (g % 4u) != 2u); /* Never touch control words or G[6..11] */
            assert(alpha == 0xffu);
        } else {
            assert(num < 555u && num != 0u && num != 58u && num != 53u && num != 55u && num != 57u);
            if (num == 73u || num == 408u || num == 36u || num == 287u) assert(alpha == 0xccu);
            else if (num == 40u || num == 296u) assert(alpha == 0x99u);
            else if (num == 306u) assert(alpha == 0xd9u);
            else if (num == ROW_COLOUR && s.target.part[BG]) assert(alpha == (s.target.part[PAL] > 6u ? 0x73u : 0x80u));
            else if (num == TITLE_COLOUR && s.target.part[BG] && s.target.part[PAL] > 6u) assert(alpha == 0x99u);
            else if (num == 481u) assert(alpha == 0x80u);
            else assert(alpha == 0xffu);
        }
    }
    if (!s.target.part[PAL]) {
        /* a wallpaper alone changes the box of the menu lines and nothing else */
        assert(s.target.part[BG] && !m.colour_batches && c->count == 1u);
        assert(c->colour[0].number == ROW_COLOUR && c->colour[0].rgba == 0x22222280u);
    } else if (m.colour_batches == 0u) {
        assert(c->count == ACCENT_COUNT);
        m.accent_count = c->count;
    } else if (m.colour_batches == 1u) {
        assert(c->count == CHROME_COUNT + (s.target.part[PAL] > 6u));
        if (s.target.part[PAL] > 6u) assert(c->colour[CHROME_COUNT].number == IDLE_COLOUR);
        m.chrome_count = c->count;
    } else assert(0);
    ++m.colour_batches;
}

static void theme_mock(uint32_t op, const FxServiceRequest *q, FxServiceReply *r) {
    if (op == PORT_THEME_QUERY) {
        assert(!q->bytes);
        ++m.queries;
        uint32_t parts = 0u;
        if (!m.unsupported) parts |= PORT_THEME_PART_BACKGROUND;
        if (!m.no_colours) parts |= PORT_THEME_PART_COLOURS;
        if (!m.no_fonts) parts |= PORT_THEME_PART_FONTS;
        if (!m.no_icons) parts |= PORT_THEME_PART_ICONS;
        PortThemeInfo info = {
            .fonts = 24u, .icons = 6677u, .icon_table_crc = 0x06e7335au,
            .abi = 1u, .bytes = sizeof info, .picture_width = W, .picture_height = H,
            .colours = 555u, .gradient_colours = 48u,
            .look = m.live ? PORT_THEME_LOOK_THEME : PORT_THEME_LOOK_STOCK,
            .parts = parts,
            .piece_max = m.max_piece, .key = m.live, .photo_ms = photo_ms()
        };
        if (m.mismatch && m.live) ++info.key;
        GIVE(info);
    } else if (op == PORT_THEME_NOTE) {
        GET(PortThemeNote, note);
        assert(note.what && note.what <= PORT_THEME_NOTE_AGAIN && !note.reserved && note.attempt && !m.receiving && !m.src_handle);
        assert(!note.step[sizeof note.step - 1u] && !note.file[sizeof note.file - 1u] && !note.step[0] == (note.what == PORT_THEME_NOTE_SHOWN && !s.reread));
        if (m.no_notes) { r->result = FX_ARGUMENT; return; }
        if (m.notes < 8u) m.note[m.notes] = note;
        ++m.notes;
    } else if (op == PORT_THEME_BEGIN) {
        GET(PortThemeBegin, b);
        const uint32_t own = s.target.part[PAL] == ICON_STYLE && !m.no_icons;
        assert(!m.receiving && !b.reserved);
        const uint32_t *part = s.target.part;
        uint32_t room = 0u, thin = part[LINES] ? z502_cfg_get32(line_image + 8) : 0u;
        if (thin) room = z502_cfg_get32(line_image + 12);
        assert(b.icons == (own ? ICON_COUNT : 0u) + thin);
        assert(b.data_bytes == (part[BG] ? RGB_BYTES : 0u) + (own ? ICON_BYTES : 0u) + room);
        assert(b.key == full_key(&s.target, part[BG] ? z502_cfg_get32(image + 20) : 0u) && b.key);
        char expected_name[40];
        format_name(expected_name, &s.target);
        assert(!strcmp(b.name, expected_name) && b.name[0] && !m.src_handle);
        m.lines = m.line_bytes = m.font_count = 0u;
        m.goal = b.key;
        m.goal_data = s.target.part[BG] ? RGB_BYTES : 0u;
        m.icons = m.font_sent = 0u;
        m.receiving = 1u;
        m.offset = 0u;
        m.colour_batches = m.flipped = 0u;
        r->value[0] = TX;
    } else if (op == PORT_THEME_COLOURS) {
        assert(m.receiving && q->bytes >= 24u && q->bytes <= sizeof(PortThemeColours));
        PortThemeColours c;
        memcpy(&c, q->data, q->bytes);
        if (m.bad_colours) { r->result = FX_ARGUMENT; return; }
        verify_colour_batch(&c, q->bytes);
    } else if (op == PORT_THEME_ICON) {
        GET(PortThemeIcon, icon);
        if (m.icons == (s.target.part[PAL] == ICON_STYLE && !m.no_icons ? ICON_COUNT : 0u)) {
            /* one from the card, complete in the buffer */
            const uint8_t *q_ = line_image + HEADER;
            for (uint32_t i = 0u; i < m.lines; ++i) q_ += RECORD_HEAD + ((z502_cfg_get32(q_ + 4) + 3u) & ~3u);
            assert(m.receiving && s.target.part[LINES] && !m.font_count && m.offset == m.goal_data && icon.transaction == TX && icon.mask == 1u);
            /* the camera checks each icon: its sum, and that it is as large as the one it replaces */
            if (m.flipped && (icon.icon != z502_cfg_get32(q_) || memcmp((const void *)(uintptr_t)icon.first.address, q_ + RECORD_HEAD, icon.bytes))) {
                r->result = FX_INTEGRITY; m.receiving = 0u; return;
            }
            assert(icon.icon == z502_cfg_get32(q_) && icon.bytes == z502_cfg_get32(q_ + 4) && icon.crc == z502_cfg_get32(q_ + 8));
            assert(icon.first.bytes == icon.bytes && icon.first.address >= (uintptr_t)s.buffer &&
                   icon.first.address + icon.bytes <= (uintptr_t)s.buffer + BUFFER);
            assert(!memcmp((const void *)(uintptr_t)icon.first.address, q_ + RECORD_HEAD, icon.bytes));
            if (m.bad_line && m.lines == 50u) { r->result = FX_INTEGRITY; m.receiving = 0u; return; }
            ++m.lines;
            m.line_bytes += (icon.bytes + 15u) & ~15u;
            return;
        }
        assert(m.receiving && m.colour_batches == 2u && !m.offset && icon.transaction == TX && !icon.mask);
        assert(m.icons < ICON_COUNT && icon.icon == icons[m.icons].number && icon.bytes == icon.first.bytes);
        if (m.icons) assert(icon.icon > icons[m.icons - 1u].number);
        const uint8_t *p = (const uint8_t *)(uintptr_t)icon.first.address;
        assert(p >= icon_data && p + icon.bytes <= icon_data + sizeof icon_data && icon.bytes <= m.max_piece);
        /* 64 x 64, 8 bits, RGBA or, with the dot, RGB; not interlaced */
        assert(!memcmp(p, "\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0\0\x40\0\0\0\x40\x08", 25u));
        assert(p[25] == (icon.icon < 6000u ? 6u : 2u) && !p[28]);
        assert(!memcmp(p + icon.bytes - 8u, "IEND", 4u));
        uint32_t crc = UINT32_MAX;
        for (uint32_t i = 0u; i < icon.bytes; ++i) {
            crc ^= p[i];
            for (uint32_t k = 0u; k < 8u; ++k) crc = (crc >> 1) ^ ((crc & 1u) ? UINT32_C(0xedb88320) : 0u);
        }
        assert(~crc == icon.crc);
        if (m.bad_icon) { r->result = FX_INTEGRITY; m.receiving = 0u; return; }
        ++m.icons;
    } else if (op == PORT_THEME_BACKGROUND) {
        GET(PortThemeBackground, bg);
        assert(m.receiving && m.goal_data == RGB_BYTES && bg.transaction == TX && bg.part == PORT_THEME_PICTURE_PIXELS);
        assert(!bg.tab_colour && bg.bytes == RGB_BYTES && bg.crc == z502_cfg_get32(image + 20) && !bg.first.bytes);
        r->value[0] = RGB_BYTES;
    } else if (op == PORT_THEME_FONTS) {
        PortThemeFonts f;
        assert(q->bytes >= 32u && q->bytes <= sizeof f);
        memcpy(&f, q->data, q->bytes);
        const uint32_t count = !!s.target.part[FONT] + 4u * !!s.target.part[NUMS];
        assert(m.receiving && f.transaction == TX && f.count == count && q->bytes == 16u + 16u * count && !f.reserved);
        assert(!m.font_count && m.offset == m.goal_data && !m.src_handle);
        m.font_count = count;
        for (uint32_t i = 0u; i < count; ++i) {
            const uint32_t n = i + !s.target.part[FONT];
            assert(f.font[i].slot == (n ? 17u + n : 2u) && !f.font[i].source && f.font[i].crc == z502_cfg_get32(font_images[n] + 20));
            assert(f.font[i].bytes == FONT_SIZE);
            m.font_of[i] = n;
            m.font_state[i] = m.fonts_full ? 9u : m.font_kept[n] == f.font[i].crc ? 3u : 1u;
            r->value[0] |= (uint64_t)(m.font_state[i] == 1u) << i;
        }
        m.font_now = 5u;
    } else if (op == PORT_THEME_FONT) {
        GET(PortThemeFont, f);
        assert(m.receiving && f.entry < m.font_count && m.font_state[f.entry] == 1u && f.transaction == TX && !f.first.bytes && !f.reserved);
        assert(m.font_now == 5u && m.open_file == FILE_FONT + m.font_of[f.entry]);
        m.font_state[f.entry] = m.font_no_memory ? 9u : 2u;
        if (!m.font_no_memory) { m.font_now = f.entry; m.font_sent = 0u; r->value[0] = FONT_SIZE; }
    } else if (op == PORT_THEME_DATA && m.font_count) {
        GET(PortThemeData, d);
        assert(m.receiving && m.font_now < 5u && d.transaction == TX && d.piece.bytes && !d.piece.reserved);
        assert(d.piece.bytes <= m.max_piece && d.piece.bytes <= FONT_SIZE - m.font_sent && d.piece.address == (uintptr_t)s.buffer);
        const uint32_t n = m.font_of[m.font_now];
        assert(m.flipped || !memcmp(s.buffer, font_images[n] + HEADER + m.font_sent, d.piece.bytes));
        m.font_sent += d.piece.bytes;
        r->value[0] = FONT_SIZE - m.font_sent;
        if (m.font_sent == FONT_SIZE) {
            m.font_state[m.font_now] = 3u; m.font_now = 5u; m.font_kept[n] = z502_cfg_get32(font_images[n] + 20); ++m.font_loads;
        }
    } else if (op == PORT_THEME_DATA) {
        GET(PortThemeData, d);
        assert(m.receiving && d.transaction == TX && d.piece.bytes && !d.piece.reserved);
        assert(d.piece.bytes <= m.max_piece && d.piece.bytes <= RGB_BYTES - m.offset);
        assert(d.piece.address == (uintptr_t)s.buffer);
        assert(m.flipped || !memcmp((const void *)(uintptr_t)d.piece.address, image + HEADER + m.offset, d.piece.bytes));
        if (m.test_busy) { --m.test_busy; r->result = FX_BUSY; return; }
        m.offset += d.piece.bytes;
        r->value[0] = RGB_BYTES - m.offset;
        if (m.bad_ack) ++r->value[0];
    } else if (op == PORT_THEME_COMMIT) {
        GET(PortThemeEnd, end);
        assert(!m.src_handle && !(m.held & (1u << FILES)));
        assert(m.receiving && end.transaction == TX && m.offset == m.goal_data);
        card_is_free();
        if (s.restoring) { uint32_t v[3]; assert(z502_cfg_decode(m.record, m.len, CFG_NAME, v) && (v[2] >> 24 & 1u)); }
        if (s.target.part[PAL]) assert(m.colour_batches == 2u && m.accent_count == ACCENT_COUNT && m.chrome_count == CHROME_COUNT + (s.target.part[PAL] > 6u));
        else assert(m.colour_batches == (m.no_colours || !s.target.part[BG] ? 0u : 1u));
        uint32_t left = 0u;
        assert(m.font_count == !!s.target.part[FONT] + 4u * !!s.target.part[NUMS]);
        for (uint32_t i = 0u; i < m.font_count; ++i) { assert(m.font_state[i] == 3u || m.font_state[i] == 9u); left |= m.font_state[i] == 9u; }
        assert(m.lines == (s.target.part[LINES] ? LINE_COUNT : 0u) && m.line_bytes == (m.lines ? z502_cfg_get32(line_image + 12) : 0u));
        assert(m.icons == (s.target.part[PAL] == ICON_STYLE && !m.no_icons ? ICON_COUNT : 0u));
        m.receiving = 0u;
        if (m.bad_commit) { r->result = FX_STATE; return; }
        ++m.commits;
        m.live = m.goal;
        m.font_live = m.font_count && !left;
        if (left) r->value[0] = PORT_THEME_LEFT_FONT_BAD;
        if (m.partial) r->value[0] = PORT_THEME_LEFT_BACKGROUND;
    } else if (op == PORT_THEME_ABORT) {
        GET(PortThemeEnd, end);
        assert(end.transaction == TX);
        if (!m.receiving) r->result = FX_STALE;
        m.receiving = 0u;
        ++m.aborts;
    } else {
        assert(op == PORT_THEME_REVERT && !q->bytes);
        m.live = m.receiving = m.font_live = 0u;
        ++m.reverts;
    }
}

static void step(void) {
    api.time_ms += ex.reply.result == FX_EMPTY || ex.reply.result == FX_BUSY ? 125u : 4u;       /* as the Port paces it */
    assert(fenestra_module_entry(&api.base) == 0);
    const FxServiceRequest *q = &ex.request;
    FxServiceReply *r = &ex.reply;
    assert(r->sequence != q->sequence);
    memset(r, 0, sizeof *r);
    r->sequence = q->sequence;
    if (q->operation == FX_S_EVENT) { r->result = FX_EMPTY; return; }
    assert(q->operation == FX_S_PLATFORM && q->generation == api.generation);
    if (q->arg[0] == FX_BIND_OPEN) {
        const char *name = (const char *)q->data;
        uint32_t h = !strcmp(name, FX_Z63_MENU_BINDING) ? MENU :
                     !strcmp(name, Z502_CFG_BINDING) ? CFG :
                     !strcmp(name, "z63.file") ? FILES :
                     !strcmp(name, PORT_THEME_SERVICE) ? THEME : 0u;
        assert(h && (m.ready == (1u << ROWS) - 1u || h == MENU) && q->arg[1] == 1u && !(m.held & (1u << h)));
        if (h == THEME) {
            ++m.service_opens;
            if (m.unavailable) { r->result = FX_CAPABILITY; return; }
        }
        m.held |= 1u << h;
        r->value[0] = h;
        return;
    }
    uint32_t h = (uint32_t)q->arg[1], op = (uint32_t)q->arg[2];
    assert(h && h <= THEME && (m.held & (1u << h)));
    if (q->arg[0] == FX_BIND_CLOSE) {
        if (h == THEME) assert(!m.receiving && !m.live);
        m.held &= ~(1u << h);
        return;
    }
    assert(q->arg[0] == FX_BIND_CALL);
    if (h == MENU) menu_mock(op, q, r);
    if (h == CFG) cfg_mock(op, q, r);
    if (h == FILES) file_mock(op, q, r);
    if (h == THEME) theme_mock(op, q, r);
}

static void drive_row(uint32_t row, uint32_t choice) {
    m.choice_row = row;
    m.choice = choice;
    for (uint32_t i = 0u; i < 60000u; ++i) {
        step();
        if (s.phase == POLL && s.after_poll == POLL && m.choice == NO_EVENT && !s.wait && ex.reply.result == FX_EMPTY) {
            assert(!m.cfg_handle && !m.src_handle && !m.receiving && !s.tx);
            assert(!s.files && !s.file && (s.theme || !any(&s.active)));
            assert(m.live == s.key && (!any(&s.active) == !s.key));
            assert(m.font_live == (s.active.part[FONT] || s.active.part[NUMS]));
            for (uint32_t k = 0u; k < ROWS; ++k) assert(m.list[k].labels[k == AUTO ? s.autos : s.active.part[k]][0] == '*');
            assert(!s.unsaved && !s.tries && !s.restoring);
            return;
        }
    }
    assert(0 && "exchange did not settle");
}

static void drive(uint32_t choice) { drive_row(ROW_BG, choice); }

static void shutdown_plugin(void) {
    api.event = FX_EVENT_STOP;
    ex.reply.sequence = 0u;
    for (int i = 0; i < 12; ++i) step();
    assert(!m.live && !m.receiving && !m.held && !m.cfg_handle && !m.src_handle);
}

static void test_start(void) {
    synthetic(5u);
    init();
    assert(fenestra_module_entry(NULL) != 0);
    drive(NO_EVENT);
    drive(4u);
    drive_row(ROW_PAL, PALETTES);
    m.wrong = 1u;
    drive(2u);
    drive(0u);
    assert(!s.active.part[BG] && !s.active.part[PAL] && !m.service_opens && !m.reads && !m.writes);
    shutdown_plugin();
    for (uint32_t i = 0u; i < 7u; ++i) {
        init();
        z502_cfg_encode(m.record, CFG_NAME, i == 2u ? 9u : 2u, 42u, i == 3u ? 9u : 4u);
        if (i == 1u) m.record[17] ^= 32u;
        m.len = i == 4u ? 31u : i == 5u ? 33u : 32u;
        m.read_close_failed = (i == 6u);
        drive(NO_EVENT);
        assert(s.autos && m.cfg_opens == 1u);
        if (!i) {       /* the file as 0.2.0 wrote it: the look comes back */
            assert(m.commits == 1u && same(&s.active, look(2u, 4u, 0u, 0u, 0u)) && same(&s.saved, s.active));
        } else {
            assert(!m.service_opens && !m.reads && !m.writes && !any(&s.active) && !any(&s.saved));
        }
        shutdown_plugin();
    }
    /* switched off: only marked, and Off forgets it */
    init();
    z502_cfg_encode(m.record, CFG_NAME, 2u, 42u, word2(4u, 0u, 0u, 0u, 0u, 0u));
    m.len = 32u;
    drive(NO_EVENT);
    assert(!s.autos && !m.service_opens && !m.writes && !any(&s.active) && same(&s.saved, look(2u, 4u, 0u, 0u, 0u)));
    assert(m.list[BG].labels[2][0] == '+' && m.list[PAL].labels[4][0] == '+');
    drive(0u);
    assert(!any(&s.saved) && m.writes == 1u);
    shutdown_plugin();
    /* the card is not ready when the settings are read: some attempts, then as if there were none */
    for (uint32_t i = CFG_TRIES - 1u; i <= CFG_TRIES; ++i) {
        init();
        z502_cfg_encode(m.record, CFG_NAME, 0u, 0u, word2(4u, 0u, 0u, 0u, 1u, 0u));
        m.len = 32u;
        m.cfg_errors = i;
        drive(NO_EVENT);
        assert(m.cfg_opens == CFG_TRIES && s.active.part[PAL] == (i < CFG_TRIES ? 4u : 0u));
        shutdown_plugin();
    }
}

static void test_palettes(void) {
    init();
    synthetic(9u);
    /* Palette-only: data_bytes == 0, no file reads, 2 colour batches */
    drive_row(ROW_PAL, 1u);
    assert(s.active.part[PAL] == 1u && !s.active.part[BG] && s.saved.part[PAL] == 1u && !s.saved.part[BG]);
    assert(m.reads == 0u && m.commits == 1u && m.writes == 1u && m.reverts == 0u);
    assert(m.live == (PAL_KEY_BASE | 1u));
    /* Switching palette A -> B directly without revert */
    drive_row(ROW_PAL, 4u);
    assert(s.active.part[PAL] == 4u && !s.active.part[BG] && m.commits == 2u && m.writes == 2u && m.reverts == 0u);
    assert(m.live == (PAL_KEY_BASE | 4u));
    /* Combine palette 4 + bg 1 in one transaction */
    drive_row(ROW_BG, 1u);
    assert(s.active.part[PAL] == 4u && s.active.part[BG] == 1u && m.commits == 3u && m.writes == 3u && m.reverts == 0u);
    assert(m.live == compute_key(1u, z502_cfg_get32(image + 20), 4u));
    /* Switch bg 1 -> 2: reverts first while preserving active_pal == 4 */
    synthetic(3u);
    drive_row(ROW_BG, 2u);
    assert(s.active.part[PAL] == 4u && s.active.part[BG] == 2u && m.commits == 4u && m.reverts == 1u);
    assert(m.live == compute_key(2u, z502_cfg_get32(image + 20), 4u));
    /* Switch bg Off while keeping palette 4 active (no full revert) */
    drive_row(ROW_BG, 0u);
    assert(s.active.part[PAL] == 4u && !s.active.part[BG] && m.commits == 5u && m.reverts == 1u);
    assert(m.live == (PAL_KEY_BASE | 4u));
    /* The two complete styles, alone and over a wallpaper */
    for (uint32_t i = 7u; i < PALETTES; ++i) {
        const uint32_t reverts = m.reverts;
        drive_row(ROW_PAL, i);
        assert(s.active.part[PAL] == i && !s.active.part[BG] && m.reverts == reverts);
        drive_row(ROW_BG, 1u);
        assert(s.active.part[PAL] == i && s.active.part[BG] == 1u && s.note == FINE);
        drive_row(ROW_BG, 0u);
        assert(s.active.part[PAL] == i && !s.active.part[BG]);
    }
    /* A camera without exchangeable icons still gets the colours */
    drive_row(ROW_PAL, 1u);
    m.no_icons = 1;
    drive_row(ROW_PAL, ICON_STYLE);
    assert(s.active.part[PAL] == ICON_STYLE && s.note == FINE && !m.icons);
    drive_row(ROW_PAL, 1u);
    m.no_icons = 0;
    /* A refused icon leaves the look that was there */
    m.bad_icon = 1;
    drive_row(ROW_PAL, ICON_STYLE);
    if (!ICON_COUNT) { assert(s.active.part[PAL] == ICON_STYLE && s.note == FINE); drive_row(ROW_PAL, 1u); }
    else assert(s.active.part[PAL] == 1u && s.note == FAILED && m.live == (PAL_KEY_BASE | 1u));
    m.bad_icon = 0;
    const uint32_t before = m.reverts;
    /* Palette back to Stock -> full REVERT */
    drive_row(ROW_PAL, 0u);
    assert(!s.active.part[PAL] && !s.active.part[BG] && !s.saved.part[PAL] && !s.saved.part[BG] && m.reverts == before + 1u);
    /* Missing colours capability */
    m.no_colours = 1;
    drive_row(ROW_PAL, 2u);
    assert(!s.active.part[PAL] && s.note == NO_PORT);
    /* The wallpaper still works there, with the camera's own lines */
    synthetic(5u);
    drive_row(ROW_BG, 1u);
    assert(s.active.part[BG] == 1u && s.note == FINE && !m.colour_batches);
    drive_row(ROW_BG, 0u);
    assert(!s.active.part[BG]);
    m.no_colours = 0;
    /* Colours call failure aborts transaction */
    const uint32_t aborts = m.aborts;
    m.bad_colours = 1;
    drive_row(ROW_PAL, 3u);
    assert(!s.active.part[PAL] && s.note == FAILED && m.aborts == aborts + 1u);
    shutdown_plugin();
}

static void test_font(void) {
    init();
    synthetic(9u);
    synthetic_font();
    m.limit = 517u;
    drive_row(ROW_FONT, FONT_OPTIONS);
    assert(!s.active.part[FONT] && !m.service_opens);
    /* alone: no picture, no colours */
    drive_row(ROW_FONT, 1u);
    assert(s.active.part[FONT] == 1u && !s.active.part[PAL] && !s.active.part[BG] && s.saved.part[FONT] == 1u && s.note == FINE && !m.colour_batches);
    assert(m.font_loads == 1u && m.commits == 1u && m.writes == 1u && m.live == (PAL_KEY_BASE ^ (FONT_KEY | 1u)));
    /* it stays with every other change, and the Port gets its data once */
    drive_row(ROW_PAL, 8u);
    assert(s.active.part[FONT] == 1u && s.active.part[PAL] == 8u && m.font_loads == 1u && m.icons == ICON_COUNT);
    drive_row(ROW_BG, 1u);
    assert(s.active.part[FONT] == 1u && s.active.part[PAL] == 8u && s.active.part[BG] == 1u && s.bg_crc == z502_cfg_get32(image + 20));
    drive_row(ROW_BG, 2u);
    assert(s.active.part[FONT] == 1u && s.active.part[BG] == 2u && m.font_loads == 1u);
    drive_row(ROW_FONT, 0u);
    assert(!s.active.part[FONT] && s.active.part[PAL] == 8u && s.active.part[BG] == 2u && !s.saved.part[FONT]);
    /* wallpaper and font in one transaction, font data included */
    memset(m.font_kept, 0, sizeof m.font_kept);
    drive_row(ROW_FONT, 1u);
    assert(s.active.part[FONT] == 1u && s.active.part[BG] == 2u && m.font_loads == 2u && s.note == FINE);
    drive_row(ROW_BG, 0u);
    drive_row(ROW_PAL, 0u);
    assert(s.active.part[FONT] == 1u && m.live);
    drive_row(ROW_FONT, 0u);
    assert(!m.live && !s.saved.part[FONT] && !s.key);
    shutdown_plugin();
    /* switched off, the choice is only marked; a record without a font is one of an older version */
    init();
    z502_cfg_encode(m.record, CFG_NAME, 2u, 42u, word2(4u, 1u, 0u, 0u, 0u, 0u));
    m.len = 32u;
    drive(NO_EVENT);
    assert(s.saved.part[BG] == 2u && s.saved.part[PAL] == 4u && s.saved.part[FONT] == 1u && m.list[FONT].labels[1][0] == '+' && !m.service_opens);
    shutdown_plugin();
    init();
    z502_cfg_encode(m.record, CFG_NAME, 2u, 42u, 4u | 2u << 8);
    m.len = 32u;
    drive(NO_EVENT);
    assert(!s.saved.part[BG] && !s.saved.part[PAL] && !s.saved.part[FONT]);
    shutdown_plugin();
    for (int i = 0; i < 14; ++i) {
        init();
        synthetic_font();
        switch (i) {
        case 0: m.no_fonts = 1; break;
        case 1: m.fonts_full = 1; break;
        case 2: m.font_no_memory = 1; break;
        case 3: m.font_missing = 1; break;
        case 4: font_image[0] ^= 1u; break;
        case 5: font_image[8] ^= 1u; break;
        case 6: font_image[12] ^= 1u; break;
        case 7: z502_cfg_put32(font_image + 16, FONT_BYTES_MAX + 1u); break;
        case 8: z502_cfg_put32(font_image + 16, 63u); break;
        case 9: font_image[HEADER + 77] ^= 1u; break;
        case 10: --m.font_file; break;
        case 11: ++m.font_file; break;
        case 12: memset(font_image + 20, 0, 4u); break;
        case 13: font_image[28] ^= 1u; break;
        }
        drive_row(ROW_FONT, 1u);
        assert(!s.active.part[FONT] && !m.live && !m.writes && s.note != FINE && s.note != LOADING);
        assert(m.reverts == (i == 1 || i == 2));
        shutdown_plugin();
    }
    /* left alone, the plugin asks the service now and then, also after everything went back to the camera's own */
    init();
    drive_row(ROW_PAL, 1u);
    for (int i = 0; i < 2; ++i) {
        const uint32_t queries = m.queries;
        for (uint32_t k = 0u; k < 3u * SWEEP_EVERY; ++k) step();
        assert(m.queries > queries && m.queries <= queries + 3u && s.active.part[PAL] == (i ? 0u : 1u));
        drive_row(ROW_PAL, 0u);
    }
    shutdown_plugin();
    /* another choice while the font is read, and a stop there */
    synthetic_font();
    for (int i = 0; i < 2; ++i) {
        init();
        drive_row(ROW_PAL, 1u);
        m.choice_row = ROW_FONT;
        m.choice = 1u;
        for (int k = 0; k < 1000 && m.font_sent < 4096u; ++k) step();
        assert(m.receiving && m.src_handle && m.font_sent >= 4096u);
        if (i) {
            drive_row(ROW_PAL, 3u);
            assert(s.active.part[PAL] == 3u && !s.tx);
        }
        shutdown_plugin();
    }
}

static void test_shooting(void) {
    init();
    synthetic(9u);
    synthetic_fonts();
    synthetic_lines();
    m.limit = 517u;
    drive_row(ROW_LINES, 1u);
    const Choice only = look(0u, 0u, 0u, 0u, 1u);
    assert(same(&s.active, only) && same(&s.saved, only) && s.note == FINE && !m.colour_batches && m.opens[FILE_LINES] == 2u);
    drive_row(ROW_NUMS, 1u);
    assert(same(&s.active, look(0u, 0u, 0u, 1u, 1u)) && m.font_loads == 4u && s.note == FINE);
    /* the same again is not loaded again */
    const uint32_t reads = m.reads, commits = m.commits;
    drive_row(ROW_NUMS, 1u);
    assert(m.reads == reads && m.commits == commits && s.active.part[NUMS]);
    drive_row(ROW_FONT, 1u);
    assert(m.font_loads == 5u && s.note == FINE);
    /* everything at once */
    drive_row(ROW_PAL, ICON_STYLE);
    drive_row(ROW_BG, 2u);
    const Choice all = look(2u, ICON_STYLE, 1u, 1u, 1u);
    assert(same(&s.active, all) && same(&s.saved, all) && m.font_loads == 5u && s.note == FINE);
    memset(m.font_kept, 0, sizeof m.font_kept);
    m.limit = FX_SERVICE_BYTES;
    drive_row(ROW_BG, 3u);
    assert(m.font_loads == 10u && s.active.part[BG] == 3u);
    drive_row(ROW_LINES, 0u);
    drive_row(ROW_NUMS, 0u);
    assert(same(&s.active, look(3u, ICON_STYLE, 1u, 0u, 0u)) && !m.lines);
    drive_row(ROW_FONT, 0u);
    drive_row(ROW_PAL, 0u);
    drive_row(ROW_BG, 0u);
    assert(!m.live && !any(&s.saved));
    shutdown_plugin();
    for (int i = 0; i < 20; ++i) {
        init();
        synthetic_fonts();
        synthetic_lines();
        uint8_t *p = line_image, *one = p + HEADER;
        switch (i) {
        case 0: m.lines_missing = 1u; break;
        case 1: m.no_icons = 1; break;
        case 2: m.bad_line = 1u; break;
        case 3: p[0] ^= 1u; break;
        case 4: z502_cfg_put32(p + 8, 0u); break;
        case 5: z502_cfg_put32(p + 8, LINES_MAX + 1u); break;
        case 6: z502_cfg_put32(p + 8, LINE_COUNT - 1u); break;
        case 7: z502_cfg_put32(p + 8, LINE_COUNT + 1u); break;
        case 8: z502_cfg_put32(p + 12, LINES_ROOM + 1u); break;
        case 9: z502_cfg_put32(p + 16, LINES_FILE + 1u); break;
        case 10: p[24] = 1u; break;
        case 11: one[4000] ^= 1u; break;
        case 12: z502_cfg_put32(one + 4, PNG_MAX + 1u); line_crc(); break;
        case 13: z502_cfg_put32(one + 4, 56u); line_crc(); break;
        case 14: z502_cfg_put32(one, CAMERA_ICONS); line_crc(); break;
        case 15: z502_cfg_put32(one, 703u); line_crc(); break;            /* as the second one: not ascending */
        case 16: one[12] = 1u; line_crc(); break;
        case 17: --m.line_file; break;
        case 18: ++m.line_file; break;
        case 19: z502_cfg_put32(p + 16, z502_cfg_get32(p + 16) - 4u); line_crc(); break;   /* the last one is cut */
        }
        drive_row(ROW_LINES, 1u);
        assert(!any(&s.active) && !m.live && !m.writes && !m.commits && s.note != FINE && s.note != LOADING);
        shutdown_plugin();
    }
    for (int i = 0; i < 6; ++i) {
        init();
        synthetic_fonts();
        if (i == 0) m.font_missing = 1;
        if (i == 1) m.no_fonts = 1;
        if (i == 2) m.fonts_full = 1;
        if (i == 3) m.font_no_memory = 1;
        if (i == 4) z502_cfg_put32(font_images[3] + 8, 21u);              /* the file of another font */
        if (i == 5) font_images[4][HEADER + 9000] ^= 1u;
        drive_row(ROW_NUMS, 1u);
        assert(!any(&s.active) && !m.live && !m.writes && s.note != FINE && s.note != LOADING && m.reverts == (i == 2 || i == 3));
        shutdown_plugin();
    }
    /* another choice, and the option, while the icons are read; a stop there */
    for (int i = 0; i < 3; ++i) {
        init();
        synthetic_lines();
        synthetic_fonts();
        m.choice_row = ROW_LINES;
        m.choice = 1u;
        for (int k = 0; k < 1000 && m.lines < 20u; ++k) step();
        assert(m.receiving && m.src_handle && m.lines == 20u);
        if (i == 1) { drive_row(ROW_NUMS, 1u); assert(same(&s.active, look(0u, 0u, 0u, 1u, 1u)) && m.aborts == 1u && m.writes == 1u); }
        if (i == 2) { drive_row(ROW_AUTO, 1u); assert(s.autos && same(&s.saved, look(0u, 0u, 0u, 0u, 1u)) && !m.aborts && m.writes == 1u); }
        shutdown_plugin();
    }
}

/* what the settings file says */
static uint32_t file_word(void) {
    uint32_t words[3];
    assert(z502_cfg_decode(m.record, m.len, CFG_NAME, words));
    return words[2];
}
static void saved_file(uint32_t autos, uint32_t tries) {
    init();
    synthetic(9u);
    synthetic_fonts();
    synthetic_lines();
    z502_cfg_encode(m.record, CFG_NAME, 1u, z502_cfg_get32(image + 20), word2(8u, 1u, 1u, 1u, autos, tries));
    m.len = 32u;
}

static void test_auto(void) {
    const Choice all = look(1u, 8u, 1u, 1u, 1u);
    /* the option alone; then a look, which keeps it */
    saved_file(0u, 0u);
    z502_cfg_encode(m.record, CFG_NAME, 0u, 0u, word2(0u, 0u, 0u, 0u, 0u, 0u));
    drive_row(ROW_AUTO, 1u);
    assert(s.autos && !m.service_opens && m.writes == 1u && file_word() == word2(0u, 0u, 0u, 0u, 1u, 0u));
    drive_row(ROW_AUTO, 1u);
    assert(m.writes == 1u);
    drive_row(ROW_PAL, 3u);
    assert(file_word() == word2(3u, 0u, 0u, 0u, 1u, 0u));
    drive_row(ROW_AUTO, 0u);
    assert(!s.autos && s.active.part[PAL] == 3u && file_word() == word2(3u, 0u, 0u, 0u, 0u, 0u));
    shutdown_plugin();
    /* off: nothing comes back, and switching it on keeps the saved look */
    saved_file(0u, 0u);
    drive(NO_EVENT);
    assert(!m.service_opens && !m.writes && same(&s.saved, all));
    drive_row(ROW_AUTO, 1u);
    assert(!m.service_opens && same(&s.saved, all) && file_word() == word2(8u, 1u, 1u, 1u, 1u, 0u));
    shutdown_plugin();
    /* on: after a while, marked before and cleared after */
    saved_file(1u, 0u);
    uint32_t polls = 0u;
    while (!m.service_opens) { step(); assert(++polls < 200u); }
    assert(polls > AUTO_WAIT);
    while (!m.writes) { step(); assert(++polls < 5000u); }
    assert(file_word() == word2(8u, 1u, 1u, 1u, 1u, 1u) && m.receiving && !m.commits && m.font_loads == 5u && m.lines == LINE_COUNT);
    drive(NO_EVENT);
    assert(same(&s.active, all) && same(&s.saved, all) && m.writes == 2u && m.commits == 1u && s.note == FINE);
    assert(file_word() == word2(8u, 1u, 1u, 1u, 1u, 0u));
    assert(m.notes == 1u && m.note[0].what == PORT_THEME_NOTE_SHOWN && m.note[0].restore && m.note[0].attempt == 1u && !m.note[0].pauses);
    shutdown_plugin();
    /* nothing saved: nothing to do */
    init();
    z502_cfg_encode(m.record, CFG_NAME, 0u, 0u, word2(0u, 0u, 0u, 0u, 1u, 0u));
    m.len = 32u;
    drive(NO_EVENT);
    assert(s.autos && !m.writes && !m.service_opens);
    shutdown_plugin();
    /* the last start did not get through: this one is left alone, the next one tries, and a second failure ends it */
    saved_file(1u, 1u);
    drive(NO_EVENT);
    assert(!m.service_opens && !any(&s.active) && s.note == SKIPPED && s.autos && file_word() == word2(8u, 1u, 1u, 1u, 1u, 2u));
    shutdown_plugin();
    saved_file(1u, 2u);
    while (!m.writes) step();
    assert(file_word() == word2(8u, 1u, 1u, 1u, 1u, 3u));
    drive(NO_EVENT);
    assert(same(&s.active, all) && file_word() == word2(8u, 1u, 1u, 1u, 1u, 0u));
    shutdown_plugin();
    saved_file(1u, 3u);
    drive(NO_EVENT);
    assert(!m.service_opens && !s.autos && s.note == SKIPPED && same(&s.saved, all) && file_word() == word2(8u, 1u, 1u, 1u, 0u, 0u));
    shutdown_plugin();
    /* a failure that stays: some attempts, no mark, the choice stays */
    saved_file(1u, 0u);
    m.lines_missing = 1u;
    drive(NO_EVENT);
    assert(!any(&s.active) && s.note == CARD && s.autos && same(&s.saved, all) && file_word() == word2(8u, 1u, 1u, 1u, 1u, 0u));
    assert(m.opens[FILE_LINES] == AGAIN + 1u && !m.writes && m.notes == AGAIN + 1u);
    for (uint32_t i = 0u; i <= AGAIN; ++i) {
        const PortThemeNote *n = &m.note[i];
        assert(n->what == (i < AGAIN ? PORT_THEME_NOTE_AGAIN : PORT_THEME_NOTE_FAILED) && n->attempt == i + 1u && n->restore);
        assert(!strcmp(n->step, "open") && !strcmp(n->file, "THEMES/LINES.ICN") && n->result == FX_EMPTY);
    }
    shutdown_plugin();
    /* the mark cannot be written: nothing comes back */
    saved_file(1u, 0u);
    m.write_failed = 1;
    drive(NO_EVENT);
    assert(!m.commits && s.note == NOT_SAVED && !any(&s.active) && same(&s.saved, all) && m.aborts == AGAIN + 1u);
    assert(m.notes == AGAIN + 1u && !strcmp(m.note[0].step, "settings"));
    shutdown_plugin();
    /* the card fails for a while, or the Port at the end: the next attempt brings it back */
    for (uint32_t i = 0u; i < 4u; ++i) {
        saved_file(1u, i == 3u ? 2u : 0u);
        if (i == 0u || i == 3u) m.read_errors = 2u;                     /* each attempt reads twice */
        if (i == 1u) m.read_errors = 2u * AGAIN;
        if (i == 2u) m.bad_commit = 1;
        while (!m.notes) step();
        assert(m.note[0].what == PORT_THEME_NOTE_AGAIN && !m.receiving && !strcmp(m.note[0].step, i == 2u ? "commit" : "read"));
        if (i != 2u) assert(m.note[0].result == FX_IO && !strcmp(m.note[0].file, "THEMES/BLUE.FTH") && !m.writes);
        while (s.phase != POLL || s.after_poll != POLL) step();
        assert(s.wait && s.note == NOT_YET && !(file_word() >> 24 & 1u) && m.list[AUTO].labels[1][0] == '*');    /* no mark while it waits */
        m.bad_commit = 0;
        drive(NO_EVENT);
        assert(same(&s.active, all) && s.note == FINE && file_word() == word2(8u, 1u, 1u, 1u, 1u, 0u));
        assert(m.notes == (i == 1u ? AGAIN : 1u) + 1u && m.note[m.notes - 1u].what == PORT_THEME_NOTE_SHOWN && m.note[m.notes - 1u].attempt == m.notes);
        shutdown_plugin();
    }
    /* while it waits: another choice, the option off, a stop */
    for (uint32_t i = 0u; i < 3u; ++i) {
        saved_file(1u, 0u);
        m.read_errors = 2u;
        while (!m.notes || s.phase != POLL || s.after_poll != POLL) step();
        assert(s.wait && !any(&s.active));
        if (i == 0u) { drive_row(ROW_PAL, 2u); assert(same(&s.active, look(0u, 2u, 0u, 0u, 0u)) && m.notes == 2u && !m.note[1].restore); }
        if (i == 1u) { drive_row(ROW_AUTO, 0u); assert(!s.autos && !any(&s.active) && m.notes == 1u && file_word() == word2(8u, 1u, 1u, 1u, 0u, 0u)); }
        shutdown_plugin();
    }
    /* photos while the files are read, or already before: it keeps away from the card and goes on */
    for (uint32_t i = 0u; i < 4u; ++i) {
        saved_file(1u, 0u);
        if (i == 1u) { m.shoot_from = 1000u; m.shoot_to = 30000u; }
        while (i != 1u && (i == 3u ? !m.lines : m.offset < 90000u)) step();
        if (i != 1u) { m.shoot_from = api.time_ms; m.shoot_to = api.time_ms + 20000u; }
        if (i == 2u) {                              /* a choice in between is not kept waiting for long */
            while (!s.waiting) step();
            m.shoot_to = api.time_ms;
            drive_row(ROW_PAL, 2u);
            assert(s.active.part[PAL] == 2u && s.active.part[BG] == 1u && m.aborts == 1u);
        } else {
            drive(NO_EVENT);
            assert(same(&s.active, all) && m.notes == 1u && m.note[0].pauses == 1u && m.note[0].attempt == 1u && !m.aborts);
            assert(api.time_ms > m.shoot_to + 2000u && file_word() == word2(8u, 1u, 1u, 1u, 1u, 0u));
        }
        shutdown_plugin();
    }
    /* switched off while the files are read: no mark, so the next start is not left out */
    saved_file(1u, 0u);
    while (m.lines < 20u) step();
    assert(!m.writes && file_word() == word2(8u, 1u, 1u, 1u, 1u, 0u));
    shutdown_plugin();
    /* a Port that knows neither */
    saved_file(1u, 0u);
    m.no_notes = 1u;
    m.read_errors = 2u;
    drive(NO_EVENT);
    assert(same(&s.active, all) && s.note == FINE && !m.notes);
    shutdown_plugin();
    /* a choice before it starts, and one on the way */
    for (uint32_t i = 0u; i < 2u; ++i) {
        saved_file(1u, 0u);
        for (uint32_t k = 0u; k < 8000u && (i ? m.offset < 90000u : k < 30u); ++k) step();
        assert(i ? m.receiving : s.wait);
        drive_row(ROW_PAL, 2u);
        assert(s.active.part[PAL] == 2u && s.active.part[BG] == i && file_word() == word2(2u, i, i, i, 1u, 0u));
        shutdown_plugin();
    }
    /* values this version does not know */
    for (uint32_t i = 0u; i < 5u; ++i) {
        init();
        z502_cfg_encode(m.record, CFG_NAME, 0u, 0u, i == 0u ? word2(4u, 2u, 0u, 0u, 1u, 0u) : i == 1u ? word2(4u, 0u, 2u, 0u, 1u, 0u) :
                        i == 2u ? word2(4u, 0u, 0u, 2u, 1u, 0u) : i == 3u ? word2(4u, 0u, 0u, 0u, 2u, 0u) : word2(4u, 0u, 0u, 0u, 1u, 4u));
        m.len = 32u;
        drive(NO_EVENT);
        assert(!any(&s.saved) && s.autos && !m.service_opens && !m.writes);
        shutdown_plugin();
    }
}

/* a file that is right on the card arrives with a wrong byte: read once more at once, at start and when chosen */
static void test_misread(void) {
    static const struct { uint32_t file, at; } wrong[] = {
        {FILE_BG, 9u}, {FILE_BG, HEADER + 500000u}, {FILE_LINES, 3u}, {FILE_LINES, HEADER + 1u}, {FILE_LINES, HEADER + 9000u},
        {FILE_FONT, HEADER + FONT_SIZE - 1u}, {FILE_FONT + 4u, HEADER + 100u}};
    const Choice all = look(1u, 8u, 1u, 1u, 1u);
    for (uint32_t i = 0u; i < sizeof wrong / sizeof *wrong; ++i) {
        for (uint32_t flips = 1u; flips < 3u; ++flips) {
            saved_file(1u, 0u);
            m.flips = flips; m.flip_file = wrong[i].file; m.flip_at = wrong[i].at;
            drive(NO_EVENT);
            assert(same(&s.active, all) && s.note == FINE && !m.flips && file_word() == word2(8u, 1u, 1u, 1u, 1u, 0u) && m.commits == 1u);
            assert(m.notes == flips && m.note[flips - 1u].what == PORT_THEME_NOTE_SHOWN && m.note[flips - 1u].attempt == flips);
            assert(!strcmp(m.note[flips - 1u].step, flips == 1u ? "read twice" : ""));
            if (flips == 2u) assert(m.note[0].what == PORT_THEME_NOTE_AGAIN && !strcmp(m.note[0].step, m.flip_at < HEADER ? "header" : m.flip_file == FILE_LINES ? "send" : "read"));
            shutdown_plugin();
        }
        saved_file(0u, 0u);
        drive(NO_EVENT);
        m.flips = 1u; m.flip_file = wrong[i].file; m.flip_at = wrong[i].at;
        drive_row(m.flip_file == FILE_BG ? ROW_BG : m.flip_file == FILE_LINES ? ROW_LINES : m.flip_file == FILE_FONT ? ROW_FONT : ROW_NUMS, 1u);
        assert(any(&s.active) && s.note == FINE && !m.flips && m.notes == 1u && !m.note[0].restore && !strcmp(m.note[0].step, "read twice"));
        /* the next choice has its own second reading */
        drive_row(ROW_PAL, 2u);
        assert(s.active.part[PAL] == 2u && m.notes == 2u && !m.note[1].step[0]);
        shutdown_plugin();
    }
    /* another choice while it is read the second time */
    saved_file(1u, 0u);
    m.flips = 1u; m.flip_file = FILE_LINES; m.flip_at = HEADER + 1u;
    while (m.flips || m.flipped || m.offset < 90000u) step();
    assert(s.reread && s.restoring);
    drive_row(ROW_PAL, 2u);
    assert(s.active.part[PAL] == 2u && s.active.part[LINES] == 1u && !s.reread && m.commits == 1u);
    shutdown_plugin();
}

static void test_stream(void) {
    init();
    synthetic(7u);
    m.max_piece = 4097u;
    m.limit = 517u;
    m.test_busy = 3u;
    drive(1u);
    assert(s.active.part[BG] == 1u && s.saved.part[BG] == 1u && m.writes == 1u && m.commits == 1u);
    uint32_t previous = m.live;
    synthetic(3u);
    m.bad_commit = 1;
    drive(2u);
    assert(m.live == 0u && s.active.part[BG] == 0u && m.reverts == 1u && m.writes == 1u && s.saved.part[BG] == 1u);
    m.bad_commit = 0;
    drive(2u);
    assert(m.live != previous && m.commits == 2u && m.writes == 2u && s.saved.part[BG] == 2u);
    drive(0u);
    assert(m.reverts == 2u && m.writes == 3u && !s.saved.part[BG] && !s.active.part[BG]);
    shutdown_plugin();
}

static void test_reject(void) {
    synthetic(5u);
    for (int i = 0; i < 19; ++i) {
        init();
        switch (i) {
        case 0: m.unavailable = 1; break;
        case 1: m.unsupported = 1; break;
        case 2: m.missing = 1; break;
        case 3: image[0] ^= 1u; break;
        case 4: image[8] ^= 1u; break;
        case 5: image[24] ^= 1u; break;
        case 6: image[HEADER + 12] ^= 1u; break;
        case 7: --m.file_size; break;
        case 8: ++m.file_size; break;
        case 9: m.bad_ack = 1; break;
        case 10: m.test_busy = RETRIES + 1u; break;
        case 11: m.partial = 1; break;
        case 12: m.mismatch = 1; break;
        case 13: m.bad_close = 1; break;
        case 14: m.bad_commit = 1; break;
        case 15: m.max_piece = 1u; break;
        case 16: image[16] ^= 1u; break;
        case 17: memset(image + 20, 0, 4u); break;
        case 18: m.file_size = HEADER - 1u; break;
        }
        drive(3u);
        assert(!s.active.part[BG] && !m.writes && s.note != FINE && s.note != LOADING);
        if (i == 11 || i == 12) assert(m.reverts == 1u);
        else assert(!m.commits);
        shutdown_plugin();
        if ((i >= 3 && i <= 6) || i == 16 || i == 17) synthetic(5u);
    }
    for (int i = 0; i < 2; ++i) {
        init();
        m.write_failed = i;
        m.write_close_failed = !i;
        drive(1u);
        assert(s.active.part[BG] == 1u && !s.saved.part[BG] && s.note == NOT_SAVED);
        shutdown_plugin();
        assert(m.reverts == 1u);
    }
}

static void test_interruption(void) {
    for (int i = 0; i < 3; ++i) {
        init();
        drive(NO_EVENT);
        m.choice_row = ROW_BG;
        m.choice = 1u;
        for (int k = 0; k < 1000 && m.offset < 30000u; ++k) step();
        assert(m.receiving && m.src_handle && m.offset >= 30000u);
        if (i) {
            drive(i == 1 ? 0u : 3u);
            assert(m.aborts == 1u && s.active.part[BG] == (i == 1 ? 0u : 3u));
            assert(m.writes == (i == 1 ? 0u : 1u));
        }
        shutdown_plugin();
        if (!i) assert(m.reverts == 1u && !m.writes);
    }
}

int main(int argc, char **argv) {
    assert(argc == 1 || argc == 4);
    test_start();
    test_palettes();
    test_font();
    test_shooting();
    test_auto();
    test_misread();
    test_stream();
    test_reject();
    test_interruption();
    puts("ui_theme PASS: default Off, settings of 0.2.0, CFG 3-word, 6 rows, 9 palettes, fonts, shooting icons, restore at start, all combined, stream, busy, 19 refusals, switch, cancellation, stop");
    if (argc == 4) {
        init();
        for (uint32_t i = 1u; i < BG_OPTIONS; ++i) {
            FILE *f = fopen(argv[i], "rb");
            assert(f && fread(image, 1u, sizeof image, f) == HEADER + RGB_BYTES && feof(f));
            assert(!fclose(f));
            drive(i);
            assert(s.active.part[BG] == i && s.saved.part[BG] == i && m.commits == i && m.writes == i);
            printf("%s PASS: %u RGB bytes, CRC32 %08x\n", bg_choices[i].name, m.offset, m.live);
        }
        drive_row(ROW_PAL, 1u);
        assert(s.active.part[BG] == 3u && s.active.part[PAL] == 1u && m.commits == 4u && m.writes == 4u);
        printf("Glacier+Jade PASS: combined key %08x\n", m.live);
        drive_row(ROW_BG, 0u);
        drive_row(ROW_PAL, 0u);
        shutdown_plugin();
    }
    return 0;
}
