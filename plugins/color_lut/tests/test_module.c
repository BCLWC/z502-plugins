/* The real entry against a make-believe menu, card and camera service. Needs the SDK headers; without them only the
 * other tests of this folder say something. */
#include <stdio.h>
#if !__has_include("port_color_lut.h")
int main(void) { puts("skipped: SDK with port_color_lut.h required"); return 0; }
#else
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "../module.c"
#define same same_in_cube
#include "../cube.c"
#undef same
#define same same_in_recipes
#define is_space is_space_in_recipes
#include "../recipes.c"
#undef same
#undef is_space
#include "../grade_fit.c"
#include "../log.c"

enum { MENU_TOKEN = 51, ROW = 7, FILES_TOKEN = 60, LUT_TOKEN = 89, CARD_TOKEN = 97, IMENU_TOKEN = 105 };
static FxServiceExchange ex;
static FxServiceModule api;
#define Q ex.request

/* ---- card ---- */
static struct { char name[64]; char *data; size_t size; } card[8];
static unsigned files_on_card, opens;
static int open_file = -1, files_bound;
static size_t file_at;
static char *put_file(const char *name, const char *data) {
    unsigned i = 0;
    while (i < files_on_card && strcmp(card[i].name + 5, name)) ++i;
    if (i == files_on_card) ++files_on_card;
    snprintf(card[i].name, sizeof(card[i].name), "LUTS\\%s", name);
    free(card[i].data);
    card[i].size = strlen(data);
    card[i].data = malloc(card[i].size + 1);
    return strcpy(card[i].data, data);
}
static void put_cube(const char *name, int n, double gain) {
    char *text = malloc((size_t)(n * n * n + 1) * 40), *o = text + snprintf(text, 40, "LUT_3D_SIZE %d\n", n);
    for (int i = 0; i < n * n * n; ++i)
        o += snprintf(o, 40, "%.6f %.6f %.6f\n", gain * (i % n) / (n - 1), gain * (i / n % n) / (n - 1), gain * (i / n / n) / (n - 1));
    put_file(name, text);
    free(text);
}

/* the log file. Written only while no photo was taken for a while, or after the log was switched off */
static char *book;
static size_t book_size;                    /* the text of all files, one after another */
static uint32_t card_bound, book_open, writes, books;       /* books: the files 1..books are on the card */
static uint64_t last_photo;
/* the settings: 32 bytes or none */
static uint8_t kept_file[32];
static uint32_t kept_bytes, keeps, keep_open, card_is_out;

/* ---- camera ---- */
static ColorLutLogEntry taken[COLOR_LUT_LOG_KEPT];
static uint32_t last_taken, recording, log_asks, restores;
static uint32_t no_log;                     /* the answer of a Port without the log */
static uint32_t switched;                   /* the main switch is off: the answer of the binding of before */
static uint8_t table[33 * 33 * 33 * 6], in_use[sizeof(table)];
static uint32_t staged, want_bytes, use_bytes, use_crc, lut_bound, menu_bound, commits, swap;
static ColorLutStatus cam;
static ColorLutLiveStatus view;     /* live view */
static uint32_t view_asks, view_gone;       /* the second: the camera does not do it */
static uint32_t no_grades;                  /* the answer of a Port without grades */
static uint32_t coming;                     /* the domain of what is staged */
static uint32_t base_coming, photo_base, view_base, no_base;   /* on the Neutral Picture Control; the answer of a Port without it */
static uint8_t seen[sizeof(ColorLutGrade)]; /* what live view has, if any */
static uint32_t has_seen, own_view, no_own; /* own_view: photos have something else; no_own: the answer of a Port without that */
static uint32_t previews;                   /* COMMITs for live view alone */
static void nothing(void) {
    has_seen = own_view = 0;
    view.on = view.built = 0;
}

/* ---- the third row of the i menu, as the Port has it ---- */
static struct { FxImenuRowReply next; char name[FX_IMENU_ROW_MAX][FX_IMENU_ROW_NAME]; uint32_t total, part, active, busy, was_busy, bound, lists, asks, button, buttons; } imenu;
static uint32_t imenu_focus;                /* flags that every answer of the row has */
static uint32_t button_no;                  /* the answer to FOR_BUTTON; 0: the Port has it */
static uint32_t imenu_no = FX_ARGUMENT;     /* the answer to the open; FX_OK: it is there */

/* ---- menu ---- */
static char shown[FX_Z63_MENU2_LIST_MAX][64];
static uint32_t shown_rows, selected;
static struct { uint32_t row, value; } events[8];
static uint32_t event_count, registered;
static FxZ63Menu2Row rows_[ROWS];           /* as the Port keeps them */
static int waiting;     /* the module asked for all events and there was none */
/* The tests count on: after the filters come Mode, Live view, Reload, the two about photos, and Log. */
static uint32_t which(uint32_t row) {
    static const uint8_t after[] = {MODE, LIVE_VIEW, LOAD, PHOTOS, LAST, LOG_ROW};
    if (row && !s.recipes.count) return LOAD;
    return row > s.recipes.count && row <= s.recipes.count + sizeof(after) ? after[row - s.recipes.count - 1] : FILTER;
}
static void press(uint32_t row) {
    const uint32_t at = which(row);
    waiting = 0;
    if (at == PHOTOS || at == LAST) return;
    if (at == FILTER) selected = row;       /* the menu moves its mark, and turns its switches */
    if (rows_[at].option_count > 1) row = rows_[at].value = !rows_[at].value;
    else if (at == LOAD) row = 0;
    events[event_count].row = at;
    events[event_count++].value = row;
}

static uint32_t fail_op, fail_result, fail_times;   /* the request to refuse, 0: none */
static int refused(uint32_t op) {
    if (fail_op != op || !fail_times) return 0;
    --fail_times;
    return 1;
}
enum { OP_FILES = 1, OP_OPEN, OP_READ, OP_LUT, OP_BEGIN, OP_CHUNK, OP_COMMIT, OP_QUERY, OP_LIST, OP_CLOSE_LUT, OP_LIVE,
       OP_SHOW, OP_ROW_OPEN, OP_ROW_LIST, OP_ROW_ASK, OP_ROW_BUTTON, OP_ROW_CLOSE, OP_LOG, OP_RESTORE, OP_SAVE_BIND, OP_SAVE_OPEN, OP_SAVE_WRITE, OP_SAVE_SHORT, OP_SAVE_CLOSE, OP_KEPT_OPEN, OP_KEPT_READ };

static void photo(void) {
    last_photo = api.time_ms;
    if (!recording) return;
    const uint32_t mode = !use_bytes ? 0 : use_bytes == 800 ? 2 : 1;
    ++last_taken;
    ColorLutLogEntry e = {.number = last_taken, .start_ms = (uint32_t)api.time_ms, .encode_us = 30000, .lut_us = mode == 1 ? 500000 : 0,
        .size = 5568 | 3712u << 16, .crc32 = mode ? use_crc : 0, .buffer = last_taken, .path = COLOR_LUT_PATH_MAIN, .mode = (uint8_t)mode,
        .result = mode == 1 ? COLOR_LUT_SKIP_NONE : COLOR_LUT_RESULT_PLAIN};
    taken[last_taken % COLOR_LUT_LOG_KEPT] = e;
}

static uint32_t answer_card(FxServiceReply *a) {
    FxFileRequest f;
    assert(card_bound);
    assert(Q.bytes >= sizeof(f));
    memcpy(&f, Q.data, sizeof(f));
    if (Q.arg[2] == FX_FILE_OPEN) {
        if (f.mode == FX_FILE_WRITE_TRUNCATE) {
            assert(!book_open && !keep_open && Q.bytes == sizeof(f) && !f.handle && !f.bytes && !strcmp(f.name, "COLORLUT.CFG"));
            if (refused(OP_SAVE_OPEN)) return fail_result;
            if (card_is_out) return FX_IO;
            keep_open = 1;
            kept_bytes = 0;
            a->value[0] = 11;
            return FX_OK;
        }
        /* as the camera does it: never an old file */
        assert(!book_open && Q.bytes == sizeof(f) && f.mode == FX_FILE_CREATE_EXCLUSIVE && !f.handle && !f.bytes);
        assert(strlen(f.name) == 11 && !strncmp(f.name, "LUT_", 4) && !strcmp(f.name + 7, ".CSV"));
        const uint32_t number = (uint32_t)atoi(f.name + 4);
        assert(number && number <= 999);
        if (refused(OP_SAVE_OPEN)) return fail_result;
        if (number <= books) { a->value[3] = 0x80000002u; return FX_IO; }
        books = number;
        book_open = 1;
        a->value[0] = 9;
        return FX_OK;
    }
    if (keep_open) {
        assert(f.handle == 11);
        if (Q.arg[2] == FX_FILE_CLOSE) {
            assert(Q.bytes == sizeof(f));
            if (refused(OP_SAVE_CLOSE)) { if (fail_result != FX_BUSY) keep_open = 0; return fail_result; }
            keep_open = 0;
            return FX_OK;
        }
        assert(Q.arg[2] == FX_FILE_WRITE && f.bytes == 32 && Q.bytes == sizeof(f) + 32 && !kept_bytes);
        if (refused(OP_SAVE_WRITE)) return fail_result;
        kept_bytes = refused(OP_SAVE_SHORT) ? 16 : 32;
        memcpy(kept_file, Q.data + sizeof(f), kept_bytes);
        a->value[0] = kept_bytes;
        ++keeps;
        return FX_OK;
    }
    assert(book_open && f.handle == 9);
    if (Q.arg[2] == FX_FILE_CLOSE) {
        assert(Q.bytes == sizeof(f));
        if (refused(OP_SAVE_CLOSE)) { if (fail_result != FX_BUSY) book_open = 0; return fail_result; }
        book_open = 0;
        return FX_OK;
    }
    assert(Q.arg[2] == FX_FILE_WRITE && f.bytes && Q.bytes == sizeof(f) + f.bytes);
    assert(!s.log || api.time_ms - last_photo >= 2900);
    if (refused(OP_SAVE_WRITE)) return fail_result;
    if (refused(OP_SAVE_SHORT)) f.bytes /= 2;
    book = realloc(book, book_size + f.bytes + 1);
    memcpy(book + book_size, Q.data + sizeof(f), f.bytes);
    a->value[0] = f.bytes;
    book_size += f.bytes;
    book[book_size] = 0;
    ++writes;
    return FX_OK;
}

static uint32_t answer_imenu(FxServiceReply *a) {
    assert(imenu.bound);
    if (switched) { imenu.total = imenu.button = 0; return switched; }
    if (Q.arg[2] == FX_IMENU_ROW_LIST) {
        FxImenuRowList v;
        assert(Q.bytes == sizeof(v));
        memcpy(&v, Q.data, sizeof(v));
        if (refused(OP_ROW_LIST)) return fail_result;
        assert(v.total && v.total <= FX_IMENU_ROW_MAX && v.active < v.total && v.count && v.count <= FX_IMENU_ROW_CHUNK && !strcmp(v.label, "LUT"));
        if (!v.offset) imenu.part = 0;
        assert(v.offset == imenu.part && v.offset + v.count <= v.total);
        for (uint32_t i = 0; i < v.count; ++i) {
            const char *end = memchr(v.name[i], 0, FX_IMENU_ROW_NAME);
            const size_t n = end ? (size_t)(end - v.name[i]) : FX_IMENU_ROW_NAME;
            assert(n && n < FX_IMENU_ROW_NAME);
            for (size_t k = 0; k < n; ++k) assert(v.name[i][k] >= 0x20 && v.name[i][k] < 0x7f);
            memcpy(imenu.name[v.offset + i], v.name[i], FX_IMENU_ROW_NAME);
        }
        imenu.part += v.count;
        if (imenu.part == v.total) { imenu.total = v.total; imenu.active = v.active; imenu.next.flags &= ~FX_IMENU_ROW_CHOSEN; ++imenu.lists; }
        return FX_OK;
    }
    if (Q.arg[2] == FOR_BUTTON) {
        uint32_t use;
        assert(Q.bytes == sizeof(use) && imenu.total);
        memcpy(&use, Q.data, sizeof(use));
        assert(use <= 1);
        if (refused(OP_ROW_BUTTON)) return fail_result;
        if (button_no) return button_no;
        imenu.button = use;
        ++imenu.buttons;
        return FX_OK;
    }
    FxImenuRowAsk v;
    assert(Q.arg[2] == FX_IMENU_ROW_ASK && Q.bytes == sizeof(v));
    memcpy(&v, Q.data, sizeof(v));
    if (refused(OP_ROW_ASK)) return fail_result;
    if (!imenu.total) { imenu.button = 0; return FX_STATE; }
    assert(v.active < imenu.total && v.busy <= 1);
    ++imenu.asks;
    imenu.active = v.active;
    imenu.busy = v.busy;
    imenu.was_busy |= v.busy;
    imenu.next.flags |= (uint16_t)imenu_focus;
    memcpy(a->data, &imenu.next, sizeof(imenu.next));
    a->bytes = sizeof(imenu.next);
    memset(&imenu.next, 0, sizeof(imenu.next));
    return FX_OK;
}

