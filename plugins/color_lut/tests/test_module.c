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

enum { MENU_TOKEN = 51, ROW = 7, FILES_TOKEN = 60, LUT_TOKEN = 89 };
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

/* ---- camera ---- */
static uint8_t table[33 * 33 * 33 * 6], in_use[sizeof(table)];
static uint32_t staged, want_bytes, use_bytes, use_crc, lut_bound, menu_bound, commits, swap;
static ColorLutStatus cam;
static ColorLutLiveStatus view;     /* live view */
static uint32_t view_asks, view_gone;       /* the second: the camera has no time for it */
static uint32_t no_grades, was_table;       /* the answer of a Port without grades; the last COMMIT was a table */
static uint32_t held;                       /* memory for live view. COMMIT keeps it, only LIVE gives it back */

/* ---- menu ---- */
static char shown[FX_Z63_MENU2_LIST_MAX][64];
static uint32_t shown_rows, selected;
static uint32_t events[8], event_count;
static int waiting;     /* the module asked for an event and there was none */
static void press(uint32_t row) { events[event_count++] = selected = row; waiting = 0; }    /* the menu moves its mark */

static uint32_t fail_op, fail_result, fail_times;   /* the request to refuse, 0: none */
static int refused(uint32_t op) {
    if (fail_op != op || !fail_times) return 0;
    --fail_times;
    return 1;
}
enum { OP_FILES = 1, OP_OPEN, OP_READ, OP_LUT, OP_BEGIN, OP_CHUNK, OP_COMMIT, OP_QUERY, OP_LIST, OP_CLOSE_LUT, OP_LIVE };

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
        assert(!strcmp((char *)Q.data, COLOR_LUT_NAME) && Q.arg[1] == COLOR_LUT_VERSION && !lut_bound);
        if (refused(OP_LUT)) return fail_result;
        lut_bound = 1;
        a->value[0] = LUT_TOKEN;
        return FX_OK;
    }
    if (op == FX_BIND_CLOSE) {
        if (Q.arg[1] == LUT_TOKEN) {
            assert(lut_bound);
            held = lut_bound = use_bytes = staged = want_bytes = cam.active_grid = view.on = view.built = 0;
            return refused(OP_CLOSE_LUT) ? fail_result : FX_OK;
        }
        if (Q.arg[1] == FILES_TOKEN) { assert(files_bound); files_bound = 0; open_file = -1; return FX_OK; }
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
            assert(Q.bytes == sizeof(row) && row.size == sizeof(row) && row.control == FX_Z63_MENU2_CONTROL_LIST && row.visible);
            a->value[0] = ROW;
            return FX_OK;
        }
        case FX_Z63_MENU2_VERSION << 8 | FX_Z63_MENU2_LIST_SET: {
            FxZ63Menu2ListChunk c;
            assert(Q.bytes == sizeof(c));
            memcpy(&c, Q.data, sizeof(c));
            if (refused(OP_LIST)) return fail_result;
            assert(c.handle == ROW && !c.reserved && c.total <= 65 && c.count <= 12 && c.offset + c.count <= c.total);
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
            if (!event_count) { waiting = 1; return FX_EMPTY; }
            const FxZ63Menu2Event e = {ROW, 1, events[0], 0};
            memmove(events, events + 1, sizeof(events) - sizeof(events[0]));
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
            assert(open_file < 0 && (strcmp(f.name, "LUTS\\RECIPES.TXT") || !lut_bound) && f.mode == FX_FILE_READ_ONLY && memchr(f.name, 0, sizeof(f.name)));
            ++opens;
            if (refused(OP_OPEN)) return fail_result;
            for (unsigned i = 0; i < files_on_card; ++i) if (!strcmp(card[i].name, f.name)) open_file = (int)i;
            if (open_file < 0) return FX_EMPTY;
            file_at = 0;
            a->value[0] = 3;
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
    assert(Q.arg[1] == LUT_TOKEN && lut_bound);
    if (Q.arg[2] == COLOR_LUT_STAGE_BEGIN) {
        ColorLutBegin b;
        assert(Q.bytes == sizeof(b));
        memcpy(&b, Q.data, sizeof(b));
        if (refused(OP_BEGIN)) return fail_result;
        if (b.kind == COLOR_LUT_KIND_GRADE && no_grades) return no_grades;
        if (b.kind == COLOR_LUT_KIND_GRADE) {
            assert(b.domain == COLOR_LUT_DOMAIN_PHOTO && b.grid == 1 && b.bytes == 800 && !b.flags && !b.reserved);
            want_bytes = b.bytes;
            staged = 0;
            cam.kinds = 1;
            goto status;
        }
        assert(b.kind == COLOR_LUT_KIND_3D_YCC && b.domain == COLOR_LUT_DOMAIN_PHOTO && !b.reserved);
        assert(b.grid >= 2 && b.grid <= 33 && b.bytes == b.grid * b.grid * b.grid * 6);
        want_bytes = b.bytes;
        staged = 0;
        swap = b.flags;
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
        memcpy(in_use, table, staged);
        use_bytes = staged;
        use_crc = c.crc32;
        cam.active_grid = cam.kinds;
        cam.active_crc32 = c.crc32;
        ++commits;
        if (use_bytes == 800) { assert(!held || cam.active_grid == 1); }
        if (use_bytes != 800 || was_table) view.on = view.built = held = 0;
        was_table = use_bytes != 800;
    } else if (Q.arg[2] == COLOR_LUT_LIVE) {
        ColorLutLive c;
        assert(Q.bytes == sizeof(c));
        memcpy(&c, Q.data, sizeof(c));
        assert(c.on <= 1 && !c.reserved && use_bytes);
        if (refused(OP_LIVE)) return fail_result;
        view_asks += !c.on || !view.on;         /* those that change something */
        if (use_bytes == 800) {
            held = view.on = c.on;
            view.built = view.total = 1;
            memcpy(a->data, &view, sizeof(view));
            a->bytes = sizeof(view);
            return FX_OK;
        }
        view.total = 4129;
        if (!c.on) held = view.on = view.built = view_gone = view.skip = 0;
        else if (view_gone) {
            held = view.on = view.built = 0;
            view.skip = COLOR_LUT_SKIP_SLOW;
        } else {
            held = 1;
            view.built = view.built + 256 < view.total ? view.built + 256 : view.total;
            view.on = view.built == view.total;
        }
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
    api.time_ms += 5;
    ++steps;
    return 0;
}
static int run(void) {
    for (int i = 0; i < 40000; ++i) {
        const int rc = step();
        if (rc) return rc;
        if (waiting && s.want == NONE && !event_count && !s.looking && !s.old_list) return 0;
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
    view_asks = view_gone = 0;
    cam.cache_bytes = 1u << 20;
    lut_bound = menu_bound = files_bound = use_bytes = event_count = fail_op = commits = opens = 0;
    open_file = -1;
    waiting = 0;
    api = (FxServiceModule){.base = {.bytes = sizeof(api), .abi = FX_ABI}, .service_abi = FX_SERVICE_ABI,
                            .owner = 3, .generation = 4, .exchange = &ex, .event = FX_EVENT_TICK, .capabilities = FX_SDK_SIMD};
    assert(!run() && menu_bound && shown_rows == 2 && !strcmp(shown[0], "* Off") && !strcmp(shown[1], "  Load list"));
    assert(!files_bound && !lut_bound && !opens);    /* nothing is read before the user asks */
    s.fast = s.live = 0;        /* the exact mode, but for fast_mode() */
}
static void pick(uint32_t row) { press(row); assert(!run() && !files_bound && open_file < 0); }
static void steps_of(unsigned n) { while (n--) assert(!step()); }
static void rest(uint32_t ms) { for (const uint64_t end = api.time_ms + ms; api.time_ms < end;) assert(!step()); assert(!run()); }
static void expect(uint32_t row, const char *text) {
    if (strcmp(shown[row], text)) { printf("row %u: \"%s\", expected \"%s\"\n", row, shown[row], text); assert(0); }
}
static void fail(uint32_t op, uint32_t result, uint32_t times) { fail_op = op; fail_result = result; fail_times = times; }

static void check_table(const LutRaw *base, const LutRaw *style, int shadow) {
    static uint8_t want[sizeof(table)];
    const LutRecipe q = {.base = base, .style = style, .base_strength = 100, .style_strength = 50, .shadow = shadow};
    LutBake b;
    assert(lut_bake_begin(&b, &q) == LUT_OK);
    const uint32_t n = b.grid * b.grid * b.grid;
    lut_bake_nodes(&b, 0, n, want);
    assert(use_bytes == n * 6 && !memcmp(want, in_use, use_bytes) && lut_bound);
}

static void check_grade(uint32_t recipe) {
    static GradeFit f;
    static LutBake b;
    const Recipe *q = &s.recipes.item[recipe - 1];
    LutRecipe r = {.base_strength = 100, .style_strength = 100, .shadow = q->shadow};
    for (int i = 0; i < 2; ++i) if (s.cube[i].grid && !strcmp(s.cube_name[i], q->file[0])) r.base = &s.cube[i];
    assert(lut_bake_begin(&b, &r) == LUT_OK);
    grade_fit_begin(&f, &b);
    while (!grade_fit_step(&f)) {}
    assert(use_bytes == sizeof(f.best) && !memcmp(&f.best, in_use, sizeof(f.best)) && cam.active_grid == 1);
}

/* the usual mode: the recipe goes into the colour hardware, and live view comes with it */
static void fast_mode(void) {
    enum { ONE_ = 1, DARK, MODE_, LIVE_, RELOAD, COUNTS };
    static const char list[] = "[One]\nbase=ONE.CUBE\n[Dark]\nshadow=4\n";
    put_cube("ONE.CUBE", 17, 0.8);
    for (int how = 0; how < 2; ++how) {
        start();
        s.fast = 1;
        s.floats = how ? 0 : 1;                 /* the camera may refuse floating point to modules */
        put_file("RECIPES.TXT", list);
        pick(1);
        expect(MODE_, how ? "  Mode: exact only" : "  Mode: fast");
        expect(LIVE_, how ? "  Live view: off" : "  Live view: on");
        pick(ONE_);
        assert(cam.active_grid == (how ? 17u : 1u) && view.on == !how);
    }
    start();
    s.fast = 1;
    put_file("RECIPES.TXT", list);
    pick(1);
    pick(ONE_);
    check_grade(ONE_);
    expect(ONE_, "* One");
    expect(LIVE_, "  Live view: on");
    assert(view.on && commits == 1);
    expect(COUNTS + 1, "  No photo yet");
    cam.applied = 3;
    cam.cache_bytes = 0;                        /* means nothing here */
    pick(COUNTS);
    expect(COUNTS, "  Done 3, skipped 0");
    expect(COUNTS + 1, "  Last photo: done");
    cam.skip = COLOR_LUT_SKIP_FORMAT;
    pick(COUNTS);
    expect(COUNTS + 1, "  HEIF: no LUT");
    cam.skip = 0;
    cam.cache_bytes = 1u << 20;
    rest(3000);
    expect(ONE_, "* One");
    const unsigned from = steps;
    pick(DARK);
    check_grade(DARK);
    assert(view.on && commits == 2 && steps - from < 800);

    /* to the exact mode and back, with the recipe in use. Live view is off there by itself, unless somebody wants it */
    pick(MODE_);
    expect(MODE_, "  Mode: exact");
    expect(LIVE_, "  Live view: off");
    expect(DARK, "* Dark");
    assert(cam.active_grid == 33 && !view.on && commits == 3);
    pick(MODE_);
    expect(MODE_, "  Mode: fast");
    expect(LIVE_, "  Live view: on");
    check_grade(DARK);
    assert(view.on);
    pick(LIVE_);
    assert(!view.on && commits == 4);
    pick(MODE_);
    pick(MODE_);
    expect(LIVE_, "  Live view: off");
    assert(!view.on && cam.active_grid == 1);
    pick(LIVE_);
    pick(MODE_);
    expect(LIVE_, "  Live view: on");
    assert(view.on && view.total > 1);
    pick(MODE_);
    assert(view.on && view.total == 1);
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
        s.cube[0].grid = s.cube[1].grid = 0;
        press(ONE_);
        while (s.phase != (fits ? FIT : READ)) assert(!step());
        press(MODE_);
        assert(!run());
        expect(MODE_, "  Mode: exact");
        expect(ONE_, "* One");
        assert(cam.active_grid == 17);
        pick(MODE_);
        assert(cam.active_grid == 1);
    }
    /* another choice, or Off, during the fit */
    pick(DARK);
    for (uint32_t other = 0; other < 2; ++other) {
        press(DARK - other);
        while (s.phase != FIT) assert(!step());
        press(other ? DARK : 0u);
        assert(!run());
        expect(other ? DARK : 0u, other ? "* Dark" : "* Off");
    }

    /* a Port without grades: exact, and it says so. Tried again with a new list */
    static const uint32_t no[] = {FX_CAPABILITY, FX_STATE, FX_ARGUMENT};
    for (unsigned i = 0; i < 3; ++i) {
        no_grades = no[i];
        s.live_set = 0;
        pick(RELOAD);
        expect(MODE_, "  Mode: fast");
        pick(ONE_);
        expect(MODE_, "  Mode: exact only");
        expect(LIVE_, "  Live view: off");
        expect(ONE_, "* One");
        assert(cam.active_grid == 17 && !view.on);
        no_grades = 0;
        pick(DARK);
        assert(cam.active_grid == 33);
        pick(RELOAD);
        pick(ONE_);
        assert(cam.active_grid == 1 && view.on);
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
    /* the list decides */
    put_file("RECIPES.TXT", "mode=exact\n[One]\nbase=ONE.CUBE\n");
    pick(RELOAD);
    expect(2, "  Mode: exact");
    pick(1);
    assert(cam.active_grid == 17 && !view.on);
    put_file("RECIPES.TXT", "mode=fast\nlive_view=off\n[One]\nbase=ONE.CUBE\n");
    pick(4);
    expect(2, "  Mode: fast");
    pick(1);
    assert(cam.active_grid == 1 && !view.on);
}

int main(void) {
    static LutRaw one, two;
    static const char list[] = "[One]\nbase=ONE.CUBE\n[Both]\nbase=ONE.CUBE\nstyle=TWO.CUBE\nstyle_strength=50\n"
                               "[Tones]\nshadow=-3\n[Gone]\nbase=GONE.CUBE\n[Broken]\nstyle=BAD.CUBE\n[Swapped]\nbase=TWO.CUBE\nstyle=ONE.CUBE\nstyle_strength=50\n";
    enum { ONE_ = 1, BOTH, TONES, GONE, BROKEN, SWAPPED, MODE_, LIVE_, RELOAD, COUNTS };
    start();
    pick(1);
    expect(0, "* Off (no RECIPES.TXT)");
    put_file("RECIPES.TXT", "[a]\nshadow=9\n");
    pick(1);
    expect(0, "* Off (list line 2)");
    assert(shown_rows == 2);
    put_file("RECIPES.TXT", list);
    put_cube("ONE.CUBE", 17, 0.8);
    put_cube("TWO.CUBE", 33, 0.5);
    put_file("BAD.CUBE", "LUT_3D_SIZE 2\n0 0 0\nx\n");
    pick(1);
    assert(shown_rows == 12 && !lut_bound && !commits);
    expect(MODE_, "  Mode: exact");
    expect(LIVE_, "  Live view: off");
    expect(0, "* Off");
    expect(BOTH, "  Both");
    expect(RELOAD, "  Reload list");
    expect(COUNTS, "  Status");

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
    expect(COUNTS + 1, "  No photo yet");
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
    assert(opens == 1 && commits == 5 && !view_asks);

    /* Live view: asked for on its own, and again after each recipe. */
    pick(LIVE_);
    expect(LIVE_, "  Live view: on");
    expect(ONE_, "* One");
    assert(view.on && view_asks == 17 && selected == ONE_ && commits == 5);
    pick(TONES);
    assert(view.on && view_asks == 34);
    pick(COUNTS);
    assert(view.on && view_asks == 34);
    pick(LIVE_);
    expect(LIVE_, "  Live view: off");
    assert(!view.on && view_asks == 35 && lut_bound);
    pick(ONE_);
    assert(!view.on && view_asks == 35);
    /* without a recipe it is only remembered */
    pick(0);
    pick(LIVE_);
    expect(LIVE_, "  Live view: on");
    expect(0, "* Off");
    assert(view_asks == 35 && !lut_bound);
    pick(ONE_);
    assert(view.on && view_asks == 52);
    /* What goes wrong there does not touch the recipe, and the next choice tries again. */
    static const struct { uint32_t result; const char *text; } blind[] = {
        {FX_BUDGET, "  Live view: no memory"}, {FX_STATE, "  Live view: not here"}, {FX_ARGUMENT, "  Live view: not here"},
        {FX_BUSY, "  Live view: busy"}, {FX_BOUNDS, "  Live view: failed"}};
    for (unsigned i = 0; i < sizeof(blind) / sizeof(*blind); ++i) {
        pick(TONES);
        fail(OP_LIVE, blind[i].result, TRIES + 3);
        pick(ONE_);
        expect(LIVE_, blind[i].text);
        expect(0, "  Off");
        expect(ONE_, "* One");
        check_table(&one, 0, 0);
        fail(0, 0, 0);
        pick(LIVE_);
        expect(LIVE_, "  Live view: on");
        assert(view.on);
    }
    fail(OP_LIVE, FX_BUSY, 60);
    pick(TONES);
    expect(LIVE_, "  Live view: on");
    assert(view.on && !fail_times);
    fail(OP_LIVE, FX_STALE, 1);                 /* the main switch in between: all of it again */
    pick(ONE_);
    expect(ONE_, "* One");
    assert(view.on);
    /* the camera had no time for it */
    rest(20000);
    expect(LIVE_, "  Live view: on");
    view_gone = 1;
    held = view.on = view.built = 0;
    rest(1100);                                 /* nobody has to press anything */
    expect(LIVE_, "  Live view: too slow");
    expect(ONE_, "* One");
    assert(!view.on && !held && !s.held);
    pick(LIVE_);
    expect(LIVE_, "  Live view: on");
    assert(view.on);
    /* the camera took it for the memory of a new table, which then did not come: it is made again */
    held = view.on = view.built = 0;
    rest(1100);
    expect(LIVE_, "  Live view: on");
    assert(view.on && held);
    /* the switch is used while a recipe is loading, which then fails or not: the list tells the truth, no memory is kept */
    for (int on = 0; on < 2; ++on) for (int fails = 0; fails < 2; ++fails) {
        if (s.live == (uint32_t)on) pick(LIVE_);
        pick(TONES);
        assert(view.on == (uint32_t)!on && held == (uint32_t)!on);
        s.cube[0].grid = s.cube[1].grid = 0;
        press(BOTH);
        while (s.phase != CHUNK) assert(!step());
        press(LIVE_);
        while (event_count || s.looking) assert(!step());
        assert(s.live == (uint32_t)on && s.job == RECIPE);
        waiting = 0;
        if (fails) fail(OP_CHUNK, FX_BOUNDS, 1);
        assert(!run());
        expect(LIVE_, on ? "  Live view: on" : "  Live view: off");
        expect(fails ? TONES : BOTH, fails ? "* Tones" : "* Both");
        assert(view.on == (uint32_t)on && held == (uint32_t)on);
    }
    /* the camera is busy for long when it is switched off: later, and the menu works meanwhile */
    fail(OP_LIVE, FX_BUSY, TRIES + 5);
    pick(LIVE_);
    expect(LIVE_, "  Live view: ending");
    assert(view.on && held);
    pick(COUNTS);
    rest(8000);
    expect(LIVE_, "  Live view: off");
    assert(!view.on && !held && !fail_times);
    /* the same in the middle of the preparation */
    press(LIVE_);
    while (!held) assert(!step());
    waiting = 0;
    fail(OP_LIVE, FX_BUSY, TRIES + 3);
    assert(!run());
    expect(LIVE_, "  Live view: busy");
    fail(0, 0, 0);
    assert(!view.on && held);
    rest(1100);
    expect(LIVE_, "  Live view: busy");
    assert(!view.on && !held);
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
    fail(OP_LIVE, FX_ARGUMENT, 99);
    pick(LIVE_);
    expect(LIVE_, "  Live view: not here");
    rest(5000);
    assert(fail_times == 98);
    fail(0, 0, 0);
    /* the main switch, noticed while asking for live view */
    pick(LIVE_);
    fail(OP_LIVE, FX_STALE, 1);
    rest(1100);
    expect(0, "* Off (switched off)");
    assert(!lut_bound);
    pick(ONE_);
    assert(view.on);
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
        {OP_BEGIN, FX_BUDGET, "  Off (no memory)"}, {OP_BEGIN, FX_STATE, "  Off (not installed)"},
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
    pick(COUNTS);
    expect(COUNTS, "  Done 1234, skipped 5");
    expect(COUNTS + 1, "  5568x3712 850ms");
    cam.skip = COLOR_LUT_SKIP_FORMAT;
    cam.last_format = 3 | 2u << 16;
    pick(COUNTS + 1);
    expect(COUNTS + 1, "  format 3/2");
    cam.skip = COLOR_LUT_SKIP_SIZE;
    cam.applied = cam.skipped = 4000000000u;
    pick(COUNTS);
    expect(COUNTS + 1, "  size 5568x3712");
    assert(lut_bound);
    pick(0);
    expect(0, "* Off");
    assert(!lut_bound && !use_bytes && !selected);
    pick(COUNTS);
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
    pick(COUNTS);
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
    pick(COUNTS);
    expect(COUNTS, "  Low memory, done 1234");
    pick(0);
    expect(COUNTS, "  Done 1234, skipped 5");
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
        static const uint32_t rows_[] = {0, ONE_, BOTH, COUNTS, RELOAD, LIVE_};
        press(rows_[what]);
        const unsigned from = steps;
        if (!what) {
            while (lut_bound) assert(!step());
            assert(steps - from < 90);          /* 0.45 s */
            if (before_end && at < 1000) assert(commits == had);
        }
        assert(!run() && !files_bound && open_file < 0);
        if (what == 0 || what == 4) { expect(0, "* Off"); expect(BOTH, "  Both"); assert(!lut_bound && !selected); }
        if (what == 1) { expect(ONE_, "* One"); expect(BOTH, "  Both"); check_table(&one, 0, 0); assert(selected == ONE_); }
        if (what == 2 || what == 3 || what == 5) { expect(BOTH, "* Both"); check_table(&one, &two, 0); assert(selected == BOTH); }
        if (what == 3 || what == 5) assert(commits == had + 1 && opens == 2);
        if (what == 5) { expect(LIVE_, "  Live view: on"); assert(view.on); pick(LIVE_); }
        expect(LIVE_, "  Live view: off");
        if (what == 2) assert(opens == 2);
    }

    /* a choice on the old list while the new one is read, or while that fails */
    pick(ONE_);
    for (int broken = 0; broken < 2; ++broken) {
        const uint32_t had = commits;
        if (broken) put_file("RECIPES.TXT", "x\n");
        press(RELOAD);
        while (!files_bound) assert(!step());
        press(ONE_);
        assert(!run() && commits == had && !lut_bound && !selected);
        expect(0, broken ? "* Off (list line 1)" : "* Off");
        assert(shown_rows == (broken ? 2 : 12));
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
    assert(shown_rows == 7 && !lut_bound && !use_bytes);
    pick(1);
    assert(use_bytes == 9 * 9 * 9 * 6 && swap == COLOR_LUT_SWAP_CHROMA && view.on);
    expect(3, "  Live view: on");
    char many[1200] = "";
    for (int i = 0; i < RECIPE_MAX; ++i) snprintf(many + strlen(many), 40, "[R%d]\nshadow=1\n", i);
    put_file("RECIPES.TXT", many);
    pick(4);
    assert(shown_rows == RECIPE_MAX + 6);
    expect(RECIPE_MAX + 2, "  Live view: on");
    expect(RECIPE_MAX, "  R31");
    pick(RECIPE_MAX);
    expect(RECIPE_MAX, "* R31");

    /* STOP at any moment closes everything the module knows of. The answer to an open may be lost, the Port takes that back */
    put_file("RECIPES.TXT", list);
    for (unsigned at = 0; at < 1500; at += at < 60 ? 1 : 37) {
        start();
        press(1);
        assert(!run());
        press(BOTH);
        for (unsigned i = 0; i < at; ++i) assert(!step());
        const int opening = Q.arg[0] == FX_BIND_OPEN;
        api.event = FX_EVENT_STOP;
        if (at & 1) ex.reply.sequence = 0;      /* the last answer got lost */
        int rc = 0;
        for (int i = 0; i < 5 && !rc; ++i) rc = step();
        assert(rc == -1 && !menu_bound && lut_bound + (uint32_t)files_bound <= (uint32_t)opening);
    }

    start();
    fail(OP_LIST, FX_STALE, 1);
    press(1);
    assert(run() == 5);                         /* no menu: leave, the Port cleans up */
    start();
    api.generation = 9;
    assert(fenestra_module_entry(&api.base) == 3);
    assert(fenestra_module_entry(0) == 1);
    fast_mode();
    printf("%u requests\n", steps);
    return 0;
}
#endif
