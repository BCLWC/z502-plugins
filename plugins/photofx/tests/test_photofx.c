/* Exercise PhotoFX v0.3.0 cursor retention, debounced CFG auto-save, boot auto-restore,
 * 32-row Y-only fast path for Zf film grain, 16-row Y+C path for Mist/Date, RTC time,
 * Pass1/Pass2, retries, errors, and stop. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../module.c"

#define MENU_H UINT64_C(0x100000001)
#define CARD_H UINT64_C(0x200000002)
#define PHOTO_H UINT64_C(0x300000003)
#define FILE_H UINT64_C(0x400000004)
#define MENU_OP(op) ((FX_Z63_MENU2_VERSION << 8) | (op))
#define GET(type, name) type name; assert(q->bytes == sizeof name); memcpy(&name, q->data, sizeof name)
enum { ROW = 33u };
static FxServiceExchange ex;
static FxServiceModule api;
static FxServiceRequest *const q = &ex.request;
static FxServiceReply *const r = &ex.reply;
static uint8_t record[Z502_CFG_BYTES + 1u];
static uint32_t serial;

static void step(void) {
    assert(!fenestra_module_entry(&api.base));
    assert(q->generation == api.generation && q->sequence == ++serial);
    *r = (FxServiceReply){.sequence = serial, .result = FX_OK};
}

static void expect(uint64_t h, uint32_t op) {
    step();
    assert(q->operation == FX_S_PLATFORM && q->arg[0] == FX_BIND_CALL);
    assert(q->arg[1] == h && q->arg[2] == op && q->arg[3] == 0);
}

static void bind_to(const char *name, uint64_t h) {
    step();
    assert(q->operation == FX_S_PLATFORM && q->arg[0] == FX_BIND_OPEN);
    assert(q->arg[1] == 1u && !q->arg[2] && !q->arg[3]);
    assert(q->bytes == 64u && !strcmp((const char *)q->data, name));
    r->value[0] = h;
}

static void close_binding(uint64_t h) {
    step();
    assert(q->operation == FX_S_PLATFORM && q->arg[0] == FX_BIND_CLOSE);
    assert(q->arg[1] == h && !q->bytes);
}

static void show(uint32_t selected) {
    expect(MENU_H, MENU_OP(FX_Z63_MENU2_LIST_SET));
    GET(FxZ63Menu2ListChunk, l);
    assert(l.handle == ROW && l.count == CHOICES && l.total == CHOICES && !l.offset);
    assert(l.selected == selected);
    for (uint32_t i = 0; i < l.count; ++i)
        assert(l.labels[i][0] && !l.labels[i][FX_Z63_MENU2_LIST_LABEL_UTF16 - 1u]);
}

static void event(uint32_t choice) {
    expect(MENU_H, MENU_OP(FX_Z63_MENU2_EVENT));
    GET(FxZ63MenuHandle, h);
    assert(h.handle == ROW && !h.reserved);
    FxZ63Menu2Event e = {.handle = ROW, .event = 1u, .value = choice};
    memcpy(r->data, &e, sizeof e);
    r->bytes = sizeof e;
}

static void poll_empty(void) {
    expect(MENU_H, MENU_OP(FX_Z63_MENU2_EVENT));
    GET(FxZ63MenuHandle, h);
    assert(h.handle == ROW && !h.reserved);
    r->result = FX_EMPTY;
}

static void empty_take(void) {
    expect(PHOTO_H, FX_PHOTO_TAKE);
    assert(!q->bytes);
    r->result = FX_EMPTY;
}

static void open_cfg(int saving) {
    bind_to(Z502_CFG_BINDING, CARD_H);
    expect(CARD_H, FX_FILE_OPEN);
    GET(FxFileRequest, f);
    assert(f.mode == (saving ? FX_FILE_WRITE_TRUNCATE : FX_FILE_READ_ONLY));
    assert(!strcmp((const char *)f.name, CFG_NAME));
    r->value[0] = FILE_H;
}

static void close_cfg(uint32_t result) {
    expect(CARD_H, FX_FILE_CLOSE);
    GET(FxFileRequest, f);
    assert(f.handle == FILE_H);
    r->result = result;
    close_binding(CARD_H);
}

static void register_photo(uint32_t limit) {
    bind_to(FX_PHOTO_FINISH_BINDING, PHOTO_H);
    expect(PHOTO_H, FX_PHOTO_REGISTER);
    GET(FxPhotoRegister, reg);
    assert(reg.order == FX_PHOTO_ORDER_FILM && reg.limit_ms == LEASE_MS);
    assert(!reg.reserved[0] && !reg.reserved[1]);
    r->value[0] = limit;
}

static void save(uint32_t w0, uint32_t written, uint32_t close_result) {
    open_cfg(1);
    expect(CARD_H, FX_FILE_WRITE);
    GET(Z502CfgWrite, w);
    uint32_t words[3];
    assert(w.req.handle == FILE_H && w.req.bytes == Z502_CFG_BYTES);
    assert(z502_cfg_decode(w.record, w.req.bytes, CFG_NAME, words));
    assert(words[0] == w0 && words[1] == 0u && words[2] == PFX_CFG_V3_TAG);
    memcpy(record, w.record, sizeof w.record);
    r->value[0] = written;
    close_cfg(close_result);
}

static void drain_debounce(int armed) {
    for (uint32_t i = 0u; i <= SAVE_DEBOUNCE_TICKS; ++i) {
        if (armed) empty_take();
        poll_empty();
    }
}

static void boot_raw(uint32_t n, uint32_t result) {
    memset(&s, 0, sizeof s);
    memset(&ex, 0, sizeof ex);
    serial = 0u;
    api = (FxServiceModule){.base = {.abi = FX_ABI, .bytes = sizeof api},
        .service_abi = FX_SERVICE_ABI, .owner = 77u, .generation = 2u,
        .event = FX_EVENT_TICK, .exchange = &ex};
    bind_to(FX_Z63_MENU_BINDING, MENU_H);
    expect(MENU_H, MENU_OP(FX_Z63_MENU2_REGISTER));
    GET(FxZ63Menu2Row, m);
    assert(m.place == FX_Z63_MENU_PLACE_CAT_PHOTO && m.control == FX_Z63_MENU2_CONTROL_LIST);
    assert(m.size == sizeof m && m.version == FX_Z63_MENU2_VERSION && m.enabled && m.visible);
    r->value[0] = ROW;
    show(OFF);
    bind_to(Z502_CFG_BINDING, CARD_H);
    expect(CARD_H, FX_FILE_OPEN);
    GET(FxFileRequest, f_open);
    assert(f_open.mode == FX_FILE_READ_ONLY && !strcmp((const char *)f_open.name, CFG_NAME));
    if (n) {
        r->value[0] = FILE_H;
        expect(CARD_H, FX_FILE_READ);
        GET(FxFileRequest, f);
        assert(f.handle == FILE_H && f.bytes == sizeof record);
        r->bytes = n;
        memcpy(r->data, record, n);
        close_cfg(result);
    } else {
        r->result = FX_EMPTY;
        close_binding(CARD_H);
    }
}

static void boot_off(uint32_t n, uint32_t result) {
    boot_raw(n, result);
    show(OFF);
    assert(!s.photo && !s.card && !s.file && !any_enabled(s.active));
    assert(s.active.grain_size == PFX_GRAIN_MEDIUM);
}

static void boot_armed(uint32_t w0, uint32_t expected_row) {
    z502_cfg_encode(record, CFG_NAME, w0, 0u, PFX_CFG_V3_TAG);
    boot_raw(32, FX_OK);
    register_photo(LEASE_MS);
    show(expected_row);
    assert(s.photo == PHOTO_H && packed0(s.active) == w0);
}

static void off_now(void) {
    event(OFF);
    expect(PHOTO_H, FX_PHOTO_UNREGISTER);
    assert(!q->bytes);
    close_binding(PHOTO_H);
    save(packed0(default_settings()), 32, FX_OK);
    show(OFF);
    assert(!s.photo && !any_enabled(s.active));
}

static void test_config_and_ux(void) {
    /* Invalid CFG & legacy v0.2.0 CFG (w2 == 0) stay safely OFF with Medium grain default */
    z502_cfg_encode(record, CFG_NAME, 0x01010103u, 0u, 0u); /* old v0.2.0 tag */
    boot_off(32, FX_OK);
    z502_cfg_encode(record, CFG_NAME, 0x01010103u, 0u, PFX_CFG_V3_TAG);
    boot_off(31, FX_OK);
    boot_off(33, FX_OK);
    boot_off(32, FX_STATE);
    record[29] ^= 1;
    boot_off(32, FX_OK);
    z502_cfg_encode(record, "OTHER.CFG", 1u, 0u, PFX_CFG_V3_TAG);
    boot_off(32, FX_OK);
    z502_cfg_encode(record, CFG_NAME, 1u, 1u, PFX_CFG_V3_TAG);
    boot_off(32, FX_OK);
    const uint32_t bad0[] = {7u, 3u << 8, 5u << 16, 5u << 24};
    for (size_t i = 0u; i < sizeof bad0 / sizeof bad0[0]; ++i) {
        z502_cfg_encode(record, CFG_NAME, bad0[i], 0u, PFX_CFG_V3_TAG);
        boot_off(32, FX_OK);
    }

    /* Boot with no CFG -> rapid clicks on GRAIN_LEVEL stay on GRAIN_LEVEL with 0 SD writes until idle */
    boot_off(0, FX_OK);
    event(GRAIN_LEVEL); /* 0 -> 1: arms Slot 11 immediately, does NOT jump cursor */
    register_photo(LEASE_MS);
    show(GRAIN_LEVEL);
    assert(s.active.grain_level == 1u && s.save_pending);

    empty_take(); event(GRAIN_LEVEL); show(GRAIN_LEVEL); /* 1 -> 2 */
    empty_take(); event(GRAIN_LEVEL); show(GRAIN_LEVEL); /* 2 -> 3 */
    empty_take(); event(GRAIN_SIZE);  show(GRAIN_SIZE);  /* Medium(1) -> Large(2), cursor stays on GRAIN_SIZE */
    assert(s.active.grain_level == 3u && s.active.grain_size == PFX_GRAIN_LARGE);

    /* After SAVE_DEBOUNCE_TICKS empty polls, ONE single atomic SD card write occurs! */
    const uint32_t expected_w0 = 3u | (PFX_GRAIN_LARGE << 8);
    drain_debounce(1);
    save(expected_w0, 32, FX_OK);
    show(GRAIN_SIZE);
    assert(s.saved0 == expected_w0 && !s.save_pending);

    /* Save failure sets UNSAVED note without disarming */
    empty_take(); event(MIST); show(MIST); /* 0 -> Black Soft */
    drain_debounce(1);
    save(expected_w0 | (PFX_MIST_BLACK_SOFT << 16), 31, FX_OK);
    show(MIST);
    assert(s.note == UNSAVED && s.photo == PHOTO_H);

    /* Clicking OFF unregisters and saves clean defaults immediately */
    empty_take(); off_now();

    /* Boot auto-restores saved v0.3.0 CFG and puts cursor on active row */
    boot_armed(3u | (PFX_GRAIN_SMALL << 8) | (PFX_MIST_HDF_SOFT << 16) | (PFX_DATE_YYMMDD << 24),
               GRAIN_LEVEL);
    assert(s.active.grain_level == 3u && s.active.grain_size == PFX_GRAIN_SMALL &&
           s.active.mist == PFX_MIST_HDF_SOFT && s.active.date == PFX_DATE_YYMMDD);
    empty_take(); off_now();

    /* Cycling last remaining effect back to 0 disarms immediately and debounces save */
    boot_armed((PFX_GRAIN_MEDIUM << 8) | (PFX_DATE_DATETIME << 24), DATE);
    empty_take();
    event(DATE); /* 4 -> 0 */
    expect(PHOTO_H, FX_PHOTO_UNREGISTER);
    close_binding(PHOTO_H);
    show(DATE);
    assert(!s.photo && !any_enabled(s.active) && s.save_pending);
    drain_debounce(0);
    save(packed0(default_settings()), 31, FX_OK); /* failed save while OFF shows 已关闭 未保存 */
    expect(MENU_H, MENU_OP(FX_Z63_MENU2_LIST_SET));
    {
        GET(FxZ63Menu2ListChunk, l);
        assert(l.selected == DATE && s.note == UNSAVED);
        /* Verify status starts with "  状态  已关闭 未保存" (not "已开启") */
        assert(l.labels[STATUS][6] == u'已' && l.labels[STATUS][7] == u'关' && l.labels[STATUS][8] == u'闭');
    }

    /* Turning on then cycling back to already-saved default clears save_pending (0 SD writes) */
    boot_off(0, FX_OK);
    event(DATE); register_photo(LEASE_MS); show(DATE);
    assert(s.save_pending);
    empty_take(); event(DATE); show(DATE); /* 2 */
    empty_take(); event(DATE); show(DATE); /* 3 */
    empty_take(); event(DATE); show(DATE); /* 4 */
    empty_take(); event(DATE); /* 4 -> 0 (matches saved0!) */
    expect(PHOTO_H, FX_PHOTO_UNREGISTER);
    close_binding(PHOTO_H);
    show(DATE);
    assert(!s.photo && !s.save_pending);
}