static uint32_t answer(FxServiceReply *a) {
    const uint32_t op = (uint32_t)Q.arg[0];
    assert(Q.operation == FX_S_PLATFORM && Q.bytes <= FX_SERVICE_BYTES);
    if (op == FX_BIND_OPEN) {
        if (!strcmp((char *)Q.data, "z63.menu")) { assert(!menu_bound); menu_bound = 1; a->value[0] = MENU_TOKEN; return FX_OK; }
        if (!strcmp((char *)Q.data, "z63.file")) {
            if (refused(OP_FILES)) return fail_result;
            assert(!files_bound && Q.arg[1] == 1);
            files_bound = 1;
            a->value[0] = FILES_TOKEN;
            return FX_OK;
        }
        if (!strcmp((char *)Q.data, "card.files")) {
            assert(!card_bound && Q.arg[1] == 1);
            if (refused(OP_SAVE_BIND)) return fail_result;
            card_bound = 1;
            a->value[0] = CARD_TOKEN;
            return FX_OK;
        }
        if (!strcmp((char *)Q.data, FX_IMENU_ROW_BINDING)) {
            assert(!imenu.bound && Q.arg[1] == FX_IMENU_ROW_VERSION);
            if (refused(OP_ROW_OPEN)) return fail_result;
            if (imenu_no) return imenu_no;
            if (switched) return FX_INTERRUPTED;
            imenu.bound = 1;
            a->value[0] = IMENU_TOKEN;
            return FX_OK;
        }
        assert(!strcmp((char *)Q.data, COLOR_LUT_NAME) && Q.arg[1] == COLOR_LUT_VERSION && !lut_bound);
        if (refused(OP_LUT)) return fail_result;
        if (switched) return FX_INTERRUPTED;
        lut_bound = 1;
        a->value[0] = LUT_TOKEN;
        return FX_OK;
    }
    if (op == FX_BIND_CLOSE) {
        /* the answer to the same request got lost before the end */
        if (s.stopping && ((Q.arg[1] == LUT_TOKEN && !lut_bound) || (Q.arg[1] == CARD_TOKEN && !card_bound) || (Q.arg[1] == IMENU_TOKEN && !imenu.bound))) return FX_STALE;
        if (Q.arg[1] == IMENU_TOKEN) {
            assert(imenu.bound);
            if (refused(OP_ROW_CLOSE)) return fail_result;
            imenu.bound = imenu.total = imenu.button = 0;
            return FX_OK;
        }
        if (Q.arg[1] == LUT_TOKEN) {
            assert(lut_bound);
            nothing(); recording = lut_bound = use_bytes = staged = want_bytes = cam.active_grid = 0;
            return refused(OP_CLOSE_LUT) ? fail_result : FX_OK;
        }
        if (Q.arg[1] == FILES_TOKEN) { assert(files_bound); files_bound = 0; open_file = -1; return FX_OK; }
        if (Q.arg[1] == CARD_TOKEN) { assert(card_bound); card_bound = book_open = keep_open = 0; return FX_OK; }
        assert(Q.arg[1] == MENU_TOKEN && menu_bound);
        menu_bound = 0;
        return FX_OK;
    }
    assert(op == FX_BIND_CALL);
    if (Q.arg[1] == MENU_TOKEN) {
        switch (Q.arg[2]) {
        case FX_Z63_MENU2_VERSION << 8 | FX_Z63_MENU2_REGISTER: {
            FxZ63Menu2Row row;
            memcpy(&row, Q.data, sizeof(row));
            assert(Q.bytes == sizeof(row) && row.size == sizeof(row) && row.visible && row.enabled && registered < ROWS && row.title_zh[0]);
            assert(row.place == (registered ? FX_Z63_MENU_PLACE_OWN_PAGE : FX_Z63_MENU_PLACE_CAT_PHOTO));
            assert((row.control == FX_Z63_MENU2_CONTROL_SUBPAGE) == !registered && (row.control == FX_Z63_MENU2_CONTROL_LIST) == (registered == FILTER));
            for (uint32_t i = 0; i < registered; ++i) assert(strcmp(rows_[i].id, row.id) && rows_[i].order != row.order + (i ? 0 : 1000));
            rows_[registered++] = row;
            a->value[0] = ROW + registered - 1;
            return FX_OK;
        }
        case FX_Z63_MENU2_VERSION << 8 | FX_Z63_MENU2_UPDATE: {
            FxZ63Menu2Update u;
            assert(Q.bytes == sizeof(u) && registered == ROWS);
            memcpy(&u, Q.data, sizeof(u));
            if (refused(OP_SHOW)) return fail_result;
            assert(u.handle > ROW && u.handle < ROW + ROWS && u.visible == 1 && u.enabled == 1 && !u.reserved);
            FxZ63Menu2Row *const row = &rows_[u.handle - ROW];
            assert(row->option_count && u.value < row->option_count);
            for (uint32_t i = 0; i < FX_Z63_MENU2_OPTIONS; ++i) assert(!u.options[i][FX_Z63_MENU2_OPTION_UTF16 - 1]);
            row->value = u.value;
            memcpy(row->options, u.options, sizeof(u.options));
            return FX_OK;
        }
        case FX_Z63_MENU2_VERSION << 8 | FX_Z63_MENU2_LIST_SET: {
            FxZ63Menu2ListChunk c;
            assert(Q.bytes == sizeof(c));
            memcpy(&c, Q.data, sizeof(c));
            if (refused(OP_LIST)) return fail_result;
            assert(c.handle == ROW + FILTER && !c.reserved && c.total <= 65 && c.count <= 12 && c.offset + c.count <= c.total);
            for (uint32_t i = 0; i < c.count; ++i) {
                char *o = shown[c.offset + i];
                assert(!c.labels[i][23]);
                for (uint32_t k = 0; k < 24; ++k) o[k] = (char)c.labels[i][k];
            }
            shown_rows = c.total;
            selected = c.selected;
            return FX_OK;
        }
        default: {
            assert(Q.arg[2] == (FX_Z63_MENU2_VERSION << 8 | FX_Z63_MENU2_EVENT) && Q.bytes == 8);
            FxZ63MenuHandle h;
            memcpy(&h, Q.data, sizeof(h));
            const uint32_t at = h.handle - ROW;
            uint32_t i = 0;
            while (i < event_count && events[i].row != at) ++i;
            if (i == event_count) { waiting = !event_count && at == LOG_ROW; return FX_EMPTY; }
            const FxZ63Menu2Event e = {h.handle, 1, events[i].value, 0};
            memmove(events + i, events + i + 1, sizeof(events) - (i + 1) * sizeof(events[0]));
            --event_count;
            memcpy(a->data, &e, sizeof(e));
            a->bytes = sizeof(e);
            return FX_OK;
        }
        }
    }
    if (Q.arg[1] == FILES_TOKEN) {
        FxFileRequest f;
        assert(files_bound && Q.bytes == sizeof(f));
        memcpy(&f, Q.data, sizeof(f));
        if (Q.arg[2] == FX_FILE_OPEN) {
            if (!strcmp(f.name, "COLORLUT.CFG")) {
                assert(open_file < 0 && f.mode == FX_FILE_READ_ONLY);
                if (refused(OP_KEPT_OPEN)) return fail_result;
                if (card_is_out) return FX_IO;
                if (!kept_bytes) return FX_EMPTY;
                open_file = 99;
                a->value[0] = 4;
                return FX_OK;
            }
            assert(open_file < 0 && (strcmp(f.name, "LUTS\\RECIPES.TXT") || !lut_bound) && f.mode == FX_FILE_READ_ONLY && memchr(f.name, 0, sizeof(f.name)));
            ++opens;
            if (refused(OP_OPEN)) return fail_result;
            if (card_is_out) return FX_IO;
            for (unsigned i = 0; i < files_on_card; ++i) if (!strcmp(card[i].name, f.name)) open_file = (int)i;
            if (open_file < 0) return FX_EMPTY;
            file_at = 0;
            a->value[0] = 3;
            return FX_OK;
        }
        if (open_file == 99) {
            assert(f.handle == 4);
            if (Q.arg[2] == FX_FILE_CLOSE) { open_file = -1; return FX_OK; }
            if (refused(OP_KEPT_READ)) return fail_result;
            memcpy(a->data, kept_file, a->bytes = kept_bytes);
            return FX_OK;
        }
        assert(open_file >= 0 && f.handle == 3);
        if (Q.arg[2] == FX_FILE_CLOSE) { open_file = -1; return FX_OK; }
        assert(Q.arg[2] == FX_FILE_READ && f.bytes == FX_SERVICE_BYTES);
        if (refused(OP_READ)) return fail_result;
        size_t n = card[open_file].size - file_at;
        if (n > FX_SERVICE_BYTES) n = FX_SERVICE_BYTES;
        memcpy(a->data, card[open_file].data + file_at, n);
        file_at += n;
        a->bytes = (uint32_t)n;
        return FX_OK;
    }
    if (Q.arg[1] == CARD_TOKEN) return answer_card(a);
    if (Q.arg[1] == IMENU_TOKEN) return answer_imenu(a);
    assert(Q.arg[1] == LUT_TOKEN && lut_bound);
    if (switched) { nothing(); recording = use_bytes = staged = want_bytes = cam.active_grid = 0; return switched; }
    if (Q.arg[2] == COLOR_LUT_LOG) {
        ColorLutLog c;
        ColorLutLogPage p = {0};
        assert(Q.bytes == sizeof(c));
        memcpy(&c, Q.data, sizeof(c));
        assert(c.on <= 1);
        ++log_asks;
        if (no_log) return no_log;
        if (refused(OP_LOG)) return fail_result;
        p.on = recording = c.on;
        p.next = c.from && c.from <= last_taken ? c.from : last_taken + 1;
        if (last_taken + 1 - p.next > COLOR_LUT_LOG_KEPT) { p.lost = last_taken + 1 - p.next - COLOR_LUT_LOG_KEPT; p.next += p.lost; }
        while (p.next <= last_taken && p.count < COLOR_LUT_LOG_PAGE) p.entry[p.count++] = taken[p.next++ % COLOR_LUT_LOG_KEPT];
        a->bytes = (uint32_t)(offsetof(ColorLutLogPage, entry) + p.count * sizeof(*p.entry));
        memcpy(a->data, &p, a->bytes);
        return FX_OK;
    }
    if (Q.arg[2] == COLOR_LUT_RESTORE) {
        assert(!Q.bytes);
        if (refused(OP_RESTORE)) return fail_result;
        ++restores;
        nothing();
        use_bytes = staged = want_bytes = cam.active_grid = 0;
        goto status;
    }
    if (Q.arg[2] == COLOR_LUT_STAGE_BEGIN) {
        ColorLutBegin b;
        assert(Q.bytes == sizeof(b));
        memcpy(&b, Q.data, sizeof(b));
        if (refused(OP_BEGIN)) return fail_result;
        if (b.flags & ON_NEUTRAL && no_base) return no_base;
        base_coming = b.flags & ON_NEUTRAL;
        b.flags &= ~(uint32_t)ON_NEUTRAL;
        if (b.kind == COLOR_LUT_KIND_GRADE && no_grades) return no_grades;
        if (b.kind == COLOR_LUT_KIND_GRADE) {
            if (b.domain == COLOR_LUT_DOMAIN_LIVE && no_own) return no_own;
            assert((b.domain == COLOR_LUT_DOMAIN_PHOTO || b.domain == COLOR_LUT_DOMAIN_LIVE) && b.grid == 1 && b.bytes == 800 && !b.flags && !b.reserved);
            want_bytes = b.bytes;
            staged = 0;
            coming = b.domain;
            cam.kinds = 1;
            goto status;
        }
        assert(b.kind == COLOR_LUT_KIND_3D_YCC && b.domain == COLOR_LUT_DOMAIN_PHOTO && !b.reserved);
        assert(b.grid >= 2 && b.grid <= 33 && b.bytes == b.grid * b.grid * b.grid * 6);
        want_bytes = b.bytes;
        staged = 0;
        swap = b.flags;
        coming = b.domain;
        cam.kinds = b.grid;     /* for COMMIT below */
    } else if (Q.arg[2] == COLOR_LUT_STAGE_CHUNK) {
        ColorLutChunk c;
        assert(Q.bytes > 8 && Q.bytes <= sizeof(c));
        memcpy(&c, Q.data, Q.bytes);
        if (refused(OP_CHUNK)) return fail_result;
        assert(c.bytes == Q.bytes - 8 && c.offset == staged && staged + c.bytes <= want_bytes && c.bytes % (want_bytes == 800 ? 2 : 6) == 0);
        memcpy(table + staged, c.data, c.bytes);
        staged += c.bytes;
        return FX_OK;
    } else if (Q.arg[2] == COLOR_LUT_COMMIT) {
        ColorLutCommit c;
        assert(Q.bytes == sizeof(c));
        memcpy(&c, Q.data, sizeof(c));
        if (refused(OP_COMMIT)) return fail_result;
        assert(staged == want_bytes && !c.reserved && c.crc32 == crc32(0, table, staged));
        if (coming == COLOR_LUT_DOMAIN_LIVE) {
            memcpy(seen, table, sizeof(seen));
            has_seen = own_view = 1;
            view_base = base_coming;
            ++previews;
            goto status;
        }
        memcpy(in_use, table, staged);
        use_bytes = staged;
        use_crc = c.crc32;
        photo_base = base_coming;
        cam.active_grid = cam.kinds;
        cam.active_crc32 = c.crc32;
        ++commits;
        if (use_bytes == 800) { memcpy(seen, in_use, sizeof(seen)); has_seen = 1; own_view = 0; view_base = base_coming; }
        else if (!own_view) nothing();
    } else if (Q.arg[2] == COLOR_LUT_LIVE) {
        ColorLutLive c;
        assert(Q.bytes == sizeof(c));
        memcpy(&c, Q.data, sizeof(c));
        assert(c.on <= 1 && !c.reserved && (!c.on || has_seen));         /* never the preview that costs memory */
        if (refused(OP_LIVE)) return fail_result;
        view_asks += !c.on || !view.on;         /* those that change something */
        view.on = view_gone ? 0 : c.on;
        view.built = view.total = 1;
        memcpy(a->data, &view, sizeof(view));
        a->bytes = sizeof(view);
        return FX_OK;
    } else {
        assert(Q.arg[2] == COLOR_LUT_QUERY && !Q.bytes);
        if (refused(OP_QUERY)) return fail_result;
    }
status:
    memcpy(a->data, &cam, sizeof(cam));
    a->bytes = sizeof(cam);
    return FX_OK;
}

