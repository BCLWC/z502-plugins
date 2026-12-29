/* Exercise PhotoFX v0.2.0 instant-apply, auto-save, boot auto-restore, live status,
 * B&W grain C-plane skip, RTC time, Pass1/Pass2, retries, errors, and stop. */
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

static void show(uint32_t on) {
    expect(MENU_H, MENU_OP(FX_Z63_MENU2_LIST_SET));
    GET(FxZ63Menu2ListChunk, l);
    assert(l.handle == ROW && l.count == CHOICES && l.total == CHOICES && !l.offset);
    assert(l.selected == on);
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

static void save(uint32_t w0, uint32_t w1, uint32_t written, uint32_t close_result) {
    open_cfg(1);
    expect(CARD_H, FX_FILE_WRITE);
    GET(Z502CfgWrite, w);
    uint32_t words[3];
    assert(w.req.handle == FILE_H && w.req.bytes == Z502_CFG_BYTES);
    assert(z502_cfg_decode(w.record, w.req.bytes, CFG_NAME, words));
    assert(words[0] == w0 && words[1] == w1 && !words[2]);
    memcpy(record, w.record, sizeof w.record);
    r->value[0] = written;
    close_cfg(close_result);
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
}

static void boot_armed(uint32_t w0, uint32_t w1) {
    z502_cfg_encode(record, CFG_NAME, w0, w1, 0u);
    boot_raw(32, FX_OK);
    /* Non-zero CFG auto-registers Slot 11 immediately on boot! */
    register_photo(LEASE_MS);
    show(MIST);
    assert(s.photo == PHOTO_H && packed0(s.active) == w0 && packed1(s.active) == w1);
}

static void empty(void) {
    expect(PHOTO_H, FX_PHOTO_TAKE);
    assert(!q->bytes);
    r->result = FX_EMPTY;
}

static void off_now(uint32_t w0, uint32_t w1) {
    event(OFF);
    expect(PHOTO_H, FX_PHOTO_UNREGISTER);
    assert(!q->bytes);
    close_binding(PHOTO_H);
    save(w0, w1, 32, FX_OK);
    show(OFF);
    assert(!s.photo && !any_enabled(s.active));
}

static void test_config_and_ux(void) {
    /* Invalid CFG stays OFF */
    z502_cfg_encode(record, CFG_NAME, 0x03020203u, 0x00000404u, 0u);
    boot_off(31, FX_OK);
    boot_off(33, FX_OK);
    boot_off(32, FX_STATE);
    record[29] ^= 1;
    boot_off(32, FX_OK);
    z502_cfg_encode(record, "OTHER.CFG", 1u, 0u, 0u);
    boot_off(32, FX_OK);
    z502_cfg_encode(record, CFG_NAME, 1u, 0u, 1u);
    boot_off(32, FX_OK);
    const uint32_t bad0[] = {7u, 10u << 8, 3u << 16, 4u << 24};
    for (size_t i = 0u; i < sizeof bad0 / sizeof bad0[0]; ++i) {
        z502_cfg_encode(record, CFG_NAME, bad0[i], 0u, 0u);
        boot_off(32, FX_OK);
    }
    const uint32_t bad1[] = {5u, 5u << 8, 1u << 16};
    for (size_t i = 0u; i < sizeof bad1 / sizeof bad1[0]; ++i) {
        z502_cfg_encode(record, CFG_NAME, 0u, bad1[i], 0u);
        boot_off(32, FX_OK);
    }

    /* Boot with no CFG -> click MIST -> auto-registers + auto-saves immediately */
    boot_off(0, FX_OK);
    event(MIST);
    register_photo(LEASE_MS);
    save(0x00000100u, 0u, 32, FX_OK);
    show(MIST);
    assert(s.active.mist == 1u && s.saved0 == 0x00000100u);

    /* Click LEAK while armed -> saves immediately */
    empty(); event(LEAK); save(0x00000100u, 0x00000001u, 32, FX_OK); show(MIST);
    assert(s.active.leak == 1u && s.saved1 == 1u);

    /* Save failure sets UNSAVED note without disarming */
    empty(); event(LEAK); save(0x00000100u, 0x00000002u, 31, FX_OK); show(MIST);
    assert(!s.saved0 && !s.saved1 && s.note == UNSAVED && s.photo == PHOTO_H);

    /* Clicking OFF unregisters and saves zeros (clears stale on-card CFG after prior write failure) */
    empty(); off_now(0u, 0u);

    /* Backwards-compatible v0.1.0 CFG auto-restores on boot */
    boot_armed(0x02010203u, 0u);
    assert(s.active.grain == 3u && s.active.mist == 2u && s.active.vignette == 1u &&
           s.active.border == 2u && s.active.leak == 0u && s.active.date == 0u);

    /* Cycling last remaining effect back to 0 automatically unregisters & saves */
    boot_armed(0x00000000u, 0x00000400u); /* date = 4 */
    empty();
    event(DATE); /* 4 -> 0 */
    expect(PHOTO_H, FX_PHOTO_UNREGISTER);
    close_binding(PHOTO_H);
    save(0u, 0u, 32, FX_OK);
    show(OFF);
    assert(!s.photo && !any_enabled(s.active));
}

static FxPhotoPicture photo(void) {
    return (FxPhotoPicture){.sequence = 55u, .lease = 9u, .width = 64u, .height = 19u};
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

static void pass1_read(uint32_t first, uint32_t count, uint32_t every) {
    expect(PHOTO_H, FX_PHOTO_READ);
    GET(FxPhotoRows, f);
    assert(f.lease == 9u && f.first == first && f.rows == count && f.every == every);
    assert(f.stride == 64u && !f.reserved && f.y == (uintptr_t)s.y && f.c == 0u);
    memset(s.y, 160, count * f.stride);
}

static void rows_c(uint32_t op, uint32_t first, uint32_t count, int want_c) {
    expect(PHOTO_H, op);
    GET(FxPhotoRows, f);
    assert(f.lease == 9u && f.first == first && f.rows == count && f.every == 1u);
    assert(f.stride == 64u && !f.reserved && f.y == (uintptr_t)s.y);
    assert(f.c == (want_c ? (uintptr_t)s.c : 0u));
    if (op == FX_PHOTO_READ) {
        memset(s.y, 150, count * f.stride);
        if (want_c) memset(s.c, 73, count * f.stride);
    }
}

static void done(uint32_t changed) {
    expect(PHOTO_H, FX_PHOTO_DONE);
    GET(FxPhotoDone, d);
    assert(d.lease == 9u && d.changed == changed);
}

static void test_picture_and_status(void) {
    /* All 6 effects */
    boot_armed(0x02020903u, 0x00000404u);
    offer(photo());
    answer_time(FX_OK, (FxPhotoTime){.year = 2026, .month = 12, .day = 29, .hour = 22, .minute = 35, .valid = 1});
    pass1_read(0, 5, 4);
    rows_c(FX_PHOTO_READ, 0, 8, 1); r->result = FX_BUSY;
    rows_c(FX_PHOTO_READ, 0, 8, 1);
    rows_c(FX_PHOTO_WRITE, 0, 8, 1);
    assert(s.y[0] == 248u && s.c[0] == 128u);
    rows_c(FX_PHOTO_READ, 8, 8, 1);
    rows_c(FX_PHOTO_WRITE, 8, 8, 1);
    rows_c(FX_PHOTO_READ, 16, 3, 1);
    rows_c(FX_PHOTO_WRITE, 16, 3, 1);
    done(1);
    show(MIST); /* status row refreshes to show 完成 1 */
    assert(s.done_count == 1u && s.last_refused == 0u);

    /* Burst report updates skip_count and status row immediately */
    offer((FxPhotoPicture){.refused = FX_PHOTO_BURST});
    show(MIST);
    assert(s.skip_count == 1u && s.last_refused == FX_PHOTO_BURST);
    empty(); off_now(0u, 0u);

    /* B&W grain only skips C plane reads/writes completely (f.c == 0) */
    boot_armed(PFX_GRAIN_BW_MD, 0u);
    offer(photo());
    rows_c(FX_PHOTO_READ, 0, 8, 0);
    rows_c(FX_PHOTO_WRITE, 0, 8, 0);
    rows_c(FX_PHOTO_READ, 8, 8, 0);
    rows_c(FX_PHOTO_WRITE, 8, 8, 0);
    rows_c(FX_PHOTO_READ, 16, 3, 0);
    rows_c(FX_PHOTO_WRITE, 16, 3, 0);
    done(1); show(MIST);
    empty(); off_now(0u, 0u);

    /* Older Port returning FX_ARGUMENT for FX_PHOTO_TIME skips date gracefully (no date => no chroma needed!) */
    boot_armed(0x00000000u, 0x00000100u);
    offer(photo());
    answer_time(FX_ARGUMENT, (FxPhotoTime){0});
    rows_c(FX_PHOTO_READ, 0, 8, 0);
    rows_c(FX_PHOTO_WRITE, 0, 8, 0);
    rows_c(FX_PHOTO_READ, 8, 8, 0);
    rows_c(FX_PHOTO_WRITE, 8, 8, 0);
    rows_c(FX_PHOTO_READ, 16, 3, 0);
    rows_c(FX_PHOTO_WRITE, 16, 3, 0);
    done(1); show(MIST);
    empty(); off_now(0u, 0u);
}

static void test_error_paths(void) {
    boot_armed(1u, 0u);
    offer(photo());
    rows_c(FX_PHOTO_READ, 0, 8, 1); r->result = FX_STALE;
    expect(PHOTO_H, FX_PHOTO_UNREGISTER);
    close_binding(PHOTO_H);
    show(MIST);
    assert(s.note == INTERRUPTED && !s.photo);

    /* Pressing STATUS retries binding when interrupted with active preset */
    event(STATUS);
    register_photo(LEASE_MS);
    show(MIST);
    assert(s.photo == PHOTO_H && s.note == NONE);

    /* Stop event cleans up cleanly */
    offer(photo());
    rows_c(FX_PHOTO_READ, 0, 8, 1);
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
    printf("PhotoFX v0.2.0 host: instant-apply, auto-restore, status, C-skip, RTC, Pass1/2, stop OK; state %zu B\n", sizeof s);
    return 0;
}