static FxPhotoPicture photo_dim(uint32_t w, uint32_t h) {
    return (FxPhotoPicture){.sequence = 55u, .lease = 9u, .width = w, .height = h};
}

static void offer(FxPhotoPicture p) {
    expect(PHOTO_H, FX_PHOTO_TAKE);
    memcpy(r->data, &p, sizeof p);
    r->bytes = sizeof p;
}

static void answer_time(uint32_t result, FxPhotoTime t) {
    expect(PHOTO_H, FX_PHOTO_TIME);
    assert(!q->bytes);
    r->result = result;
    if (result == FX_OK) {
        memcpy(r->data, &t, sizeof t);
        r->bytes = sizeof t;
    }
}

static void pass1_read(uint32_t first, uint32_t count, uint32_t every, uint32_t w) {
    expect(PHOTO_H, FX_PHOTO_READ);
    GET(FxPhotoRows, f);
    assert(f.lease == 9u && f.first == first && f.rows == count && f.every == every);
    assert(f.stride == w && !f.reserved && f.y == (uintptr_t)strip_y() && f.c == 0u);
    memset(strip_y(), 200, count * f.stride);
}

static void rows_c(uint32_t op, uint32_t first, uint32_t count, uint32_t w, int want_c) {
    expect(PHOTO_H, op);
    GET(FxPhotoRows, f);
    assert(f.lease == 9u && f.first == first && f.rows == count && f.every == 1u);
    assert(f.stride == w && !f.reserved && f.y == (uintptr_t)strip_y());
    assert(f.c == (want_c ? (uintptr_t)strip_c() : 0u));
    if (op == FX_PHOTO_READ) {
        memset(strip_y(), 150, count * f.stride);
        if (want_c) memset(strip_c(), 73, count * f.stride);
    }
}