static unsigned steps;
static uint32_t idle_ms = 5;
enum { STEPS_MAX = 40000000 };
#define NEVER (UINT64_C(1) << 60)
static int step(void) {
    const uint32_t sequence = Q.sequence, fitted = s.fitting ? s.fit.at : 0u, part_ = s.fitting ? s.fit.part : 0u;
    const int rc = fenestra_module_entry(&api.base);
    assert(!s.fitting || (s.fit.at <= fitted + 3u && (s.fit.part <= part_ + 1u || !part_)));      /* one step for each call, for the 100 ms */
    if (rc) return rc;
    assert(Q.sequence == sequence + 1 && Q.generation == api.generation);
    if (Q.operation != FX_S_PLATFORM) return -1;
    FxServiceReply a = {.sequence = Q.sequence};
    a.result = answer(&a);
    ex.reply = a;
    api.time_ms += a.result == FX_EMPTY ? idle_ms : 5u;
    ++steps;
    return 0;
}
static int run(void) {
    for (int i = 0; i < 40000; ++i) {
        const int rc = step();
        if (rc) return rc;
        if (waiting && s.want == NONE && !event_count && !s.looking && !s.old_list && !s.rowing && s.job != RECIPE && s.job != SHOWING) return 0;
        waiting = 0;
    }
    assert(!"does not come to rest");
    return -2;
}
static void start(void) {
    memset(&s, 0, sizeof(s));
    memset(&ex, 0, sizeof(ex));
    memset(&cam, 0, sizeof(cam));
    memset(&view, 0, sizeof(view));
    memset(&imenu, 0, sizeof(imenu));
    view_asks = view_gone = no_own = previews = 0;
    nothing();
    cam.cache_bytes = 1u << 20;
    free(book);
    book = 0;
    book_size = card_bound = book_open = writes = books = recording = last_taken = log_asks = restores = no_log = switched = 0;
    last_photo = 0;
    kept_bytes = keep_open = keeps = card_is_out = no_base = photo_base = view_base = base_coming = 0;
    lut_bound = menu_bound = registered = files_bound = use_bytes = event_count = fail_op = commits = opens = 0;
    open_file = -1;
    waiting = 0;
    api = (FxServiceModule){.base = {.bytes = sizeof(api), .abi = FX_ABI}, .service_abi = FX_SERVICE_ABI,
                            .owner = 3, .generation = 4, .exchange = &ex, .event = FX_EVENT_TICK, .capabilities = FX_SDK_SIMD};
    s.begun = START_TRIES;      /* the list only when it is asked for, but for by_itself() */
    assert(!run() && menu_bound && registered == ROWS && shown_rows == 1 && !strcmp(shown[0], "* Off"));
    assert(!files_bound && !lut_bound && !opens);    /* nothing is read before the user asks */
    s.fast = s.live = 0;        /* the exact mode without live view, but after usual() */
    s.live_set = 1;
    s.made = NEVER;             /* recipes are made ready only in ready_before() and on the third row */
}
static void usual(void) { s.fast = 1; s.mode = s.live_set = 0; }     /* what the camera begins with */
static void pick(uint32_t row) { press(row); assert(!run() && !files_bound && open_file < 0); }
static void steps_of(unsigned n) { while (n--) assert(!step() && steps < STEPS_MAX); }
static void rest(uint32_t ms) { for (const uint64_t end = api.time_ms + ms; api.time_ms < end;) assert(!step()); waiting = 0; assert(!run()); }
/* a row beside the filters, as the Port writes it: title and value */
static const char *row_text(uint32_t at) {
    static char text[80];
    const FxZ63Menu2Row *const r = &rows_[at];
    char *o = text;
    for (const uint16_t *p = r->title_en; *p; ++p) *o++ = (char)*p;
    if (r->option_count) { *o++ = ':'; *o++ = ' '; for (const uint16_t *p = r->options[r->value]; *p; ++p) *o++ = (char)*p; }
    *o = 0;
    return text;
}
static void expect_at(int from, uint32_t row, const char *text) {
    const uint32_t at = which(row);
    const char *is = at == FILTER ? shown[row] : row_text(at);
    if (at != FILTER) text += 2;
    if (strcmp(is, text)) { printf("line %d, row %u: \"%s\", expected \"%s\"\n", from, row, is, text); assert(0); }
}
#define expect(row, text) expect_at(__LINE__, row, text)
static void state(const char *filter, const char *text) {
    char want[80];
    snprintf(want, sizeof(want), "Filter: %s", filter);
    if (strcmp(row_text(FILTER), want)) { printf("\"%s\", expected \"%s\"\n", row_text(FILTER), want); assert(0); }
    snprintf(want, sizeof(want), "Status: %s", text);
    if (strcmp(row_text(STATE), want)) { printf("\"%s\", expected \"%s\"\n", row_text(STATE), want); assert(0); }
}
/* nothing is kept: the next choice reads and computes */
static void forget(void) { s.cube[0].grid = s.cube[1].grid = 0; memset(s.ready, 0, sizeof(s.ready)); }
static void look_again(void) { rest(1100); }
static void fail(uint32_t op, uint32_t result, uint32_t times) { fail_op = op; fail_result = result; fail_times = times; }

static void check_table(const LutRaw *base, const LutRaw *style, int shadow) {
    static uint8_t want[sizeof(table)];
    const LutRecipe q = {.base = base, .style = style, .base_strength = 100, .style_strength = 50, .shadow = shadow, .keep = 25 * s.weaker};
    LutBake b;
    assert(lut_bake_begin(&b, &q) == LUT_OK);
    const uint32_t n = b.grid * b.grid * b.grid;
    lut_bake_nodes(&b, 0, n, want);
    assert(use_bytes == n * 6 && !memcmp(want, in_use, use_bytes) && lut_bound);
}

/* the settings of a recipe, computed from the files on the card */
static ColorLutGrade grade_for(uint32_t recipe) {
    static LutRaw cube[2];
    static GradeFit f;
    static struct Known { LutRecipe r; uint32_t sum[2], size[2]; ColorLutGrade grade; } known[64];     /* the same again: once is enough */
    static uint32_t knows;
    LutParser p;
    LutBake b;
    const Recipe *q = &s.recipes.item[recipe - 1];
    LutRecipe r;
    memset(&r, 0, sizeof(r));                   /* compared as bytes below */
    r.base_strength = (uint32_t)q->strength[0];
    r.style_strength = (uint32_t)q->strength[1];
    r.shadow = q->shadow;
    r.keep = 25 * s.weaker;
    struct Known now;
    memset(&now, 0, sizeof(now));
    now.r = r;
    uint32_t at[2] = {0, 0};
    for (int k = 0; k < 2; ++k) if (q->file[k][0]) {
        while (strcmp(card[at[k]].name + 5, q->file[k])) ++at[k];
        now.size[k] = card[at[k]].size;
        now.sum[k] = 2166136261u;
        for (uint32_t i = 0; i < now.size[k]; ++i) now.sum[k] = (now.sum[k] ^ (uint8_t)card[at[k]].data[i]) * 16777619u;
    }
    for (uint32_t i = 0; i < knows; ++i) if (!memcmp(&known[i], &now, offsetof(struct Known, grade))) return known[i].grade;
    for (int k = 0; k < 2; ++k) if (q->file[k][0]) {
        const uint32_t i = at[k];
        assert(lut_parse_begin(&p, &cube[k]) == LUT_OK && lut_parse_feed(&p, card[i].data, card[i].size) == LUT_OK && lut_parse_end(&p) == LUT_OK);
        *(k ? &r.style : &r.base) = &cube[k];
    }
    assert(lut_bake_begin(&b, &r) == LUT_OK);
    grade_fit_begin(&f, &b);
    while (!grade_fit_step(&f)) {}
    now.grade = f.best;
    if (knows < sizeof(known) / sizeof(*known)) known[knows++] = now;
    return f.best;
}
static void check_grade(uint32_t recipe) {
    const ColorLutGrade want = grade_for(recipe);
    assert(use_bytes == sizeof(want) && !memcmp(&want, in_use, sizeof(want)) && cam.active_grid == 1);
}
/* live view has the settings of this recipe, whatever photos have. 0: the camera's colours */
static void sees_at(int from, uint32_t recipe) {
    int right = view.on == (recipe != 0);
    if (right && recipe) { const ColorLutGrade want = grade_for(recipe); right = has_seen && !memcmp(&want, seen, sizeof(want)); }
    if (!right) { printf("line %d: live view does not show recipe %u\n", from, recipe); assert(0); }
}
#define sees(recipe) sees_at(__LINE__, recipe)
/* photos that are too fast for the table have the same recipe as the others, with live view and without */
static void fast_photos_at(int from, uint32_t recipe) {
    const ColorLutGrade want = grade_for(recipe);
    if (!has_seen || memcmp(&want, seen, sizeof(want))) { printf("line %d: fast photos do not have recipe %u\n", from, recipe); assert(0); }
}
#define fast_photos(recipe) fast_photos_at(__LINE__, recipe)

/* the usual mode: the recipe goes into the colour hardware, and live view comes with it */
static void fast_mode(void) {
    enum { ONE_ = 1, DARK, MODE_, LIVE_, RELOAD, COUNTS };
    static const char list[] = "[One]\nbase=ONE.CUBE\n[Dark]\nshadow=4\n";
    put_cube("ONE.CUBE", 17, 0.8);
    for (int how = 0; how < 2; ++how) {
        start();
        usual();
        s.floats = how ? 0 : 1;                 /* the camera may refuse floating point to modules */
        put_file("RECIPES.TXT", list);
        pick(1);
        expect(MODE_, how ? "  Mode: exact only" : "  Mode: fast");
        expect(LIVE_, how ? "  Live view: not here" : "  Live view: on");
        pick(ONE_);
        assert(cam.active_grid == (how ? 17u : 1u) && view.on == !how);
    }
    start();
    usual();
    put_file("RECIPES.TXT", list);
    pick(1);
    state("Off", "ready");
    pick(ONE_);
    state("One", "in use");
    check_grade(ONE_);
    expect(ONE_, "* One");
    expect(LIVE_, "  Live view: on");
    assert(view.on && commits == 1);
    expect(COUNTS + 1, "  Last photo: none yet");
    cam.applied = 3;
    cam.cache_bytes = 0;                        /* means nothing here */
    look_again();
    expect(COUNTS, "  Done / skipped: 3 / 0");
    expect(COUNTS + 1, "  Last photo: done");
    cam.skip = COLOR_LUT_SKIP_FORMAT;
    look_again();
    expect(COUNTS + 1, "  Last photo: HEIF: no LUT");
    cam.skip = 0;
    cam.cache_bytes = 1u << 20;
    rest(3000);
    expect(ONE_, "* One");
    const unsigned from = steps;
    pick(DARK);
    check_grade(DARK);
    assert(view.on && commits == 2 && steps - from < 800);

    /* to the exact mode and back, with the recipe in use: live view stays as it is */
    for (int i = 0; i < 2; ++i) {
        const uint32_t asked = view_asks;
        pick(MODE_);
        expect(MODE_, "  Mode: exact");
        expect(LIVE_, "  Live view: on");
        expect(DARK, "* Dark");
        assert(cam.active_grid == 33 && own_view);
        sees(DARK);
        pick(MODE_);
        expect(MODE_, "  Mode: fast");
        expect(LIVE_, "  Live view: on");
        check_grade(DARK);
        sees(DARK);
        assert(!own_view && view_asks == asked);        /* never off in between */
    }
    pick(LIVE_);
    assert(!view.on);
    pick(MODE_);
    expect(LIVE_, "  Live view: off");
    assert(!view.on && own_view);               /* only for photos that are too fast for the table */
    fast_photos(DARK);
    pick(MODE_);
    expect(LIVE_, "  Live view: off");
    assert(!view.on && !own_view && cam.active_grid == 1);
    pick(LIVE_);
    sees(DARK);
    /* without a recipe */
    pick(0);
    assert(!lut_bound);
    const uint32_t had = commits;
    pick(MODE_);
    expect(MODE_, "  Mode: exact");
    expect(0, "* Off");
    assert(!lut_bound && commits == had);
    pick(MODE_);

    /* while a recipe is loading: that recipe, in the other mode */
    for (int fits = 0; fits < 2; ++fits) {
        pick(DARK);
        forget();
        press(ONE_);
        while (s.phase != (fits ? FIT : READ)) assert(!step() && steps < STEPS_MAX);
        press(MODE_);
        assert(!run());
        expect(MODE_, "  Mode: exact");
        expect(ONE_, "* One");
        assert(cam.active_grid == 17);
        sees(ONE_);
        pick(MODE_);
        assert(cam.active_grid == 1);
        sees(ONE_);
    }
    /* another choice, or Off, during the fit */
    pick(DARK);
    for (uint32_t other = 0; other < 2; ++other) {
        forget();
        press(DARK - other);
        while (s.phase != FIT) assert(!step() && steps < STEPS_MAX);
        press(other ? DARK : 0u);
        assert(!run());
        expect(other ? DARK : 0u, other ? "* Dark" : "* Off");
    }

    /* no memory for the exact mode: back to the fast one, with the filter still in use */
    pick(DARK);
    press(MODE_);
    while (!own_view) assert(!step() && steps < STEPS_MAX);     /* live view has its own, the table is next */
    fail(OP_BEGIN, FX_BUDGET, TRIES);
    assert(!run());
    expect(MODE_, "  Mode: fast");
    expect(LIVE_, "  Live view: on");
    state("Dark", "no memory");
    check_grade(DARK);
    sees(DARK);
    assert(fail_times == TRIES - 1);
    fail(0, 0, 0);
    pick(MODE_);
    expect(MODE_, "  Mode: exact");
    state("Dark", "in use");
    /* there and back again before anybody looks: nothing happens */
    const uint32_t still = commits;
    press(MODE_); press(MODE_);
    assert(!run() && commits == still);
    expect(MODE_, "  Mode: exact");
    pick(MODE_);

    /* a Port without grades: exact, and it says so. Tried again with a new list */
    static const uint32_t no[] = {FX_CAPABILITY, FX_STATE, FX_ARGUMENT};
    for (unsigned i = 0; i < 3; ++i) {
        no_grades = no[i];
        s.live_set = 0;
        pick(RELOAD);
        expect(MODE_, "  Mode: fast");
        pick(ONE_);
        expect(MODE_, "  Mode: exact only");
        expect(LIVE_, "  Live view: not here");
        expect(ONE_, "* One");
        assert(cam.active_grid == 17 && !view.on);
        pick(LIVE_);
        expect(LIVE_, "  Live view: not here");
        s.live_set = 0;
        no_grades = 0;
        pick(DARK);
        assert(cam.active_grid == 33);
        pick(RELOAD);
        pick(ONE_);
        assert(cam.active_grid == 1 && view.on);
    }
    /* a Port that has grades, but not for live view alone: photos in the exact mode, and live view in the fast one */
    for (unsigned i = 0; i < 3; ++i) {
        no_own = no[i];
        pick(ONE_);
        pick(MODE_);
        expect(MODE_, "  Mode: exact");
        expect(LIVE_, "  Live view: not here");
        expect(ONE_, "* One");
        assert(cam.active_grid == 17 && !view.on);
        const uint32_t asked = view_asks;
        rest(5000);
        assert(view_asks == asked);
        pick(MODE_);
        expect(LIVE_, "  Live view: on");
        sees(ONE_);
        no_own = 0;
    }
    /* no memory, busy: as in the exact mode */
    fail(OP_COMMIT, FX_BUSY, 20);
    pick(DARK);
    check_grade(DARK);
    fail(OP_BEGIN, FX_STALE, 1);
    pick(ONE_);
    check_grade(ONE_);
    fail(OP_COMMIT, FX_INTEGRITY, 1);
    pick(DARK);
    expect(0, "  Off (failed)");
    expect(ONE_, "* One");
    fail(0, 0, 0);
    /* the list decides, for somebody who has not chosen a mode */
    s.mode = 0;
    put_file("RECIPES.TXT", "mode=exact\n[One]\nbase=ONE.CUBE\n");
    pick(RELOAD);
    expect(2, "  Mode: exact");
    pick(1);
    assert(cam.active_grid == 17);
    sees(1);
    put_file("RECIPES.TXT", "mode=fast\nlive_view=off\n[One]\nbase=ONE.CUBE\n");
    pick(4);
    expect(2, "  Mode: fast");
    pick(1);
    assert(cam.active_grid == 1 && !view.on);
    pick(2);
    assert(cam.active_grid == 17 && !view.on);
    fast_photos(1);
}

