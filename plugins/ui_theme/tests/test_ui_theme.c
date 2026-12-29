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

enum { MENU = 1, CFG, FILES, THEME, ROW_PAL = 11, ROW_BG = 12, NO_EVENT = 100 };
#define FD UINT64_C(0x500000001)
#define TX UINT64_C(0x600000001)
static uint8_t image[HEADER + RGB_BYTES + 1u];
static FxServiceExchange ex;
static FxServiceModule api;
static struct {
    uint8_t record[Z502_CFG_BYTES + 1u];
    uint32_t len, choice, choice_row, wrong, file_size, limit, position, max_piece;
    uint32_t pal_ready, bg_ready, registered_pal, registered_bg;
    uint32_t service_opens, reads, writes, commits, reverts, aborts;
    uint32_t goal, goal_data, offset, live, receiving, test_busy, held, cfg_handle, src_handle;
    uint32_t colour_batches, accent_count, chrome_count;
    int unsupported, no_colours, unavailable, missing, bad_ack, bad_commit, partial, mismatch, bad_close;
    int write_failed, write_close_failed, read_close_failed, writing, bad_colours;
    uint32_t cfg_open_io_fails, query_not_ready;
    FxZ63Menu2ListChunk list_pal, list_bg;
} m;

static void init(void) {
    memset(&s, 0, sizeof s);
    memset(&ex, 0, sizeof ex);
    memset(&m, 0, sizeof m);
    m.choice = NO_EVENT;
    m.choice_row = ROW_BG;
    m.limit = FX_SERVICE_BYTES;
    m.file_size = HEADER + RGB_BYTES;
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

#define GET(T, what) T what; assert(q->bytes == sizeof(T)); memcpy(&what, q->data, sizeof(T))
#define GIVE(what) do { memcpy(r->data, &(what), sizeof(what)); r->bytes = sizeof(what); } while (0)

static void menu_mock(uint32_t op, const FxServiceRequest *q, FxServiceReply *r) {
    assert((op >> 8) == FX_Z63_MENU2_VERSION);
    switch (op & 255u) {
    case FX_Z63_MENU2_REGISTER: {
        GET(FxZ63Menu2Row, item);
        assert(item.control == FX_Z63_MENU2_CONTROL_LIST && item.visible && item.enabled);
        assert(item.place == FX_Z63_MENU_PLACE_CAT_SYSTEM);
        if (!strcmp(item.id, "z502_ui_palette")) {
            assert(!m.registered_pal && item.order == 89);
            m.registered_pal = 1u;
            r->value[0] = ROW_PAL;
        } else {
            assert(!strcmp(item.id, "z502_ui_theme") && !m.registered_bg && item.order == 90);
            m.registered_bg = 1u;
            r->value[0] = ROW_BG;
        }
        break;
    }
    case FX_Z63_MENU2_LIST_SET: {
        GET(FxZ63Menu2ListChunk, list);
        if (list.handle == ROW_PAL) {
            assert(m.registered_pal && list.count == PALETTES && list.total == PALETTES);
            assert(list.selected < PALETTES);
            for (size_t i = 0u; i < list.count; ++i)
                assert(list.labels[i][FX_Z63_MENU2_LIST_LABEL_UTF16 - 1u] == 0u);
            m.list_pal = list;
            m.pal_ready = 1u;
        } else {
            assert(m.registered_bg && list.handle == ROW_BG && list.count == BG_OPTIONS && list.total == BG_OPTIONS);
            assert(list.selected < BG_OPTIONS);
            for (size_t i = 0u; i < list.count; ++i)
                assert(list.labels[i][FX_Z63_MENU2_LIST_LABEL_UTF16 - 1u] == 0u);
            m.list_bg = list;
            m.bg_ready = 1u;
        }
        break;
    }
    case FX_Z63_MENU2_EVENT: {
        GET(FxZ63MenuHandle, item);
        assert((item.handle == ROW_PAL || item.handle == ROW_BG) && m.pal_ready && m.bg_ready);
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
        assert(!m.src_handle && !m.receiving);
        uint32_t vals[3];
        assert(z502_cfg_decode(w.record, sizeof w.record, CFG_NAME, vals));
        assert(vals[0] == s.active_bg && vals[2] == s.active_pal);
        assert(vals[1] == (s.active_bg ? s.bg_crc : 0u));
        assert((!vals[0] && !vals[2]) || m.commits);
        m.len = m.write_failed ? 31u : 32u;
        memcpy(m.record, w.record, m.len);
        r->value[0] = m.len;
        ++m.writes;
        return;
    }
    GET(FxFileRequest, file);
    if (op == FX_FILE_OPEN) {
        assert(!m.cfg_handle && m.pal_ready && m.bg_ready && !strcmp(file.name, "UITHEME.CFG"));
        assert(file.mode == FX_FILE_READ_ONLY || file.mode == FX_FILE_WRITE_TRUNCATE);
        m.writing = file.mode == FX_FILE_WRITE_TRUNCATE;
        if (!m.writing && m.cfg_open_io_fails) { --m.cfg_open_io_fails; r->result = FX_IO; return; }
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
    if (op == FX_FILE_OPEN) {
        assert(!m.src_handle && s.target_bg && s.target_bg < BG_OPTIONS);
        assert(!strcmp(file.name, bg_choices[s.target_bg].path));
        if (m.missing) { r->result = FX_EMPTY; return; }
        m.position = 0u;
        m.src_handle = 1u;
        r->value[0] = 3u;
    } else if (op == FX_FILE_READ) {
        assert(m.src_handle && file.handle == 3u && file.bytes && file.bytes <= FX_SERVICE_BYTES);
        uint32_t n = m.file_size - m.position;
        if (n > file.bytes) n = file.bytes;
        if (n > m.limit) n = m.limit;
        if (m.limit < FX_SERVICE_BYTES && m.position < HEADER && n > 7u) n = 7u;
        ++m.reads;
        memcpy(r->data, image + m.position, n);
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
            else if (num == 481u) assert(alpha == 0x80u);
            else assert(alpha == 0xffu);
        }
    }
    if (m.colour_batches == 0u) {
        assert(c->count == ACCENT_COUNT);
        m.accent_count = c->count;
    } else if (m.colour_batches == 1u) {
        assert(c->count == CHROME_COUNT);
        m.chrome_count = c->count;
    } else assert(0);
    ++m.colour_batches;
}

static void theme_mock(uint32_t op, const FxServiceRequest *q, FxServiceReply *r) {
    if (op == PORT_THEME_QUERY) {
        assert(!q->bytes);
        uint32_t parts = 0u;
        if (!m.unsupported) parts |= PORT_THEME_PART_BACKGROUND;
        if (!m.no_colours) parts |= PORT_THEME_PART_COLOURS;
        PortThemeInfo info = {
            .abi = 1u, .bytes = sizeof info, .picture_width = W, .picture_height = H,
            .colours = 555u, .gradient_colours = 48u,
            .look = m.live ? PORT_THEME_LOOK_THEME : PORT_THEME_LOOK_STOCK,
            .parts = parts,
            .piece_max = m.max_piece, .key = m.live,
            .why = m.query_not_ready ? (--m.query_not_ready, PORT_THEME_WHY_OTHER) : PORT_THEME_WHY_NONE
        };
        if (m.mismatch && m.live) ++info.key;
        GIVE(info);
    } else if (op == PORT_THEME_BEGIN) {
        GET(PortThemeBegin, b);
        assert(!m.receiving && !b.icons && !b.reserved);
        uint32_t expected_bytes = s.target_bg ? RGB_BYTES : 0u;
        uint32_t expected_key = compute_key(s.target_bg, s.target_bg ? z502_cfg_get32(image + 20) : 0u, s.target_pal);
        assert(b.data_bytes == expected_bytes && b.key == expected_key);
        char expected_name[40];
        format_name(expected_name, s.target_bg, s.target_pal);
        assert(!strcmp(b.name, expected_name));
        m.goal = b.key;
        m.goal_data = b.data_bytes;
        m.receiving = 1u;
        m.offset = 0u;
        m.colour_batches = 0u;
        r->value[0] = TX;
    } else if (op == PORT_THEME_COLOURS) {
        assert(m.receiving && q->bytes >= 24u && q->bytes <= sizeof(PortThemeColours));
        PortThemeColours c;
        memcpy(&c, q->data, q->bytes);
        if (m.bad_colours) { r->result = FX_ARGUMENT; return; }
        verify_colour_batch(&c, q->bytes);
    } else if (op == PORT_THEME_BACKGROUND) {
        GET(PortThemeBackground, bg);
        assert(m.receiving && m.goal_data == RGB_BYTES && bg.transaction == TX && bg.part == PORT_THEME_PICTURE_PIXELS);
        assert(!bg.tab_colour && bg.bytes == RGB_BYTES && bg.crc == z502_cfg_get32(image + 20) && !bg.first.bytes);
        r->value[0] = RGB_BYTES;
    } else if (op == PORT_THEME_DATA) {
        GET(PortThemeData, d);
        assert(m.receiving && d.transaction == TX && d.piece.bytes && !d.piece.reserved);
        assert(d.piece.bytes <= m.max_piece && d.piece.bytes <= RGB_BYTES - m.offset);
        assert(d.piece.address == (uintptr_t)s.buffer);
        assert(!memcmp((const void *)(uintptr_t)d.piece.address, image + HEADER + m.offset, d.piece.bytes));
        if (m.test_busy) { --m.test_busy; r->result = FX_BUSY; return; }
        m.offset += d.piece.bytes;
        r->value[0] = RGB_BYTES - m.offset;
        if (m.bad_ack) ++r->value[0];
    } else if (op == PORT_THEME_COMMIT) {
        GET(PortThemeEnd, end);
        assert(!m.src_handle && !(m.held & (1u << FILES)));
        assert(m.receiving && end.transaction == TX && m.offset == m.goal_data);
        if (s.target_pal) assert(m.colour_batches == 2u && m.accent_count == ACCENT_COUNT && m.chrome_count == CHROME_COUNT);
        else assert(m.colour_batches == 0u);
        m.receiving = 0u;
        if (m.bad_commit) { r->result = FX_STATE; return; }
        ++m.commits;
        m.live = m.goal;
        if (m.partial) r->value[0] = PORT_THEME_LEFT_BACKGROUND;
    } else if (op == PORT_THEME_ABORT) {
        GET(PortThemeEnd, end);
        assert(end.transaction == TX);
        if (!m.receiving) r->result = FX_STALE;
        m.receiving = 0u;
        ++m.aborts;
    } else {
        assert(op == PORT_THEME_REVERT && !q->bytes);
        m.live = m.receiving = 0u;
        ++m.reverts;
    }
}

static void step(void) {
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
        assert(h && ((m.pal_ready && m.bg_ready) || h == MENU) && q->arg[1] == 1u && !(m.held & (1u << h)));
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
    for (uint32_t i = 0u; i < 6000u; ++i) {
        step();
        if (s.phase == POLL && s.after_poll == POLL && !s.restoring && m.choice == NO_EVENT && ex.reply.result == FX_EMPTY) {
            assert(!m.cfg_handle && !m.src_handle && !m.receiving && !s.tx);
            assert(!s.files && !s.file && (!s.theme == (!s.active_bg && !s.active_pal)));
            assert(m.live == s.key && (!(s.active_bg || s.active_pal) == !s.key));
            assert(m.list_bg.labels[s.active_bg][0] == '*');
            assert(m.list_pal.labels[s.active_pal][0] == '*');
            return;
        }
    }
    assert(0 && "exchange did not settle");
}

static void drive(uint32_t choice) { drive_row(ROW_BG, choice); }

static void shutdown_plugin(void) {
    api.event = FX_EVENT_STOP;
    ex.reply.sequence = 0u;
    for (int i = 0; i < 10; ++i) step();
    assert(!m.live && !m.receiving && !m.held && !m.cfg_handle && !m.src_handle);
}

static void test_start(void) {
    init();
    assert(fenestra_module_entry(NULL) != 0);
    drive(NO_EVENT);
    drive(4u);
    drive_row(ROW_PAL, 7u);
    m.wrong = 1u;
    drive(2u);
    drive(0u);
    assert(!s.active_bg && !s.active_pal && !m.service_opens && !m.reads && !m.writes);
    shutdown_plugin();
    synthetic(5u);
    for (uint32_t i = 0u; i < 7u; ++i) {
        init();
        z502_cfg_encode(m.record, CFG_NAME, i == 2u ? 9u : 2u, 42u, i == 3u ? 9u : 4u);
        if (i == 1u) m.record[17] ^= 32u;
        m.len = i == 4u ? 31u : i == 5u ? 33u : 32u;
        m.read_close_failed = (i == 6u);
        if (!i) {
            /* Also exercise transient PrFILE2 FX_IO on CFG_ROPEN and early-boot WHY_OTHER retry. */
            m.cfg_open_io_fails = 2u;
            m.query_not_ready = 2u;
        }
        drive(NO_EVENT);
        assert(!m.writes);
        if (!i) {
            assert(m.service_opens == 3u && m.commits == 1u);
            assert(s.active_bg == 2u && s.active_pal == 4u);
            assert(s.saved_bg == 2u && s.saved_pal == 4u);
            assert(m.list_bg.labels[2][0] == '*' && m.list_pal.labels[4][0] == '*');
            drive(0u);
            assert(!s.active_bg && s.active_pal == 4u && !s.saved_bg && s.saved_pal == 4u && m.writes == 1u);
            drive_row(ROW_PAL, 0u);
            assert(!s.active_bg && !s.active_pal && !s.saved_bg && !s.saved_pal && m.writes == 2u);
        } else {
            assert(!m.service_opens && !m.reads && !s.active_bg && !s.active_pal);
            assert(!s.saved_bg && !s.saved_pal);
        }
        shutdown_plugin();
    }
}

static void test_palettes(void) {
    init();
    synthetic(9u);
    /* Palette-only: data_bytes == 0, no file reads, 2 colour batches */
    drive_row(ROW_PAL, 1u);
    assert(s.active_pal == 1u && !s.active_bg && s.saved_pal == 1u && !s.saved_bg);
    assert(m.reads == 0u && m.commits == 1u && m.writes == 1u && m.reverts == 0u);
    assert(m.live == (PAL_KEY_BASE | 1u));
    /* Switching palette A -> B directly without revert */
    drive_row(ROW_PAL, 4u);
    assert(s.active_pal == 4u && !s.active_bg && m.commits == 2u && m.writes == 2u && m.reverts == 0u);
    assert(m.live == (PAL_KEY_BASE | 4u));
    /* Combine palette 4 + bg 1 in one transaction */
    drive_row(ROW_BG, 1u);
    assert(s.active_pal == 4u && s.active_bg == 1u && m.commits == 3u && m.writes == 3u && m.reverts == 0u);
    assert(m.live == compute_key(1u, z502_cfg_get32(image + 20), 4u));
    /* Switch bg 1 -> 2: reverts first while preserving active_pal == 4 */
    synthetic(3u);
    drive_row(ROW_BG, 2u);
    assert(s.active_pal == 4u && s.active_bg == 2u && m.commits == 4u && m.reverts == 1u);
    assert(m.live == compute_key(2u, z502_cfg_get32(image + 20), 4u));
    /* Switch bg Off while keeping palette 4 active (no full revert) */
    drive_row(ROW_BG, 0u);
    assert(s.active_pal == 4u && !s.active_bg && m.commits == 5u && m.reverts == 1u);
    assert(m.live == (PAL_KEY_BASE | 4u));
    /* Palette back to Stock -> full REVERT */
    drive_row(ROW_PAL, 0u);
    assert(!s.active_pal && !s.active_bg && !s.saved_pal && !s.saved_bg && m.reverts == 2u);
    /* Missing colours capability */
    m.no_colours = 1;
    drive_row(ROW_PAL, 2u);
    assert(!s.active_pal && s.note == NO_PORT);
    m.no_colours = 0;
    /* Colours call failure aborts transaction */
    m.bad_colours = 1;
    drive_row(ROW_PAL, 3u);
    assert(!s.active_pal && s.note == FAILED && m.aborts == 1u);
    shutdown_plugin();
}

static void test_stream(void) {
    init();
    synthetic(7u);
    m.max_piece = 4097u;
    m.limit = 517u;
    m.test_busy = 3u;
    drive(1u);
    assert(s.active_bg == 1u && s.saved_bg == 1u && m.writes == 1u && m.commits == 1u);
    uint32_t previous = m.live;
    synthetic(3u);
    m.bad_commit = 1;
    drive(2u);
    assert(m.live == 0u && s.active_bg == 0u && m.reverts == 1u && m.writes == 1u && s.saved_bg == 1u);
    m.bad_commit = 0;
    drive(2u);
    assert(m.live != previous && m.commits == 2u && m.writes == 2u && s.saved_bg == 2u);
    drive(0u);
    assert(m.reverts == 2u && m.writes == 3u && !s.saved_bg && !s.active_bg);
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
        assert(!s.active_bg && !m.writes && s.note != FINE && s.note != LOADING);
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
        assert(s.active_bg == 1u && !s.saved_bg && s.note == NOT_SAVED);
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
            assert(m.aborts == 1u && s.active_bg == (i == 1 ? 0u : 3u));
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
    test_stream();
    test_reject();
    test_interruption();
    puts("ui_theme PASS: default Off, CFG 3-word, 2 rows, 7 palettes, bg+palette combine, stream, busy, 19 refusals, switch, cancellation, stop");
    if (argc == 4) {
        init();
        for (uint32_t i = 1u; i < BG_OPTIONS; ++i) {
            FILE *f = fopen(argv[i], "rb");
            assert(f && fread(image, 1u, sizeof image, f) == HEADER + RGB_BYTES && feof(f));
            assert(!fclose(f));
            drive(i);
            assert(s.active_bg == i && s.saved_bg == i && m.commits == i && m.writes == i);
            printf("%s PASS: %u RGB bytes, CRC32 %08x\n", bg_choices[i].name, m.offset, m.live);
        }
        drive_row(ROW_PAL, 1u);
        assert(s.active_bg == 3u && s.active_pal == 1u && m.commits == 4u && m.writes == 4u);
        printf("Glacier+Jade PASS: combined key %08x\n", m.live);
        drive_row(ROW_BG, 0u);
        drive_row(ROW_PAL, 0u);
        shutdown_plugin();
    }
    return 0;
}