static void done(uint32_t changed) {
    expect(PHOTO_H, FX_PHOTO_DONE);
    GET(FxPhotoDone, d);
    assert(d.lease == 9u && d.changed == changed);
}

static void apply_fx(uint32_t expected_flags, uint32_t result) {
    expect(PHOTO_H, FX_PHOTO_APPLY_FX);
    GET(FxPhotoFxApply, fx);
    assert(fx.lease == 9u && fx.flags == expected_flags && !fx.reserved0);
    if (expected_flags & FX_PHOTO_FX_GRAIN) assert(fx.grain_tile == (uintptr_t)s.dsp.grain_tile);
    if (expected_flags & FX_PHOTO_FX_MIST) assert(fx.mist_core == (uintptr_t)s.dsp.core);
    if (expected_flags & FX_PHOTO_FX_STAMP) {
        assert(fx.date_mask == (uintptr_t)s.dsp.u.date.mask);
        assert(fx.date_glow == (uintptr_t)s.dsp.u.date.glow);
    }
    r->result = result;
}

static void test_picture_and_status(void) {
    /* Mist + Grain (no date) -> Pass 1 in 8-row chunks, then 1x FX_PHOTO_APPLY_FX fast path! */
    uint32_t w0_mg = PFX_GRAIN_L3 | (PFX_GRAIN_MEDIUM << 8) | (PFX_MIST_HDF_STRONG << 16);
    boot_armed(w0_mg, GRAIN_LEVEL);
    offer(photo_dim(64u, 35u));
    /* width=64 -> cell=4, pass1_first=2, pass1_step=4 -> rows {2,6,10,14,18,22,26,30,34} = 8 + 1 samples */
    pass1_read(2, 8, 4, 64u);
    pass1_read(34, 1, 4, 64u);
    apply_fx(FX_PHOTO_FX_GRAIN | FX_PHOTO_FX_MIST, FX_BUSY);
    apply_fx(FX_PHOTO_FX_GRAIN | FX_PHOTO_FX_MIST, FX_OK);
    done(1);
    show(GRAIN_LEVEL);
    assert(s.done_count == 1u && s.last_refused == 0u && !s.no_apply_fx);

    /* Preview frame (step=3, e.g. 1620x1080 MPF preview) applies FX without double-counting done_count,
     * and chains directly from DONE to TAKE. */
    FxPhotoPicture prev = photo_dim(64u, 35u);
    prev.step = 3u;
    offer(prev);
    pass1_read(2, 8, 4, 64u);
    pass1_read(34, 1, 4, 64u);
    apply_fx(FX_PHOTO_FX_GRAIN | FX_PHOTO_FX_MIST, FX_OK);
    done(1);

    /* Next op after preview DONE is immediately TAKE (no LIST/POLL), and done_count stays 1 */
    offer((FxPhotoPicture){.refused = FX_PHOTO_BURST});
    assert(s.done_count == 1u);
    show(GRAIN_LEVEL);
    assert(s.skip_count == 1u && s.last_refused == FX_PHOTO_BURST);
    empty_take(); off_now();

    /* Date stamp on 192x128: older Port returning FX_ARGUMENT for APPLY_FX falls back to 8-row Y-only / 4-row Y+C! */
    boot_armed((PFX_GRAIN_MEDIUM << 8) | (PFX_DATE_YYMMDD << 24), DATE);
    offer(photo_dim(192u, 128u));
    answer_time(FX_OK, (FxPhotoTime){.year = 2026, .month = 12, .day = 29, .hour = 22, .minute = 35, .valid = 1});
    apply_fx(FX_PHOTO_FX_STAMP, FX_ARGUMENT);
    rows_c(FX_PHOTO_READ, 0, 8, 192u, 0); /* consumes FX_ARGUMENT -> sets no_apply_fx & falls back */
    assert(s.no_apply_fx == 1u);
    assert(s.dsp.stamp_on && s.dsp.stamp_y0 > 64u && s.dsp.stamp_y1 < 128u);
    rows_c(FX_PHOTO_WRITE, 0, 8, 192u, 0);
    uint32_t seen_y_only = 1u, seen_yc = 0u;
    for (uint32_t f = 8u; f < 128u; ) {
        int need_c = 0;
        uint32_t cnt = pfx_strip_rows(&s.dsp, f, &need_c);
        rows_c(FX_PHOTO_READ, f, cnt, 192u, need_c);
        rows_c(FX_PHOTO_WRITE, f, cnt, 192u, need_c);
        if (need_c) ++seen_yc; else ++seen_y_only;
        f += cnt;
    }
    assert(seen_y_only >= 8u && seen_yc >= 1u);
    done(1);
    show(DATE);
    empty_take(); off_now();

    /* Older Port returning FX_ARGUMENT for FX_PHOTO_TIME skips date gracefully:
     * zero READ/WRITE/APPLY_FX calls, DONE(changed=0), done_count unchanged! */
    boot_armed((PFX_GRAIN_MEDIUM << 8) | (PFX_DATE_YYMMDD << 24), DATE);
    offer(photo_dim(64u, 35u));
    answer_time(FX_ARGUMENT, (FxPhotoTime){0});
    done(0);
    assert(s.done_count == 0u);
    off_now();
    /* Explicit OFF triggers FX_Z63_MENU2_UNLOAD_SELF on next idle POLL (0 B RAM);
     * old Ports returning FX_CAPABILITY/FX_ARGUMENT stay gracefully in POLL. */
    poll_empty();
    expect(MENU_H, MENU_OP(FX_Z63_MENU2_UNLOAD_SELF));
    assert(q->bytes == 0u);
    r->result = FX_CAPABILITY;
    poll_empty();
    /* Booting into default-OFF must NEVER self-unload automatically. */
    boot_off(0, FX_OK);
    poll_empty();
    poll_empty();
}