/* the third row of the i menu: all of it goes through the requests of the module */
static void go(uint32_t item) { imenu.next.flags |= FX_IMENU_ROW_CHOSEN; imenu.next.item = (uint16_t)item; rest(400); }
static void third_row(void) {
    put_cube("ONE.CUBE", 17, 0.8);
    put_file("RECIPES.TXT", "[One]\nbase=ONE.CUBE\n[Dark]\nshadow=4\n[\xe6\x9a\x97]\nshadow=3\n[Gone]\nbase=NO.CUBE\n");
    imenu_no = FX_OK;
    start();
    usual();
    rest(1500);
    assert(imenu.bound && imenu.total == 1 && !strcmp(imenu.name[0], "Off") && !opens && !lut_bound);    /* nothing is read yet */
    /* the user goes there: the list is loaded, nothing is switched on */
    imenu.next.flags = FX_IMENU_ROW_ENTERED;
    rest(500);
    assert(imenu.total == 5 && opens == 1 && !lut_bound && !imenu.active && shown_rows == 5);
    assert(!strcmp(imenu.name[1], "One") && !strcmp(imenu.name[2], "Dark") && !strcmp(imenu.name[3], "LUT 3") && !strcmp(imenu.name[4], "Gone"));
    imenu.next.flags = FX_IMENU_ROW_ENTERED;
    rest(500);
    assert(opens == 1);
    /* a choice is the same as one in the menu, and the menu shows it */
    go(1);
    rest(2000);
    check_grade(1);
    expect(1, "* One");
    assert(imenu.active == 1 && !imenu.busy && imenu.was_busy && view.on);
    /* and the other way round */
    pick(2);
    rest(200);
    assert(imenu.active == 2 && imenu.lists == 2);
    /* another choice while one is loading: only the last one is made ready */
    const uint32_t had = commits;
    forget();
    press(1);
    while (s.phase != FIT) assert(!step() && steps < STEPS_MAX);
    imenu.next = (FxImenuRowReply){.flags = FX_IMENU_ROW_CHOSEN, .item = 3};
    while (imenu.next.flags) assert(!step() && steps < STEPS_MAX);
    rest(2000);
    assert(imenu.active == 3 && commits == had + 1);
    check_grade(3);
    /* a cube file that is not there: the one before stays, and "Off" says why */
    go(4);
    rest(1000);
    assert(imenu.active == 3 && !imenu.busy && !strcmp(imenu.name[0], "Off (no cube file)") && use_bytes);
    go(0);
    rest(300);
    assert(!imenu.active && !use_bytes && !lut_bound);
    go(9);                                      /* not an item */
    assert(!imenu.active);
    /* no list on the card; the next visit tries again */
    put_file("RECIPES.TXT", "nonsense\n");
    pick(6 + 1);
    rest(300);
    assert(imenu.total == 1 && !strcmp(imenu.name[0], "Off (list line 1)"));
    put_file("RECIPES.TXT", "[Dark]\nshadow=4\n");
    imenu.next.flags = FX_IMENU_ROW_ENTERED;
    rest(500);
    assert(imenu.total == 2 && !strcmp(imenu.name[0], "Off"));
    /* the most there can be */
    char many[1200] = "";
    for (int i = 0; i < RECIPE_MAX; ++i) snprintf(many + strlen(many), 40, "[R%d]\nshadow=1\n", i);
    put_file("RECIPES.TXT", many);
    pick(4);
    rest(300);
    assert(imenu.total == RECIPE_MAX + 1 && !strcmp(imenu.name[RECIPE_MAX], "R31"));
    go(RECIPE_MAX);
    rest(2000);
    assert(imenu.active == RECIPE_MAX);

    /* the row forgets its list, is busy, or loses the binding: it comes back */
    imenu.total = 0;
    rest(300);
    assert(imenu.total == RECIPE_MAX + 1 && imenu.active == RECIPE_MAX);
    fail(OP_ROW_ASK, FX_BUSY, 5);
    rest(1000);
    imenu.total = 0;
    fail(OP_ROW_LIST, FX_BUSY, 3);
    rest(1000);
    assert(imenu.total == RECIPE_MAX + 1 && !fail_times);
    switched = FX_INTERRUPTED;
    rest(3000);
    assert(!imenu.total && !imenu.bound);
    switched = 0;
    rest(6000);
    assert(imenu.total == RECIPE_MAX + 1 && !imenu.active && !strcmp(imenu.name[0], "Off (switched off)"));
    /* the log has its turn too */
    usual();
    pick(RECIPE_MAX + 6);
    rest(500);
    const uint32_t asks = imenu.asks, logs_ = log_asks;
    rest(5000);
    assert(imenu.asks - asks > 50 && log_asks - logs_ >= 15);
    pick(RECIPE_MAX + 6);
    /* it does not work: closed, and the rest goes on */
    for (uint32_t op = OP_ROW_LIST; op <= OP_ROW_ASK; ++op) {
        start();
        rest(1500);
        assert(imenu.bound);
        if (op == OP_ROW_LIST) imenu.total = 0;
        fail(op, FX_CAPABILITY, 1);
        rest(500);
        assert(!imenu.bound && !fail_times);
        fail(OP_ROW_OPEN, FX_IO, 1);
        rest(3000);
        assert(fail_times == 1);                /* not opened again */
        fail(0, 0, 0);
        pick(1);
        pick(1);
        assert(s.active == 1);
    }
    start();
    fail(OP_ROW_OPEN, FX_BUSY, 2);              /* another module has it */
    rest(3500);
    assert(imenu.bound && imenu.total == 1);
    imenu_no = FX_ARGUMENT;                     /* an older Port */
    start();
    rest(3000);
    pick(1);
    assert(!imenu.bound && s.no_row);
}

static unsigned count_of(const char *what) {
    unsigned n = 0;
    for (const char *p = book; p && (p = strstr(p, what)); ++p) ++n;
    return n;
}
static unsigned entries(void) { assert(count_of("\xef\xbb\xbfphoto,start_ms") == count_of("photo,start_ms")); return count_of("\n") - count_of("photo,start_ms"); }
/* the list is there right after the start, and nothing is in use */
static void by_itself(void) {
    static const char list[] = "[One]\nshadow=1\n[Dark]\nshadow=4\n";
    start();
    put_file("RECIPES.TXT", list);
    imenu_no = FX_OK;
    s.no_row = 0;
    s.begun = 0; s.started = api.time_ms;
    rest(200);
    assert(opens == 1 && shown_rows == 3 && !commits && !lut_bound && !files_bound);
    expect(0, "* Off");
    expect(1, "  One");
    rest(3000);
    assert(imenu.total == 3 && !imenu.active && opens == 1);
    rest(20000);
    assert(opens == 1);
    pick(1);
    assert(commits == 1);

    /* no card yet: again, and it is there. Not for ever */
    start();
    put_file("RECIPES.TXT", list);
    s.begun = 0; s.started = api.time_ms;
    fail(OP_OPEN, FX_IO, 1);
    rest(200);
    expect(0, "* Off (card error)");
    rest(START_MS - 400);
    assert(opens == 1);
    rest(600);
    assert(opens == 2 && shown_rows == 3);
    expect(0, "* Off");
    start();
    s.begun = 0; s.started = api.time_ms;
    fail(OP_OPEN, FX_EMPTY, 99);
    rest(30000);
    expect(0, "* Off (no RECIPES.TXT)");
    assert(opens == START_TRIES);
    fail_times = 0;
    pick(1);
    assert(shown_rows == 3);

    /* a list that is wrong stays wrong; the user asks for it at the same time: after that not by itself */
    start();
    put_file("RECIPES.TXT", "[One]\nwhat=1\n");
    s.begun = 0; s.started = api.time_ms;
    rest(30000);
    assert(opens == 1);
    start();
    put_file("RECIPES.TXT", list);
    s.begun = 0; s.started = api.time_ms;
    pick(1);
    pick(2);
    const uint32_t had = commits, had_opens = opens;
    assert(had_opens <= 2u);
    rest(30000);
    assert(opens == had_opens && commits == had && use_bytes);
    imenu_no = FX_ARGUMENT;
    while (files_on_card) { free(card[--files_on_card].data); card[files_on_card].data = 0; }     /* the others begin without */
}

/* ---- strength, Neutral, and what is kept on the card ---- */
static void set_to(uint32_t row, uint32_t value) {
    waiting = 0;
    rows_[row].value = value;
    events[event_count].row = row;
    events[event_count++].value = value;
}
static void turn(uint32_t row, uint32_t value) { set_to(row, value); assert(!run()); }
static void says(uint32_t row, const char *text) {
    if (strcmp(row_text(row), text)) { printf("\"%s\", expected \"%s\"\n", row_text(row), text); assert(0); }
}
/* everything the camera has is that recipe, as strong and on the Picture Control that the rows say */
static void all_of(uint32_t recipe) {
    const uint32_t base = rows_[NEUTRAL].value ? ON_NEUTRAL : 0u;
    assert(s.active == recipe && s.weaker == 3 - rows_[STRENGTH].value);
    if (!recipe) { assert(!use_bytes && !has_seen); return; }
    fast_photos(recipe);
    assert(use_bytes && photo_base == base && view_base == base && view.on == s.live);
    if (rows_[MODE].value) assert(use_bytes != 800 && own_view);
    else check_grade(recipe);
}
/* the camera is switched off and on again */
static void power(void) {
    const uint32_t kept = kept_bytes;
    start();
    kept_bytes = kept;
    usual();
    imenu_no = FX_OK;
    s.no_row = 0;
    s.begun = 0;
    s.started = api.time_ms;
}
/* the Picture Control button: the Port is told only what the user wants, again whenever it may have forgotten it */
static void button(void) {
    enum { ONE_ = 1, DARK };
    put_cube("ONE.CUBE", 17, 0.8);
    put_file("RECIPES.TXT", "[One]\nbase=ONE.CUBE\n[Dark]\nshadow=4\n");
    kept_bytes = 0;
    power();
    rest(5000);
    says(BUTTON, "Picture Ctrl key: camera");
    assert(imenu.total == 3 && !imenu.button && imenu.buttons == 1 && !keeps);         /* as delivered it is the camera's */
    turn(BUTTON, 1);
    rest(3000);
    says(BUTTON, "Picture Ctrl key: next filter");
    assert(imenu.button && imenu.buttons == 2 && keeps == 1 && !s.active);
    const uint32_t lists = imenu.lists;
    go(ONE_);
    rest(3000);
    all_of(ONE_);
    assert(imenu.button && imenu.buttons == 2 && imenu.lists == lists);
    /* kept without "Remember filter" */
    power();
    rest(6000);
    says(BUTTON, "Picture Ctrl key: next filter"); says(REMEMBER, "Remember filter: off"); says(STRENGTH, "Strength: 100%");
    assert(imenu.button && !s.active && !keeps);
    /* the list again, the row without its list, Fenestra off and on, the Port busy */
    pick(DARK + 3);                             /* Reload list */
    rest(1500);
    assert(imenu.button && imenu.lists >= 2);
    imenu.total = imenu.button = 0;
    rest(500);
    assert(imenu.total == 3 && imenu.button);
    switched = FX_INTERRUPTED;
    rest(3000);
    assert(!imenu.button);
    switched = 0;
    rest(3000);
    assert(imenu.total == 3 && imenu.button);
    fail(OP_ROW_BUTTON, FX_BUSY, 4);
    turn(BUTTON, 0);
    rest(1500);
    assert(!fail_times && !imenu.button);
    says(BUTTON, "Picture Ctrl key: camera");
    /* the row is closed for another reason than that the Port has forgotten: off is told as well as on */
    turn(BUTTON, 1);
    rest(1000);
    assert(imenu.button);
    /* while a filter is loading: neither waits for the other */
    forget();
    press(ONE_);
    while (s.phase != FIT) assert(!step() && steps < STEPS_MAX);
    set_to(BUTTON, 0);
    rest(3000);
    assert(!imenu.button && s.active == ONE_);
    all_of(ONE_);
    power();
    rest(6000);
    says(BUTTON, "Picture Ctrl key: camera");
    /* a Port with the row and without this: said in the menu, the row works, and it is tried again when the user asks */
    static const uint32_t no[] = {FX_ARGUMENT, FX_CAPABILITY};
    for (uint32_t i = 0; i < 2; ++i) {
        button_no = no[i];
        power();
        rest(5000);
        says(BUTTON, "Picture Ctrl key: not here");
        const uint32_t closed = imenu.bound;
        turn(BUTTON, 1);
        rest(2000);
        says(BUTTON, "Picture Ctrl key: not here");
        go(DARK);
        rest(2000);
        all_of(DARK);
        assert(closed && imenu.bound && !imenu.button);
        button_no = 0;                      /* wanted all the same, and there after the next start */
        power();
        rest(5000);
        says(BUTTON, "Picture Ctrl key: next filter");
        assert(imenu.button);
        turn(BUTTON, 0);
        rest(2000);
    }
    /* no row at all */
    kept_bytes = 0;
    power();
    imenu_no = FX_ARGUMENT;
    rest(5000);
    says(BUTTON, "Picture Ctrl key: not here");
    assert(s.no_row);
    pick(ONE_);
    all_of(ONE_);
}

static void settings(void) {
    static const char list[] = "[One]\nbase=ONE.CUBE\n[Both]\nbase=ONE.CUBE\nstyle=TWO.CUBE\nstyle_strength=50\n[Dark]\nshadow=4\n";
    enum { ONE_ = 1, BOTH, DARK };
    static LutRaw one, two;
    kept_bytes = 0;
    put_file("RECIPES.TXT", list);
    put_cube("ONE.CUBE", 17, 0.8);
    put_cube("TWO.CUBE", 33, 0.5);
    LutParser p;
    for (int i = 0; i < 2; ++i) for (unsigned f = 0; f < files_on_card; ++f) if (!strcmp(card[f].name, i ? "LUTS\\TWO.CUBE" : "LUTS\\ONE.CUBE")) {
        (void)lut_parse_begin(&p, i ? &two : &one);
        (void)lut_parse_feed(&p, card[f].data, card[f].size);
        assert(lut_parse_end(&p) == LUT_OK);
    }
    /* as it is delivered: all of the recipe, the user's Picture Control, Off after the start, and no file */
    power();
    says(STRENGTH, "Strength: 100%"); says(NEUTRAL, "Neutral base: off"); says(REMEMBER, "Remember filter: off");
    rest(4000);
    pick(ONE_);
    all_of(ONE_);
    rest(20000);
    assert(!keeps && !card_bound);
    const ColorLutGrade full = grade_for(ONE_);
    power();
    rest(20000);
    assert(!s.active && !commits && shown_rows == 4);

    /* the strength, in both modes and with live view on and off */
    pick(BOTH);
    for (uint32_t mode = 0; mode < 2; ++mode) for (uint32_t live = 0; live < 2; ++live) {
        if (s.live != live) turn(LIVE_VIEW, live);
        if (s.fast == mode) turn(MODE, mode);
        for (uint32_t i = 0; i < 4; ++i) {
            static const char *const text[] = {"Strength: 25%", "Strength: 50%", "Strength: 75%", "Strength: 100%"};
            turn(STRENGTH, i);
            says(STRENGTH, text[i]);
            all_of(BOTH);
            if (mode) check_table(&one, &two, 0);
            pick(ONE_);
            all_of(ONE_);
            assert(!memcmp(seen, &full, sizeof(full)) == (i == 3));
            if (mode) { check_table(&one, 0, 0); assert(use_bytes == 17 * 17 * 17 * 6); }
            pick(BOTH);
        }
    }
    /* only the last of several quick ones, and none at all when it is the same in the end */
    const uint32_t had = commits;
    set_to(STRENGTH, 2); set_to(STRENGTH, 1); set_to(STRENGTH, 0);
    assert(!run() && commits == had + 1);
    all_of(BOTH);
    set_to(STRENGTH, 2); set_to(STRENGTH, 0);
    assert(!run() && commits == had + 1);
    /* while a recipe is loading: that recipe, as strong as it was set last */
    for (uint32_t at = 0; at < 3; ++at) {
        pick(DARK);
        forget();
        press(BOTH);
        while (s.phase != (at == 0 ? READ : at == 1 ? FIT : CHUNK) || s.job != RECIPE) assert(!step() && steps < STEPS_MAX);
        set_to(STRENGTH, at + 1);
        assert(!run());
        all_of(BOTH);
        press(ONE_);
        while (s.job != RECIPE) assert(!step());
        set_to(NEUTRAL, !(at & 1));
        assert(!run());
        all_of(ONE_);
    }
    turn(STRENGTH, 3);

    /* the Neutral Picture Control, in both modes; without a filter it is only remembered */
    for (uint32_t mode = 0; mode < 2; ++mode) for (uint32_t on = 0; on < 2; ++on) {
        if (s.fast == mode) turn(MODE, mode);
        turn(NEUTRAL, !on);
        all_of(ONE_);
        turn(NEUTRAL, on);
        says(NEUTRAL, on ? "Neutral base: on" : "Neutral base: off");
        all_of(ONE_);
        assert(!photo_base == !on);
        pick(0);
        const uint32_t before = commits;
        turn(NEUTRAL, !on);
        assert(commits == before && !lut_bound);
        turn(NEUTRAL, on);
        pick(ONE_);
        all_of(ONE_);
    }
    /* a camera that cannot: the filter all the same */
    static const uint32_t no[] = {FX_CAPABILITY, FX_ARGUMENT};
    for (uint32_t i = 0; i < 2; ++i) for (uint32_t mode = 0; mode < 2; ++mode) {
        if (s.fast == mode) turn(MODE, mode);
        turn(NEUTRAL, 0);
        no_base = no[i];
        turn(NEUTRAL, 1);
        says(NEUTRAL, "Neutral base: not here");
        all_of(ONE_);
        expect(ONE_, "* One");
        pick(BOTH);
        all_of(BOTH);
        turn(NEUTRAL, 1);
        says(NEUTRAL, "Neutral base: not here");
        no_base = 0;
        turn(NEUTRAL, 1);
        says(NEUTRAL, "Neutral base: on");
        all_of(BOTH);
        assert(photo_base);
        pick(ONE_);
    }
    turn(NEUTRAL, 0);

    /* on the card, some time after the last change, and there after the next start. The filter only if that is wanted */
    power();
    kept_bytes = 0;
    rest(4000);
    pick(BOTH);
    set_to(STRENGTH, 1);
    rest(300);
    assert(!keeps);
    rest(1500);
    assert(keeps == 1 && kept_bytes == 32 && !card_bound && !keep_open);
    turn(NEUTRAL, 1);
    rest(5000);
    assert(keeps == 2);
    pick(ONE_);
    rest(5000);
    assert(keeps == 2);
    power();
    rest(6000);
    says(STRENGTH, "Strength: 50%"); says(NEUTRAL, "Neutral base: on"); says(REMEMBER, "Remember filter: off");
    assert(!s.active && !keeps && !lut_bound);
    pick(ONE_);
    all_of(ONE_);
    turn(REMEMBER, 1);
    rest(3000);
    assert(keeps == 1);
    for (uint32_t i = 0; i < 3; ++i) {
        power();
        rest(8000);
        says(REMEMBER, "Remember filter: on");
        expect(i == 0 ? ONE_ : i == 1 ? DARK : 0, i == 0 ? "* One" : i == 1 ? "* Dark" : "* Off");
        all_of(i == 0 ? ONE_ : i == 1 ? DARK : 0);
        assert(!keeps && commits == (i < 2));
        pick(i == 0 ? DARK : 0);
        rest(3000);
        assert(keeps == (i < 2));
    }
    /* chosen in the i menu, where the user stays: kept before all the others are made ready, however far that is */
    imenu_no = FX_OK;
    for (idle_ms = 5; idle_ms < 60; idle_ms += 28) for (uint32_t mode = 0; mode < 2; ++mode) for (uint32_t at = 0; at < 6; ++at) {
        power();
        rest(8000);
        if (s.fast == mode) turn(MODE, mode);
        turn(REMEMBER, 1);
        pick(ONE_);
        rest(3000);
        forget();
        s.made = 0;
        imenu_focus = FX_IMENU_ROW_FOCUS;
        for (uint32_t n = 0; n < at * 40u; ++n) assert(!step());
        const uint32_t had_kept = keeps, before = commits;
        imenu.next = (FxImenuRowReply){.flags = FX_IMENU_ROW_CHOSEN, .item = DARK};
        while (s.active != DARK || commits == before) assert(!step() && steps < STEPS_MAX);
        forget();
        for (const uint64_t end = api.time_ms + 1000u + 12u * idle_ms; keeps == had_kept || card_bound;) assert(!step() && api.time_ms < end);
        assert(keeps == had_kept + 1);
        imenu_focus = 0;
        power();
        rest(8000);
        all_of(DARK);
        turn(REMEMBER, 1);
        pick(ONE_);
        rest(3000);
    }
    idle_ms = 5;
    /* the mode that was chosen last, also without a filter and whatever the list says; not one that memory was left for */
    turn(REMEMBER, 0);
    for (uint32_t i = 0; i < 12; ++i) {
        const uint32_t mode = i & 1u, says_fast = i / 2u % 3u;      /* the list: nothing, fast, exact */
        static const char *const first[] = {"", "mode=fast\n", "mode=exact\n"};
        char text[sizeof(list) + 16];
        snprintf(text, sizeof(text), "%s%s", first[says_fast], list);
        put_file("RECIPES.TXT", text);
        kept_bytes = 0;
        power();
        rest(4000);
        assert(!s.fast == (says_fast == 2u));       /* nobody has chosen: that of the list */
        if (i >= 6) pick(BOTH);
        turn(MODE, !mode);
        turn(MODE, mode);
        rest(1500);
        assert(kept_bytes == 32 && !card_bound);
        for (uint32_t again = 0; again < 2; ++again) {
            power();
            rest(6000);
            assert(s.fast == !mode && !keeps);
            says(MODE, mode ? "Mode: exact" : "Mode: fast");
            press(CHOICE + LOAD);
            assert(!run() && s.fast == !mode);
            pick(ONE_);
            all_of(ONE_);
            turn(STRENGTH, again ? 3 : 1);          /* another setting does not lose it */
            rest(3000);
            assert(keeps == 1);
        }
    }
    put_file("RECIPES.TXT", list);
    kept_bytes = 0;
    power();
    rest(4000);
    pick(ONE_);
    fail(OP_BEGIN, FX_BUDGET, 9);
    turn(MODE, 1);
    fail(0, 0, 0);
    assert(s.fast);                                 /* no room for a table */
    turn(STRENGTH, 2);
    rest(3000);
    power();
    rest(6000);
    assert(!s.fast);                                /* it is tried again */
    turn(STRENGTH, 3);
    turn(MODE, 0);
    turn(REMEMBER, 1);
    rest(3000);
    power();
    rest(8000);
    pick(DARK);
    rest(3000);
    /* a new list: the same name, wherever it is now. Not there: Off, and there again later */
    pick(DARK);
    rest(3000);
    put_file("RECIPES.TXT", "[Dark]\nshadow=2\n[One]\nbase=ONE.CUBE\n");
    turn(LOAD, 0);
    expect(1, "* Dark");
    all_of(1);
    put_file("RECIPES.TXT", "[One]\nbase=ONE.CUBE\n");
    turn(LOAD, 0);
    expect(0, "* Off");
    put_file("RECIPES.TXT", list);
    power();
    rest(8000);
    expect(DARK, "* Dark");
    /* the user is faster than the start */
    power();
    while (!s.recipes.count) assert(!step());
    set_to(FILTER, ONE_);
    while (s.old_list) assert(!step());
    set_to(FILTER, BOTH);
    assert(!run());
    rest(8000);
    expect(BOTH, "* Both");
    /* photos have the filter soon, with the pauses that the menu makes; and the user is still heard meanwhile */
    idle_ms = 125;
    for (uint32_t at = 0; at < 4; ++at) {
        power();
        const uint64_t from = api.time_ms;
        unsigned paused = 0;
        while (!s.recalled) assert(!step());
        assert(api.time_ms - from < 600u && s.want == BOTH);
        if (at == 1) { while (s.phase != FIT) assert(!step()); set_to(FILTER, ONE_); }
        if (at == 2) { while (s.phase != FIT) assert(!step()); set_to(MODE, 0); }
        if (at == 3) { while (s.phase != READ) assert(!step()); set_to(FILTER, 0); }
        const uint64_t asked = api.time_ms;
        while (at == 3 ? s.job != IDLE || s.want != NONE || event_count : s.active != (at == 1 ? ONE_ : BOTH)) {
            const uint64_t before = api.time_ms;
            assert(!step());
            paused += api.time_ms - before >= idle_ms;
        }
        if (!at || at == 2) assert(paused <= (api.time_ms - asked) / RECALL_LOOK_MS + 3u);
        if (at != 3) assert(imenu.total == 4 && s.row_shown);     /* the third row is there before the filter */
        if (at == 3) assert(api.time_ms - asked < RECALL_LOOK_MS + 1000u && !s.active);
        assert(!s.recalled);
        rest(8000);
        assert(s.active == (at == 1 ? ONE_ : at == 3 ? 0u : BOTH) && !s.recalled);
        if (at) { if (at == 2) turn(MODE, 1); pick(BOTH); rest(3000); }
    }
    idle_ms = 5;
    power();
    set_to(STRENGTH, 0);
    rest(8000);
    says(STRENGTH, "Strength: 25%");
    /* no card at first: settings and list come together later */
    turn(REMEMBER, 1);
    pick(ONE_);
    rest(3000);
    power();
    card_is_out = 1;
    rest(START_MS + 1000);
    card_is_out = 0;
    assert(!s.active && !s.remember);
    rest(8000);
    says(STRENGTH, "Strength: 25%");
    expect(ONE_, "* One");
    all_of(ONE_);

    /* a file that is not one of ours, or damaged, or cannot be read: as delivered, and the list is there all the same */
    uint8_t good[32];
    memcpy(good, kept_file, 32);
    for (uint32_t i = 0; i < 40; ++i) {
        memcpy(kept_file, good, 32);
        kept_bytes = 32;
        if (i < 32) kept_file[i] ^= 0x10;
        else if (i == 32) kept_bytes = 16;
        else if (i == 33) kept_bytes = 1;
        else if (i < 37) z502_cfg_encode(kept_file, "COLORLUT.CFG", i == 34 ? 0x401 : i == 35 ? 13 : 1, 7, i == 36);
        power();
        if (i > 36) fail(i & 1 ? OP_KEPT_OPEN : OP_KEPT_READ, i == 39 ? FX_BOUNDS : FX_IO, 1);
        rest(8000);
        says(STRENGTH, "Strength: 100%"); says(REMEMBER, "Remember filter: off");
        assert(!s.active && shown_rows == 4 && !files_bound && !keeps && !fail_times);
    }
    /* it cannot be written: the row says so, not for ever, and everything else works */
    static const uint32_t at[] = {OP_SAVE_BIND, OP_SAVE_OPEN, OP_SAVE_WRITE, OP_SAVE_SHORT, OP_SAVE_CLOSE};
    for (uint32_t i = 0; i < 5; ++i) for (uint32_t busy = 0; busy < 2; ++busy) {
        if (busy && at[i] == OP_SAVE_SHORT) continue;
        kept_bytes = 0;
        power();
        rest(8000);
        fail(at[i], busy ? FX_BUSY : FX_IO, busy ? 20 : 2);
        turn(REMEMBER, 1);
        rest(9000);
        assert(!fail_times && kept_bytes == 32 && !card_bound && !s.unkept);
        says(REMEMBER, "Remember filter: on");
        if (busy) continue;
        fail(at[i], FX_IO, 1000);
        turn(STRENGTH, 1);
        rest(20000);
        assert(fail_times == 1000 - SAVE_TRIES && !card_bound);
        says(REMEMBER, "Remember filter: on, not saved");
        pick(ONE_);
        all_of(ONE_);
        fail_times = 0;
        turn(STRENGTH, 2);
        rest(5000);
        says(REMEMBER, "Remember filter: on");
        power();
        rest(8000);
        all_of(ONE_);
        says(STRENGTH, "Strength: 75%");
    }
    /* not while photos are taken */
    power();
    rest(8000);
    pick(ONE_);
    rest(5000);
    keeps = 0;
    turn(NEUTRAL, !s.neutral);
    for (uint32_t i = 0; i < 40; ++i) { ++cam.applied; rest(200); }
    assert(!keeps);
    rest(6000);
    assert(keeps == 1);

    /* everything at any time: in the end the camera has what the rows say, and so it has after the next start */
    uint32_t dice = 7;
    kept_bytes = 0;
    for (uint32_t i = 0; i < 60; ++i) {
        power();
        if (i & 1) s.made = 0;
        rest(i % 4u ? 7000 : 100);
        for (uint32_t k = 0; k < 12; ++k) {
            dice = dice * 1103515245u + 12345u;
            const uint32_t what = (dice >> 16) % 9u, to = (dice >> 20) % 4u;
            if (event_count > 5) assert(!run());
            if (what < 3) { if (s.recipes.count && !s.old_list) set_to(FILTER, to); }
            else if (what == 3) set_to(STRENGTH, to);
            else if (what == 4) set_to(NEUTRAL, to & 1u);
            else if (what == 5) set_to(REMEMBER, to != 0);
            else if (what == 6) set_to(MODE, to & 1u);
            else if (what == 7) set_to(BUTTON, to & 1u);
            else set_to(LIVE_VIEW, to & 1u);
            for (uint32_t n = (dice >> 8) % 300u; n; --n) assert(!step());
        }
        rest(12000);
        for (const uint64_t end = api.time_ms + 20000u; s.unkept;) assert(!step() && api.time_ms < end);
        assert(!run());
        all_of(s.active);
        const uint32_t was = s.active, weak = s.weaker, neutral = s.neutral, keep = s.remember, quick = s.fast, key = s.button;
        assert(!s.unkept && !s.not_kept && imenu.button == key);
        power();
        rest(8000);
        assert(s.weaker == weak && s.neutral == neutral && s.remember == keep && s.fast == quick && s.active == (keep ? was : 0) && s.button == key && imenu.button == key);
        all_of(s.active);
    }
    kept_bytes = 0;
    imenu_no = FX_ARGUMENT;
}

static void shots(unsigned n, uint32_t every) { while (n--) { photo(); rest(every); } }