static void test_error_paths(void) {
    boot_armed(PFX_GRAIN_L2 | (PFX_GRAIN_MEDIUM << 8), GRAIN_LEVEL);
    offer(photo_dim(64u, 35u));
    apply_fx(FX_PHOTO_FX_GRAIN, FX_STALE);
    expect(PHOTO_H, FX_PHOTO_UNREGISTER);
    close_binding(PHOTO_H);
    show(GRAIN_LEVEL);
    assert(s.note == INTERRUPTED && !s.photo);

    /* Pressing STATUS retries binding when interrupted with active preset */
    event(STATUS);
    register_photo(LEASE_MS);
    show(STATUS);
    assert(s.photo == PHOTO_H && s.note == NONE);

    /* Stop event cleans up cleanly */
    offer(photo_dim(64u, 35u));
    expect(PHOTO_H, FX_PHOTO_APPLY_FX);
    api.event = FX_EVENT_STOP;
    expect(PHOTO_H, FX_PHOTO_UNREGISTER);
    close_binding(PHOTO_H);
    close_binding(MENU_H);
    step(); assert(q->operation == FX_S_EVENT);
}

int main(void) {
    test_config_and_ux();
    test_picture_and_status();
    test_error_paths();
    printf("PhotoFX v0.4.0 host: cursor retention, debounced save, APPLY_FX fast path + 8-row fallback, stamp-only C, RTC OK; state %zu B\n", sizeof s);
    return 0;
}