static void logs(void) {
    enum { ONE_ = 1, DARK, MODE_, LIVE_, RELOAD, COUNTS, LAST, LOG_ };
    put_cube("ONE.CUBE", 17, 0.8);
    put_file("RECIPES.TXT", "[One]\nbase=ONE.CUBE\n[Dark]\nshadow=4\n");
    start();
    usual();
    pick(1);
    expect(LOG_, "  Log: off");
    rest(5000);
    assert(!log_asks && !lut_bound && !book);
    /* the camera's own colours: nothing but the log is used of the service */
    pick(LOG_);
    expect(LOG_, "  Log: on");
    expect(0, "* Off");
    rest(1000);
    assert(recording && lut_bound && !use_bytes && log_asks < 8);
    shots(20, 100);
    assert(!writes);
    rest(4000);
    assert(writes && entries() == 20 && books == 1 && count_of("photo,start_ms") == 1 && count_of(",main,off,,") == 20 && !memcmp(book, "\xef\xbb\xbfphoto,", 9));
    expect(LOG_, "  Log: on, 20 photos");
    const uint32_t wrote = writes;
    rest(10000);
    assert(writes == wrote && !card_bound && !book_open);       /* nothing new, nothing to do */

    /* the pauses of the camera: a round of the menu takes longer than the log may wait. Written all the same while it is on,
     * and the rows go on */
    for (idle_ms = 33; idle_ms < 200; idle_ms *= 2) {
        start();
        usual();
        pick(1);                                /* the list */
        pick(ONE_);
        pick(LOG_);
        rest(20u * idle_ms);
        const uint32_t files = books;
        shots(6, 100);
        rest(3000u + 60u * idle_ms);
        assert(books == files + 1 && s.log && recording && !card_bound && !unsaved() && s.now - s.watched < 2000u + 40u * idle_ms);
        expect(LOG_, "  Log: on, 6 photos");
        /* faster than the camera keeps them for a whole round: C30, each with its two small pictures. Nothing is lost */
        for (uint64_t next_one = api.time_ms, until = next_one + 2600u; api.time_ms < until;) {
            for (; next_one <= api.time_ms; next_one += 11) photo();
            assert(!step());
        }
        rest(4000u + 60u * idle_ms);
        assert(!s.lines.lost && !unsaved() && !strstr(book, "lost"));
        assert(last_taken > 230 && entries() + 0u >= last_taken - 0u);
    }
    idle_ms = 5;
    start();
    usual();
    pick(1);
    pick(LOG_);
    rest(1000);
    shots(20, 100);
    rest(4000);

    /* recipes, both modes, and off again without an end of the log */
    pick(ONE_);
    assert(use_bytes == 800 && view.on);
    rest(300);
    shots(5, 100);
    pick(MODE_);
    assert(use_bytes == 17 * 17 * 17 * 6);
    sees(ONE_);
    shots(3, 700);
    pick(LIVE_);
    assert(!view.on);
    pick(LIVE_);
    sees(ONE_);
    pick(0);
    expect(0, "* Off");
    assert(lut_bound && !use_bytes && !has_seen && restores == 1 && recording);
    shots(2, 100);
    rest(4000);
    assert(entries() == 30 && count_of(",main,fast,\"One\",0.0,") == 5 && count_of(",main,exact,\"One\",500.0,") == 3 && count_of(",main,off,,") == 22);
    assert(strstr(book, "\r\n30,") && count_of("photo,start_ms") == books && books == 2);
    /* a new list closes the service, the log goes on */
    pick(RELOAD);
    rest(300);
    assert(lut_bound && recording);
    shots(1, 100);
    /* off: written at once, and everything is given back */
    pick(LOG_);
    rest(200);
    expect(LOG_, "  Log: off, 31 photos");
    assert(entries() == 31 && !recording && !lut_bound && !card_bound);
    /* on again: a new series */
    photo();
    pick(LOG_);
    rest(300);
    shots(2, 100);
    rest(4000);
    expect(LOG_, "  Log: on, 2 photos");
    assert(entries() == 33 && count_of("photo,start_ms") == books && count_of("\r\n1,") == 2);
    /* another card, with files on it */
    book_size = 0;
    books = 40;
    shots(1, 100);
    rest(4000);
    assert(entries() == 1 && books == 41 && !memcmp(book, "\xef\xbb\xbfphoto,", 9));

    /* more pictures than the camera keeps, while the module cannot ask */
    for (int i = 0; i < 150; ++i) photo();
    rest(5000);
    assert(entries() == 130 && count_of(",,,lost 22\r\n") == 1);
    /* the main switch: the recipe and the log end, the lines are still written */
    static const uint32_t gone[] = {FX_STALE, FX_INTERRUPTED};
    for (int i = 0; i < 2; ++i) for (int with = 0; with < 2; ++with) for (uint32_t at = 0; at < 1100; at += 130) {
        pick(with ? DARK : 0u);
        rest(300);
        shots(2, 300);
        const unsigned had = count_of(",main,");
        rest(at);                       /* so that sometimes the log finds out, and sometimes the watch */
        switched = gone[i];
        rest(4000);
        expect(0, with ? "* Off (switched off)" : "* Off");
        expect(LOG_, "  Log: switched off");
        assert(!lut_bound && !recording && !use_bytes && !card_bound && count_of(",main,") == had + 2);
        switched = 0;
        pick(LOG_);
        rest(300);
        expect(LOG_, "  Log: on");
        assert(recording);
    }
    /* busy for a while is nothing */
    static const uint32_t busy[] = {OP_LOG, OP_SAVE_BIND, OP_SAVE_OPEN, OP_SAVE_WRITE, OP_SAVE_CLOSE};
    for (unsigned i = 0; i < sizeof(busy) / sizeof(*busy); ++i) {
        const unsigned had = count_of(",main,");
        shots(1, 20);
        fail(busy[i], FX_BUSY, 40);
        rest(5000);
        assert(!fail_times && count_of(",main,") >= had + 1 && count_of(",main,") <= had + 1 && s.log);
    }
    /* the card is not ready: later again, up to a point */
    static const uint32_t early[] = {OP_SAVE_BIND, OP_SAVE_OPEN};
    for (unsigned i = 0; i < 2; ++i) {
        const unsigned had = count_of(",main,");
        shots(2, 20);
        fail(early[i], FX_IO, 2);
        rest(20000);
        assert(!fail_times && count_of(",main,") == had + 2 && s.log && !card_bound);
        shots(2, 20);
        fail(early[i], FX_IO, 3);
        while (fail_times) assert(!step() && steps < STEPS_MAX);
        photo();                        /* still on its way when the log gives up */
        rest(20000);
        assert(!fail_times && count_of(",main,") == had + 2 && !s.log && !card_bound && !recording && !lut_bound);
        expect(LOG_, "  Log: card error");
        pick(LOG_);
        rest(300);
        assert(recording);
    }
    /* a full card: no second time, a part may be there */
    for (int part = 0; part < 2; ++part) {
        shots(2, 20);
        fail(part ? OP_SAVE_SHORT : OP_SAVE_WRITE, FX_IO, 1);
        const uint32_t had = writes;
        rest(20000);
        assert(!fail_times && writes == had + (uint32_t)part && !s.log && !card_bound && !book_open);
        expect(LOG_, "  Log: card error");
        pick(LOG_);
        rest(300);
    }
    shots(1, 20);
    fail(OP_SAVE_CLOSE, FX_IO, 1);
    rest(20000);
    assert(!fail_times && !card_bound && !book_open && s.log && !unsaved());
    /* all numbers are taken: found out while looking for one, and known from the last file */
    for (int i = 0; i < 2; ++i) {
        books = s.saves = i ? 998 : 0;
        if (!i) books = 999;
        const uint32_t had = writes;
        shots(1, 20);
        rest(20000);
        if (i) { assert(writes > had && books == 999 && s.log); shots(1, 20); rest(20000); }
        else assert(writes == had);
        expect(LOG_, "  Log: too many files");
        assert(!s.log && !book_open && !lut_bound && !card_bound);
        books = s.saves = 0;
        pick(LOG_);
        rest(300);
        assert(recording);
    }
    pick(LOG_);
    rest(300);

    /* an older Port says so once, and recipes work as before */
    static const uint32_t no[] = {FX_ARGUMENT, FX_CAPABILITY};
    for (int i = 0; i < 2; ++i) {
        no_log = no[i];
        pick(i ? ONE_ : 0u);
        pick(LOG_);
        rest(1000);
        expect(LOG_, i ? "  Log: failed" : "  Log: not here");
        expect(i ? ONE_ : 0, i ? "* One" : "* Off");
        assert(lut_bound == (uint32_t)i && (!i || use_bytes));
        const uint32_t asked = log_asks;
        rest(3000);
        assert(log_asks == asked);
    }
    no_log = 0;
    pick(0);
    assert(!lut_bound);
    fail(OP_LUT, FX_STATE, 1);
    pick(LOG_);
    rest(300);
    expect(LOG_, "  Log: not here");
    /* RESTORE is refused: closing does the same, then the log goes on */
    pick(LOG_);
    pick(ONE_);
    fail(OP_RESTORE, FX_IO, 1);
    pick(0);
    rest(500);
    expect(0, "* Off");
    assert(!fail_times && lut_bound && recording && !use_bytes && s.log);
    /* a recipe that fails leaves nothing in the camera */
    press(ONE_);
    while (!own_view || s.showing || s.phase != CHUNK) assert(!step() && steps < STEPS_MAX);
    waiting = 0;
    fail(OP_CHUNK, FX_IO, 1);
    assert(!run());
    expect(0, "* Off (failed)");
    assert(!staged && !has_seen && !view.on && lut_bound && recording);
    /* twice in a hurry is not at all, as the menu shows it */
    press(LOG_); press(LOG_);
    assert(!run());
    rest(300);
    assert(s.log && recording);
    pick(LOG_);
    rest(300);
    assert(!s.log && !recording && !lut_bound);
    pick(LOG_);
    rest(300);
    assert(recording);
    /* off, and on again after any time: no photo is forgotten */
    book_size = 0;
    for (unsigned at = 0; at < 60; ++at) {
        shots(1, 20);
        press(LOG_);
        while (s.log) assert(!step() && steps < STEPS_MAX);
        for (unsigned i = 0; i < at; ++i) assert(!step());
        press(LOG_);
        assert(!run());
        rest(300);
        assert(s.log && recording);
    }
    rest(4000);
    assert(count_of(",main,") == 60 && !count_of("lost"));
    /* while a recipe is loading */
    s.cube[0].grid = s.cube[1].grid = 0;
    press(ONE_);
    while (s.phase != READ) assert(!step() && steps < STEPS_MAX);
    press(LOG_);
    assert(!run());
    rest(300);
    expect(ONE_, "* One");
    assert(!s.log && !recording && use_bytes && lut_bound);
    pick(0);
    assert(!lut_bound);
}

/* recipes are made ready while there is nothing else to do: then a choice reads nothing and computes nothing */
static void ready_before(void) {
    static const char list[] = "[A]\nbase=ONE.CUBE\n[B]\nbase=TWO.CUBE\n[C]\nshadow=4\n[D]\nbase=NO.CUBE\n[E]\nbase=THREE.CUBE\n";
    put_cube("ONE.CUBE", 17, 0.8);
    put_cube("TWO.CUBE", 17, 0.6);
    put_cube("THREE.CUBE", 17, 0.7);
    put_file("RECIPES.TXT", list);
    start();
    usual();
    s.made = 0;
    pick(1);
    const uint32_t had = opens;
    rest(3000);
    assert(opens == had);                       /* not right after the start */
    rest(30000);
    assert(s.ready[0] == IS_READY && s.ready[1] == IS_READY && s.ready[2] == IS_READY && s.ready[3] == CANNOT && s.ready[4] == IS_READY);
    assert(opens == had + 4 && !files_bound && open_file < 0 && !lut_bound && !s.active && !commits);
    state("Off", "ready");                      /* the missing one was looked for: not a word about the file that is missing */
    rest(5000);
    assert(opens == had + 4);
    static const uint8_t order[] = {5, 1, 3, 2, 5, 2};
    for (uint32_t i = 0; i < sizeof(order); ++i) {
        const unsigned from = steps;
        pick(order[i]);
        assert(steps - from < 60 && commits == i + 1);
        check_grade(order[i]);
    }
    assert(opens == had + 4);
    pick(4);                                    /* chosen, it is looked for again and says why */
    state("B", "no cube file");
    /* the exact mode reads the cubes for its table; what live view gets is ready */
    s.cube[0].grid = s.cube[1].grid = 0;
    pick(6);
    assert(cam.active_grid == 17 && opens == had + 6);
    sees(2);
    pick(6);
    check_grade(2);
    /* the exact mode: live view has the choice at once, the table comes after it */
    pick(6);
    static const uint8_t exact[] = {5, 1, 3, 2};
    for (uint32_t i = 0; i < sizeof(exact); ++i) {
        const unsigned from = steps;
        const uint32_t before = commits, shown_ = previews;
        press(exact[i]);
        while (previews == shown_) assert(!step() && steps < STEPS_MAX);
        assert(steps - from < 40 && commits == before);
        sees(exact[i]);
        assert(!run() && commits == before + 1 && previews == shown_ + 1 && s.active == exact[i] && use_bytes != 800);
    }
    /* switched on with nothing ready, and the camera does not have it; meanwhile another choice, or off again */
    for (uint32_t how = 0; how < 6; ++how) {
        pick(7);
        pick(how & 1 ? 1 : 3);
        assert(!view.on);
        forget();
        nothing();
        s.previewed = 0;
        press(7);
        while (event_count || !s.live || s.job != SHOWING || s.phase != (how < 2 ? FIT : CHUNK)) assert(!step() && steps < STEPS_MAX);
        const uint32_t other = how & 1 ? 2u : 5u;
        if (how < 4) press(other); else press(7);
        assert(!run() && s.job == IDLE);
        if (how < 4) { sees(other); assert(s.active == other); }
        else { sees(0); assert(s.active == (how & 1 ? 1u : 3u)); pick(7); }
        assert(use_bytes != 800 && s.live);
    }
    pick(6);
    /* a new list: everything again */
    put_cube("ONE.CUBE", 17, 0.5);
    pick(8);
    assert(!s.ready[0] && !s.ready[4]);
    pick(1);
    check_grade(1);

    /* a choice while one is made ready: of the same one, of another one, and Off; while it is read and computed */
    for (uint32_t how = 0; how < 6; ++how) {
        start();
        usual();
        s.made = 0;
        pick(1);
        while (s.job != MAKING || s.phase != (how & 1 ? FIT : READ)) assert(!step() && steps < STEPS_MAX);
        const uint32_t making = s.making, wants = how < 2 ? making : how < 4 ? 3u : 0u, reads = opens;
        press(wants);
        assert(!run());
        s.made = NEVER;
        rest(500);
        assert(!files_bound && open_file < 0 && s.active == wants);
        if (wants) check_grade(wants);
        if (how < 2) assert(opens == reads);    /* what was done already is not done twice */
        assert(!s.fitting || s.job == IDLE);
    }
    /* with the pauses of the camera, and more: all are ready in time, and a choice in the row is seen soon */
    imenu_no = FX_OK;
    for (idle_ms = 33; idle_ms < 200; idle_ms *= 3) {
        start();
        usual();
        s.made = 0;
        pick(1);
        pick(3);
        const uint64_t begin = api.time_ms;
        while (!s.ready[0] || !s.ready[1] || !s.ready[3] || !s.ready[4]) assert(!step() && api.time_ms - begin < 30000u);
        rest(1000);
        for (uint32_t i = 0; i < 5; ++i) assert(s.ready[i] == (i == 3 ? CANNOT : IS_READY));
        imenu_focus = FX_IMENU_ROW_FOCUS;
        for (const uint64_t end = api.time_ms + 2500u; api.time_ms < end;) assert(!step());
        imenu.next = (FxImenuRowReply){.flags = FX_IMENU_ROW_CHOSEN, .item = 2};
        const uint64_t from = api.time_ms;
        const uint32_t before = commits;
        while (commits == before) assert(!step() && steps < STEPS_MAX);
        assert(api.time_ms - from < 3u * idle_ms + 100u);
        /* also while the user stays on the row, and the row is asked all the time meanwhile */
        forget();
        const uint32_t asks = imenu.asks;
        const uint64_t stays = api.time_ms;
        while (!s.ready[0] || !s.ready[1] || !s.ready[3] || !s.ready[4]) assert(!step() && api.time_ms - stays < 30000u);
        assert((imenu.asks - asks) * 400u > api.time_ms - stays);
        /* a choice while one is computed does not wait for its end */
        forget();
        while (s.job != MAKING || s.phase != FIT) assert(!step() && steps < STEPS_MAX);
        const uint32_t made_first = s.making, other = made_first == 3u ? 1u : 3u;
        imenu.next = (FxImenuRowReply){.flags = FX_IMENU_ROW_CHOSEN, .item = (uint16_t)other};
        const uint64_t chosen_at = api.time_ms;
        while (s.job == MAKING && s.making == made_first) assert(!step() && api.time_ms - chosen_at < 100u + 2u * idle_ms);
        imenu_focus = 0;
        assert(!run());
        check_grade(other);
    }
    idle_ms = 5;
    imenu_no = FX_ARGUMENT;
    /* choices in the row at any time, in both modes, while others are made ready: the last one is in use in the end */
    imenu_no = FX_OK;
    imenu_focus = FX_IMENU_ROW_FOCUS;
    uint32_t dice = 1;
    for (uint32_t mode = 0; mode < 2; ++mode) for (idle_ms = 5; idle_ms < 50; idle_ms += 28) {
        start();
        usual();
        s.fast = mode;
        s.made = 0;
        pick(1);
        while (imenu.total != 6) assert(!step());
        uint32_t last = 0, forgot = 0;
        for (uint32_t i = 0; i < 300; ++i) {
            dice = dice * 1103515245u + 12345u;
            const uint32_t to = (dice >> 16) % 5u;
            if (to == 4u) continue;             /* its cube is missing */
            /* not while something is computed from them: the module itself begins again when it empties one */
            if ((dice >> 24) % 8u == 0 && s.phase != BEGIN && s.phase != CHUNK && s.phase != FIT) { forget(); ++forgot; }
            imenu.next = (FxImenuRowReply){.flags = FX_IMENU_ROW_CHOSEN, .item = (uint16_t)to};
            last = to;
            for (uint32_t n = (dice >> 8) % 900u; n; --n) assert(!step());
            if (i % 4u) continue;
            const uint64_t end = api.time_ms + 20000u;
            while (imenu.next.flags || s.want != NONE || s.job == RECIPE || s.active != last) {
                if (api.time_ms >= end) printf("mode %u idle %u choice %u: %u, but %u is in use\n", mode, idle_ms, i, last, s.active);
                assert(api.time_ms < end && !step());
            }
        }
        assert(forgot > 5);
    }
    imenu_focus = 0;
    idle_ms = 5;
    imenu_no = FX_ARGUMENT;
    /* the camera refuses it when all are ready: the exact mode, and the cubes it needs are read */
    start();
    usual();
    s.made = 0;
    pick(1);
    rest(40000);
    s.cube[0].grid = s.cube[1].grid = 0;
    no_grades = FX_CAPABILITY;
    pick(1);
    assert(cam.active_grid == 17);
    no_grades = 0;
    /* the exact mode makes them ready too, also without live view */
    for (uint32_t on = 0; on < 2; ++on) {
        start();
        s.live = on;
        s.made = 0;
        pick(1);
        rest(40000);
        assert(s.ready[0] == IS_READY && s.ready[4] == IS_READY);
    }
    /* the end while one is made ready */
    start();
    usual();
    s.made = 0;
    pick(1);
    while (s.job != MAKING || s.phase != READ) assert(!step() && steps < STEPS_MAX);
    api.event = FX_EVENT_STOP;
    while (!step()) {}
    assert(!files_bound && !menu_bound);
}

#ifndef SETTINGS_ONLY
#define SETTINGS_ONLY 0
#endif
int main(void) {
    if (SETTINGS_ONLY) {                        /* test_module_settings.c: a program has 15 s, which is little for all of it */
        settings();
        printf("%u requests\n", steps);
        return 0;
    }
    static LutRaw one, two;
    static const char list[] = "[One]\nbase=ONE.CUBE\n[Both]\nbase=ONE.CUBE\nstyle=TWO.CUBE\nstyle_strength=50\n"
                               "[Tones]\nshadow=-3\n[Gone]\nbase=GONE.CUBE\n[Broken]\nstyle=BAD.CUBE\n[Swapped]\nbase=TWO.CUBE\nstyle=ONE.CUBE\nstyle_strength=50\n";
    enum { ONE_ = 1, BOTH, TONES, GONE, BROKEN, SWAPPED, MODE_, LIVE_, RELOAD, COUNTS, LOG_ = COUNTS + 2 };
    by_itself();
    start();
    pick(1);
    expect(0, "* Off (no RECIPES.TXT)");
    put_file("RECIPES.TXT", "[a]\nshadow=9\n");
    pick(1);
    expect(0, "* Off (list line 2)");
    assert(shown_rows == 1);
    put_file("RECIPES.TXT", list);
    put_cube("ONE.CUBE", 17, 0.8);
    put_cube("TWO.CUBE", 33, 0.5);
    put_file("BAD.CUBE", "LUT_3D_SIZE 2\n0 0 0\nx\n");
    pick(1);
    assert(shown_rows == 7 && !lut_bound && !commits);
    expect(MODE_, "  Mode: exact");
    expect(LIVE_, "  Live view: off");
    expect(0, "* Off");
    expect(BOTH, "  Both");
    expect(RELOAD, "  Reload list");
    expect(COUNTS, "  Done / skipped: -");

    LutParser p;
    for (int i = 0; i < 2; ++i) for (unsigned f = 0; f < files_on_card; ++f) if (!strcmp(card[f].name, i ? "LUTS\\TWO.CUBE" : "LUTS\\ONE.CUBE")) {
        (void)lut_parse_begin(&p, i ? &two : &one);
        (void)lut_parse_feed(&p, card[f].data, card[f].size);
        assert(lut_parse_end(&p) == LUT_OK);
    }
    pick(ONE_);
    expect(0, "  Off");
    expect(ONE_, "* One");
    assert(selected == ONE_);
    expect(COUNTS + 1, "  Last photo: none yet");
    check_table(&one, 0, 0);
    /* the file that is already there is not read again, whatever its place in the recipe */
    opens = 0;
    pick(BOTH);
    assert(opens == 1);
    check_table(&one, &two, 0);
    pick(SWAPPED);
    assert(opens == 1);
    check_table(&two, &one, 0);
    pick(TONES);
    assert(opens == 1);
    check_table(0, 0, -3);
    pick(ONE_);
    assert(opens == 1 && commits == 5 && !view_asks && previews == 5);
    fast_photos(ONE_);

    /* Live view: the recipe in use, and from then on each one, before its table */
    pick(LIVE_);
    expect(LIVE_, "  Live view: on");
    expect(ONE_, "* One");
    sees(ONE_);
    assert(view_asks == 1 && previews == 5 && selected == ONE_ && commits == 5);
    check_table(&one, 0, 0);
    press(BOTH);
    while (previews == 5) assert(!step() && steps < STEPS_MAX);
    sees(BOTH);
    assert(commits == 5);
    check_table(&one, 0, 0);                    /* photos have the one before until the table is complete */
    assert(!run() && commits == 6 && previews == 6);
    check_table(&one, &two, 0);
    sees(BOTH);
    pick(TONES);
    sees(TONES);
    check_table(0, 0, -3);
    look_again();
    rest(20000);
    assert(view.on && view_asks == 1 && previews == 7);
    pick(LIVE_);
    expect(LIVE_, "  Live view: off");
    assert(!view.on && view_asks == 2 && lut_bound);
    pick(ONE_);
    assert(!view.on && view_asks == 2 && previews == 8);
    fast_photos(ONE_);
    /* without a recipe it is only remembered */
    pick(0);
    pick(LIVE_);
    expect(LIVE_, "  Live view: on");
    expect(0, "* Off");
    assert(view_asks == 2 && !lut_bound);
    pick(ONE_);
    sees(ONE_);
    assert(view_asks == 3);
    /* What goes wrong there does not touch the recipe, and switching it on tries again. */
    static const struct { uint32_t op, result; const char *text; } blind[] = {
        {OP_LIVE, FX_BUDGET, "  Live view: failed"}, {OP_LIVE, FX_STATE, "  Live view: not here"}, {OP_LIVE, FX_ARGUMENT, "  Live view: not here"},
        {OP_LIVE, FX_BUSY, "  Live view: busy"}, {OP_LIVE, FX_BOUNDS, "  Live view: failed"},
        {OP_BEGIN, FX_CAPABILITY, "  Live view: not here"}, {OP_BEGIN, FX_STATE, "  Live view: not here"}, {OP_BEGIN, FX_ARGUMENT, "  Live view: not here"},
        {OP_BEGIN, FX_BUDGET, "  Live view: failed"}, {OP_BEGIN, FX_BUSY, "  Live view: busy"},
        {OP_CHUNK, FX_BOUNDS, "  Live view: failed"}, {OP_COMMIT, FX_INTEGRITY, "  Live view: failed"}, {OP_COMMIT, FX_BUSY, "  Live view: busy"}};
    for (unsigned i = 0; i < sizeof(blind) / sizeof(*blind); ++i) {
        /* while it is off, only fast photos are without: they get the table */
        if (blind[i].op == OP_LIVE) continue;
        for (int before = 0; before < 2; ++before) {
            pick(0);
            if (s.live) pick(LIVE_);
            if (before) pick(TONES);            /* it is not to stay there */
            fail(blind[i].op, blind[i].result, blind[i].result == FX_BUSY ? TRIES + 1 : 1);
            pick(ONE_);
            assert(!fail_times && !has_seen && !view.on);
            expect(LIVE_, "  Live view: off");
            expect(ONE_, "* One");
            check_table(&one, 0, 0);
            const uint32_t had = previews;
            rest(3000);
            assert(!has_seen && previews == had);
            if (before) {
                pick(BOTH);
                if (blind[i].result != FX_CAPABILITY && blind[i].result != FX_STATE && blind[i].result != FX_ARGUMENT) { fast_photos(BOTH); continue; }
                assert(!has_seen);              /* an older Port is not asked with each choice */
            }
            pick(LIVE_);
            sees(before ? BOTH : ONE_);
        }
    }
    for (unsigned i = 0; i < sizeof(blind) / sizeof(*blind); ++i) for (int alone = 0; alone < 2; ++alone) {
        if (alone && blind[i].op != OP_LIVE) continue;
        pick(0);
        if (s.live != 1u) pick(LIVE_);
        if (alone) {                            /* switched on with a recipe in use, or on already */
            pick(LIVE_);
            pick(ONE_);
        }
        fail(blind[i].op, blind[i].result, blind[i].result == FX_BUSY ? TRIES + 1 : 1);
        pick(alone ? (uint32_t)LIVE_ : (uint32_t)ONE_);
        assert(!fail_times);
        expect(LIVE_, blind[i].text);
        expect(0, "  Off");
        expect(ONE_, "* One");
        check_table(&one, 0, 0);
        assert(!view.on);
        rest(3000);
        assert(!view.on);
        pick(LIVE_);
        expect(LIVE_, "  Live view: on");
        sees(ONE_);
    }
    /* the recipe before is not left in live view when the new one cannot go there */
    pick(TONES);
    fail(OP_COMMIT, FX_INTEGRITY, 1);
    pick(ONE_);
    expect(LIVE_, "  Live view: failed");
    expect(ONE_, "* One");
    assert(!view.on);
    pick(LIVE_);
    sees(ONE_);
    fail(OP_BEGIN, FX_BUSY, 60);
    pick(TONES);
    expect(LIVE_, "  Live view: on");
    sees(TONES);
    assert(!fail_times);
    /* the main switch in between: all of it again */
    static const uint32_t cut_at[] = {OP_BEGIN, OP_CHUNK, OP_COMMIT, OP_LIVE};
    for (unsigned i = 0; i < sizeof(cut_at) / sizeof(*cut_at); ++i) {
        pick(0);
        fail(cut_at[i], FX_STALE, 1);
        pick(i & 1 ? TONES : ONE_);
        assert(!fail_times);
        expect(0, "  Off");
        sees(i & 1 ? TONES : ONE_);
    }
    pick(ONE_);
    /* a table that fails: live view goes back to the recipe that photos have */
    press(BOTH);
    while (!own_view || s.showing || s.phase != CHUNK) assert(!step() && steps < STEPS_MAX);
    waiting = 0;
    sees(BOTH);
    fail(OP_CHUNK, FX_BOUNDS, 1);
    assert(!run());
    expect(ONE_, "* One");
    expect(BOTH, "! Both");
    expect(LIVE_, "  Live view: on");
    check_table(&one, 0, 0);
    sees(ONE_);
    /* it went off by itself: the list says so, and nobody has to press anything */
    view_gone = 1;
    view.on = 0;
    rest(1100);
    expect(LIVE_, "  Live view: failed");
    expect(ONE_, "* One");
    assert(!view.on && !s.held);
    view_gone = 0;
    pick(LIVE_);
    expect(LIVE_, "  Live view: on");
    sees(ONE_);
    /* the switch is used while a recipe is loading, which then fails or not: the list tells the truth */
    for (int on = 0; on < 2; ++on) for (int fails = 0; fails < 2; ++fails) for (int early = 0; early < 2; ++early) {
        if (s.live == (uint32_t)on) pick(LIVE_);
        pick(TONES);
        assert(view.on == (uint32_t)!on);
        s.cube[0].grid = s.cube[1].grid = 0;
        if (early) memset(s.ready, 0, sizeof(s.ready));
        press(BOTH);
        while (early ? s.phase != READ : s.phase != CHUNK || s.showing) assert(!step() && steps < STEPS_MAX);
        press(LIVE_);
        while (event_count || s.looking) assert(!step() && steps < STEPS_MAX);
        assert(s.live == (uint32_t)on && s.job == RECIPE);
        waiting = 0;
        if (fails) {
            while (s.phase != CHUNK || s.showing) assert(!step() && steps < STEPS_MAX);
            waiting = 0;
            fail(OP_CHUNK, FX_BOUNDS, 1);
        }
        assert(!run() && !fail_times);
        expect(LIVE_, on ? "  Live view: on" : "  Live view: off");
        expect(fails ? TONES : BOTH, fails ? "* Tones" : "* Both");
        sees(!on ? 0 : fails ? TONES : BOTH);
    }
    /* the camera is busy for long when it is switched off: later, and the menu works meanwhile */
    fail(OP_LIVE, FX_BUSY, TRIES + 5);
    pick(LIVE_);
    expect(LIVE_, "  Live view: ending");
    assert(view.on);
    look_again();
    rest(8000);
    expect(LIVE_, "  Live view: off");
    assert(!view.on && !fail_times);
    /* "ending", and on again before it has ended */
    pick(LIVE_);
    assert(view.on);
    fail(OP_LIVE, FX_BUSY, TRIES + 3);
    pick(LIVE_);
    expect(LIVE_, "  Live view: ending");
    pick(LIVE_);
    expect(LIVE_, "  Live view: on");
    rest(3000);
    assert(view.on);
    /* an older Port is asked once, not every second */
    pick(LIVE_);
    no_own = FX_CAPABILITY;
    pick(BOTH);                                 /* not the one that live view had */
    const uint32_t shown_before = previews;
    pick(LIVE_);
    expect(LIVE_, "  Live view: not here");
    rest(5000);
    assert(previews == shown_before && !view.on);
    no_own = 0;
    /* the main switch, noticed while asking for live view */
    pick(LIVE_);
    sees(BOTH);
    fail(OP_LIVE, FX_STALE, 1);
    rest(1100);
    expect(0, "* Off (switched off)");
    assert(!lut_bound);
    pick(ONE_);
    sees(ONE_);
    pick(LIVE_);
    expect(LIVE_, "  Live view: off");
    opens = 0;
    commits = 5;

    /* a recipe that fails leaves the one in use alone */
    pick(GONE);
    expect(0, "  Off (no cube file)");
    expect(ONE_, "* One");
    expect(GONE, "! Gone");
    check_table(&one, 0, 0);
    pick(BROKEN);
    expect(0, "  Off (cube line 3)");
    put_file("BAD.CUBE", "LUT_3D_SIZE 2\n0 0 0\n");
    pick(BROKEN);
    expect(0, "  Off (cube too short)");
    put_file("BAD.CUBE", "LUT_1D_SIZE 2\n0 0 0\n");
    pick(BROKEN);
    expect(0, "  Off (cube not usable)");
    check_table(&one, 0, 0);
    /* a failed file is complete after it was repaired, and a slot with a failed file is never used */
    pick(BOTH);
    check_table(&one, &two, 0);
    put_cube("BAD.CUBE", 5, 0.3);
    pick(BROKEN);
    expect(BROKEN, "* Broken");
    assert(use_bytes == 5 * 5 * 5 * 6);
    pick(BOTH);

    static const struct { uint32_t op, result; const char *text; } wrong[] = {
        {OP_FILES, FX_CAPABILITY, "  Off (card error)"}, {OP_READ, FX_IO, "  Off (card error)"},
        {OP_BEGIN, FX_STATE, "  Off (not installed)"},
        {OP_CHUNK, FX_INTEGRITY, "  Off (failed)"}, {OP_COMMIT, FX_INTEGRITY, "  Off (failed)"},
        {OP_CHUNK, FX_BUSY, "  Off (camera busy)"}};
    for (unsigned i = 0; i < sizeof(wrong) / sizeof(*wrong); ++i) {
        put_file("BAD.CUBE", "x");
        s.cube[0].grid = s.cube[1].grid = 0;
        pick(BOTH);
        fail(wrong[i].op, wrong[i].result, TRIES + 1);
        s.cube[0].grid = s.cube[1].grid = 0;
        pick(ONE_);
        expect(0, wrong[i].text);
        expect(ONE_, "! One");
        expect(BOTH, "* Both");
        check_table(&one, &two, 0);
        /* the same for the one in use, chosen again: it is still in use and is shown so */
        fail(wrong[i].op, wrong[i].result, TRIES + 1);
        s.cube[0].grid = s.cube[1].grid = 0;
        pick(BOTH);
        expect(0, wrong[i].text);
        expect(ONE_, "  One");
        expect(BOTH, "* Both");
        check_table(&one, &two, 0);
        fail(0, 0, 0);
    }
    /* No memory for a second table: the one in use goes first. Not even for one: Off, and it says why */
    const uint32_t gone_first = restores;
    fail(OP_BEGIN, FX_BUDGET, 1);
    pick(ONE_);
    state("One", "in use");
    expect(0, "  Off");
    check_table(&one, 0, 0);
    assert(restores == gone_first + 1 && !fail_times);
    fail(OP_BEGIN, FX_BUDGET, 2);
    pick(BOTH);
    state("Off", "no memory");
    expect(0, "* Off (no memory)");
    expect(BOTH, "! Both");
    assert(!fail_times && !use_bytes && !lut_bound && s.recipes.count);
    /* busy for a while is not an error, and nothing is sent twice */
    static const uint32_t busy[] = {OP_FILES, OP_OPEN, OP_READ, OP_BEGIN, OP_CHUNK, OP_COMMIT, OP_LIST};
    for (unsigned i = 0; i < sizeof(busy) / sizeof(*busy); ++i) {
        s.cube[0].grid = s.cube[1].grid = 0;
        fail(busy[i], FX_BUSY, 60);
        pick(i & 1 ? ONE_ : BOTH);
        assert(!fail_times);
        expect(0, "  Off");
        if (i & 1) check_table(&one, 0, 0);
        else check_table(&one, &two, 0);
    }

    /* status, with a recipe and without */
    cam.applied = 1234;
    cam.skipped = 5;
    cam.last_size = 5568 | 3712u << 16;
    cam.last_us = 850999;
    look_again();
    expect(COUNTS, "  Done / skipped: 1234 / 5");
    expect(COUNTS + 1, "  Last photo: done, 850 ms");
    cam.skip = COLOR_LUT_SKIP_FORMAT;
    cam.last_format = 3 | 2u << 16;
    look_again();
    expect(COUNTS + 1, "  Last photo: format 3/2");
    cam.skip = COLOR_LUT_SKIP_SIZE;
    cam.applied = cam.skipped = 4000000000u;
    look_again();
    expect(COUNTS + 1, "  Last photo: size 5568x3712");
    assert(lut_bound);
    pick(0);
    expect(0, "* Off");
    assert(!lut_bound && !use_bytes && !selected);
    look_again();
    assert(!lut_bound);

    /* of several quick choices only the last one is done */
    const uint32_t before = commits;
    press(ONE_); press(TONES); press(0); press(BOTH);
    assert(!run() && commits == before + 1);
    check_table(&one, &two, 0);
    pick(60);                                   /* a row that is not there */
    expect(BOTH, "* Both");

    /* the camera let go of the table */
    fail(OP_QUERY, FX_STALE, 1);
    look_again();
    expect(0, "* Off (switched off)");
    assert(!lut_bound);
    fail(OP_LUT, FX_STATE, 1);
    pick(ONE_);
    expect(0, "* Off (not installed)");
    assert(!lut_bound);
    pick(ONE_);
    expect(ONE_, "* One");

    /* the main switch: noticed without a choice, a busy camera is not that, and the next choice works at once */
    static const uint32_t gone[] = {FX_STALE, FX_INTERRUPTED};
    for (unsigned i = 0; i < 2; ++i) {
        fail(OP_QUERY, FX_BUSY, 3);
        steps_of(1500);
        expect(ONE_, "* One");
        assert(!fail_times && lut_bound);
        fail(OP_QUERY, gone[i], 1);
        steps_of(500);
        expect(0, "* Off (switched off)");
        expect(ONE_, "  One");
        assert(!fail_times && !lut_bound && !selected);
        pick(ONE_);
        expect(ONE_, "* One");
        expect(0, "  Off");
        /* a choice comes before it was noticed */
        fail(OP_BEGIN, gone[i], 1);
        pick(TONES);
        expect(TONES, "* Tones");
        expect(0, "  Off");
        fail(OP_BEGIN, gone[i], 2);
        pick(ONE_);
        expect(0, "* Off (switched off)");
        expect(ONE_, "! One");
        assert(!lut_bound);
        fail(OP_LUT, FX_INTERRUPTED, 1);
        pick(ONE_);
        expect(0, "* Off (switched off)");
        pick(ONE_);
        expect(ONE_, "* One");
    }
    steps_of(1000);
    assert(lut_bound);
    cam.active_grid = 0;                        /* the service is there but has no table */
    steps_of(500);
    expect(0, "* Off (switched off)");
    pick(ONE_);

    /* no cache */
    cam.applied = 1234;
    cam.skipped = 5;
    cam.cache_bytes = 0;
    look_again();
    expect(COUNTS, "  Done / skipped: 1234 / 5, slow");
    pick(0);
    expect(COUNTS, "  Done / skipped: 1234 / 5");
    cam.cache_bytes = 1u << 20;

    /* a choice while a recipe is loading: at each place of it */
    for (int what = 0; what < 6; ++what) for (unsigned at = 8; at < 1200; at += 97) {
        pick(TONES);
        s.cube[0].grid = s.cube[1].grid = 0;
        const uint32_t had = commits;
        opens = 0;
        press(BOTH);
        for (unsigned i = 0; i < at; ++i) assert(!step());
        const int before_end = commits == had;
        static const uint32_t what_[] = {0, ONE_, BOTH, COUNTS, RELOAD, LIVE_};
        press(what_[what]);
        const unsigned from = steps;
        if (!what) {
            while (lut_bound) assert(!step() && steps < STEPS_MAX);
            assert(steps - from < 90);          /* 0.45 s */
            if (before_end && at < 1000) assert(commits == had);
        }
        assert(!run() && !files_bound && open_file < 0);
        if (what == 0 || what == 4) { expect(0, "* Off"); expect(BOTH, "  Both"); assert(!lut_bound && !selected); }
        if (what == 1) { expect(ONE_, "* One"); expect(BOTH, "  Both"); check_table(&one, 0, 0); assert(selected == ONE_); }
        if (what == 2 || what == 3 || what == 5) { expect(BOTH, "* Both"); check_table(&one, &two, 0); assert(selected == BOTH); }
        if (what == 3 || what == 5) assert(commits == had + 1 && opens == 2);
        if (what == 5) { expect(LIVE_, "  Live view: on"); sees(BOTH); pick(LIVE_); }
        expect(LIVE_, "  Live view: off");
        if (what == 2) assert(opens == 2);
    }

    /* a choice on the old list while the new one is read, or while that fails */
    pick(ONE_);
    for (int broken = 0; broken < 2; ++broken) {
        const uint32_t had = commits;
        if (broken) put_file("RECIPES.TXT", "x\n");
        press(RELOAD);
        while (!files_bound) assert(!step() && steps < STEPS_MAX);
        press(ONE_);
        assert(!run() && commits == had && !lut_bound && !selected);
        expect(0, broken ? "* Off (list line 1)" : "* Off");
        assert(shown_rows == (broken ? 1 : 7));
    }
    put_file("RECIPES.TXT", list);
    pick(1);
    pick(ONE_);
    expect(ONE_, "* One");
    /* also at the moment the new list appears */
    unsigned ignored = 0;
    for (unsigned at = 0; at < 40; ++at) {
        pick(RELOAD);
        press(RELOAD);
        for (unsigned i = 0; i < at; ++i) assert(!step());
        const uint32_t had = commits;
        press(ONE_);
        assert(!run());
        /* taken or not, the mark of the menu tells the truth */
        assert(selected == s.active && s.active == (commits == had ? 0u : (uint32_t)ONE_));
        ignored += commits == had;
    }
    assert(ignored > 5 && ignored < 40);
    pick(ONE_);

    /* a new list: back to the camera's colours, files are read again */
    put_file("RECIPES.TXT", "chroma=crcb\nlive_view=on\n[New]\nbase=ONE.CUBE\n");
    put_cube("ONE.CUBE", 9, 0.4);
    pick(RELOAD);
    assert(shown_rows == 2 && !lut_bound && !use_bytes);
    pick(1);
    assert(use_bytes == 9 * 9 * 9 * 6 && swap == COLOR_LUT_SWAP_CHROMA && view.on);
    expect(3, "  Live view: on");
    char many[1200] = "";
    for (int i = 0; i < RECIPE_MAX; ++i) snprintf(many + strlen(many), 40, "[R%d]\nshadow=1\n", i);
    put_file("RECIPES.TXT", many);
    pick(4);
    assert(shown_rows == RECIPE_MAX + 1);
    expect(RECIPE_MAX + 2, "  Live view: on");
    expect(RECIPE_MAX, "  R31");
    pick(RECIPE_MAX);
    expect(RECIPE_MAX, "* R31");

    /* STOP at any moment closes everything the module knows of. The answer to an open may be lost, the Port takes that back */
    put_file("RECIPES.TXT", list);
    imenu_no = FX_OK;
    for (unsigned logs_ = 0; logs_ < 2; ++logs_) for (unsigned at = 0; at < 1500; at += at < 60 ? 1 : 37) {
        start();
        press(1);
        assert(!run());
        if (logs_) {
            pick(LOG_);
            rest(300);
            for (int i = 0; i < 40; ++i) photo();
            press(LOG_);
        } else {
            press(BOTH);
            if (at & 2) { set_to(REMEMBER, 1); rest(450); }
        }
        for (unsigned i = 0; i < at; ++i) assert(!step());
        const int opening = Q.arg[0] == FX_BIND_OPEN;
        api.event = FX_EVENT_STOP;
        if (at & 1) ex.reply.sequence = 0;      /* the last answer got lost */
        int rc = 0;
        for (int i = 0; i < 7 && !rc; ++i) rc = step();
        assert(rc == -1 && !menu_bound && lut_bound + (uint32_t)files_bound + card_bound + imenu.bound <= (uint32_t)opening);
    }

    imenu_no = FX_ARGUMENT;
    start();
    fail(OP_LIST, FX_STALE, 1);
    press(1);
    assert(run() == 5);                         /* no menu: leave, the Port cleans up */
    start();
    api.generation = 9;
    assert(fenestra_module_entry(&api.base) == 3);
    assert(fenestra_module_entry(0) == 1);
    kept_bytes = 0;                             /* a new card: the settings of above are not on it */
    fast_mode();
    ready_before();
    logs();
    third_row();
    button();
    printf("%u requests\n", steps);
    return 0;
}
#endif
