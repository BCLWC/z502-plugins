#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "../common/plugin.h"
#include "port_raw_precapture.h"

extern int fenestra_module_entry(const FxModuleServices *);

static FxServiceExchange ex;
static FxServiceModule api;
enum { MENU_TOKEN = 51, ROW = 23, SERVICE_TOKEN = 89 };
#define MENU_OP(op) ((FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_##op)
#define Q ex.request

static void response(FxResult result, uint64_t value, const void *data, uint32_t bytes) {
    ex.reply = (FxServiceReply){.sequence = Q.sequence, .result = result, .value = {value}, .bytes = bytes};
    if (data && bytes) memcpy(ex.reply.data, data, bytes);
}

static void step(void) {
    const uint32_t sequence = Q.sequence;
    assert(fenestra_module_entry(&api.base) == 0);
    assert(Q.sequence == sequence + 1u && Q.generation == api.generation);
}

static void expect(uint32_t operation, uint64_t token, uint32_t suboperation) {
    assert(Q.operation == FX_S_PLATFORM);
    assert(Q.arg[0] == operation && Q.arg[1] == token && Q.arg[2] == suboperation && !Q.arg[3]);
}

static void expect_open(uint64_t token, const char *name) {
    expect(FX_BIND_OPEN, token, 0u);
    assert(Q.bytes == 64u);
    const char *at = strchr(name, '\0') + 1;
    assert(!memcmp(Q.data, name, (size_t)(at - name)));
    for (const uint8_t *p = Q.data + (at - name); p < Q.data + 64u; ++p) assert(!*p);
}

static void expect_register(void) {
    expect(FX_BIND_CALL, MENU_TOKEN, MENU_OP(REGISTER));
    FxZ63Menu2Row row;
    assert(Q.bytes == sizeof(row));
    memcpy(&row, Q.data, sizeof(row));
    assert(row.size == sizeof(row) && row.version == 2u && !row.reserved);
    assert(row.place == FX_Z63_MENU_PLACE_CAT_PHOTO && row.control == FX_Z63_MENU2_CONTROL_LIST);
    assert(row.order == 20 && row.option_count == 0u && !row.value && row.visible && row.enabled);
    assert(!strcmp(row.id, "z502_precap"));
    assert(row.title_zh[0] == 'R' && row.title_en[0] == 'R' && row.help_en[0] == 'C');
}

static void expect_poll(void) {
    expect(FX_BIND_CALL, MENU_TOKEN, MENU_OP(EVENT));
    FxZ63MenuHandle handle;
    assert(Q.bytes == sizeof(handle));
    memcpy(&handle, Q.data, sizeof(handle));
    assert(handle.handle == ROW && !handle.reserved);
}

static void expect_status(void) {
    expect(FX_BIND_CALL, SERVICE_TOKEN, RAW_PRECAPTURE_STATUS);
    assert(!Q.bytes);
}

static void expect_set(uint32_t enabled) {
    expect(FX_BIND_CALL, SERVICE_TOKEN, RAW_PRECAPTURE_SET);
    RawPrecaptureSet set;
    assert(Q.bytes == sizeof(set));
    memcpy(&set, Q.data, sizeof(set));
    assert(set.enabled == enabled && !set.reserved);
}

static void expect_set_burst(uint32_t burst_mode) {
    expect(FX_BIND_CALL, SERVICE_TOKEN, RAW_PRECAPTURE_SET_BURST);
    RawPrecaptureBurst set;
    assert(Q.bytes == sizeof(set));
    memcpy(&set, Q.data, sizeof(set));
    assert(set.burst_mode == burst_mode && !set.reserved);
}

static void expect_u16(const uint16_t label[FX_Z63_MENU2_LIST_LABEL_UTF16], const uint16_t *want) {
    size_t i = 0u;
    for (; i < FX_Z63_MENU2_LIST_LABEL_UTF16 && want[i]; ++i) assert(label[i] == want[i]);
    assert(i < FX_Z63_MENU2_LIST_LABEL_UTF16);
    for (; i < FX_Z63_MENU2_LIST_LABEL_UTF16; ++i) assert(!label[i]);
}

static void expect_list_update(uint32_t selected, const uint16_t *toggle_lbl, uint32_t active_burst, int known) {
    expect(FX_BIND_CALL, MENU_TOKEN, MENU_OP(LIST_SET));
    FxZ63Menu2ListChunk chunk;
    assert(Q.bytes == sizeof(chunk));
    memcpy(&chunk, Q.data, sizeof(chunk));
    assert(chunk.handle == ROW && chunk.total == 4u && chunk.count == 4u && !chunk.offset && !chunk.reserved);
    assert(chunk.selected == selected);
    expect_u16(chunk.labels[0], toggle_lbl);
    expect_u16(chunk.labels[1], known && active_burst == 0u ? u"* 时长: 默认(0.3/0.5/1s)" : u"  时长: 默认(0.3/0.5/1s)");
    expect_u16(chunk.labels[2], known && active_burst == 1u ? u"* 时长: 2倍(2s/1.5s)" : u"  时长: 2倍(2s/1.5s)");
    expect_u16(chunk.labels[3], known && active_burst == 2u ? u"* 时长: 最大(3s/2s)" : u"  时长: 最大(3s/2s)");
}

static RawPrecaptureStatus status_ex(uint32_t enabled, uint32_t reason, uint32_t mode,
                                     uint32_t inflight, uint32_t burst_mode) {
    RawPrecaptureStatus s = {0};
    s.enabled = enabled;
    s.reason = reason;
    s.mode = mode;
    s.inflight = inflight;
    s.marks = 17u;
    s.keeps = 9u;
    s.burst_mode = burst_mode;
    return s;
}

static RawPrecaptureStatus status(uint32_t enabled, uint32_t reason, uint32_t mode, uint32_t inflight) {
    return status_ex(enabled, reason, mode, inflight, RAW_PRECAPTURE_BURST_STOCK);
}

static void reply_status(const RawPrecaptureStatus *s) { response(FX_OK, 0, s, sizeof(*s)); }

static void ack_menu(void) { response(FX_OK, 0, 0, 0); step(); }

static void boot_to_service_open(void) {
    step();
    expect_open(1u, FX_Z63_MENU_BINDING);
    response(FX_OK, MENU_TOKEN, 0, 0);
    step();
    expect_register();
    response(FX_OK, ROW, 0, 0);
    step();
    expect_open(Z502_CFG_VERSION, Z502_CFG_BINDING);
    response(FX_CAPABILITY, 0, 0, 0);
    step();
    expect_open(RAW_PRECAPTURE_VERSION, RAW_PRECAPTURE_NAME);
}

static void boot_to_status(void) {
    boot_to_service_open();
    response(FX_OK, SERVICE_TOKEN, 0, 0);
    step();
    expect_status();
}

static void finish_list_update(uint32_t selected, const uint16_t *toggle_lbl, uint32_t burst, int known) {
    expect_list_update(selected, toggle_lbl, burst, known);
    ack_menu();
    expect_poll();
}

static void boot_off(void) {
    boot_to_status();
    RawPrecaptureStatus s = status(0u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    reply_status(&s);
    step();
    finish_list_update(0u, u"  RAW预拍: 关", 0u, 1);
}

static void click(uint32_t item) {
    expect_poll();
    FxZ63Menu2Event event = {ROW, 1u, item, 0u};
    response(FX_OK, 0, &event, sizeof(event));
    step();
}

static void successful_set(uint32_t enabled, const RawPrecaptureStatus *after) {
    expect_set(enabled);
    response(FX_OK, 0, 0, 0);
    step();
    expect_status();
    reply_status(after);
    step();
}

static void successful_set_burst(uint32_t burst_mode, const RawPrecaptureStatus *after) {
    expect_set_burst(burst_mode);
    response(FX_OK, 0, 0, 0);
    step();
    expect_status();
    reply_status(after);
    step();
}

static void refresh_to_status(void) {
    api.time_ms += plugin.refresh_ms;
    expect_poll();
    response(FX_EMPTY, 0, 0, 0);
    step();
    expect_status();
}

static void refresh_status(const RawPrecaptureStatus *s) {
    refresh_to_status();
    reply_status(s);
    step();
}

static void cycle(void) {
    boot_off();
    const RawPrecaptureStatus on = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    const RawPrecaptureStatus on_2x = status_ex(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u, 1u);
    const RawPrecaptureStatus on_max = status_ex(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u, 2u);
    const RawPrecaptureStatus draining = status_ex(0u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 1u, 2u);
    const RawPrecaptureStatus off = status_ex(0u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u, 2u);

    click(0u);
    successful_set(1u, &on);
    finish_list_update(0u, u"* RAW预拍: 开 (RAW)", 0u, 1);

    click(2u);
    successful_set_burst(RAW_PRECAPTURE_BURST_2X, &on_2x);
    finish_list_update(2u, u"* RAW预拍: 开 (RAW)", 1u, 1);

    click(3u);
    successful_set_burst(RAW_PRECAPTURE_BURST_MAX, &on_max);
    finish_list_update(3u, u"* RAW预拍: 开 (RAW)", 2u, 1);

    click(0u);
    successful_set(0u, &draining);
    finish_list_update(0u, u"  RAW预拍: 关 (排空中)", 2u, 1);

    refresh_status(&off);
    finish_list_update(0u, u"  RAW预拍: 关", 2u, 1);

    /* Once draining finishes (inflight == 0), explicit Off requests self-unload to 0 B RAM. */
    expect_poll();
    response(FX_EMPTY, 0, 0, 0u);
    step();
    expect(FX_BIND_CALL, MENU_TOKEN, MENU_OP(UNLOAD_SELF));
    assert(Q.bytes == 0u);
    response(FX_OK, 0, 0, 0u);
    step();
    expect_poll();
}

static void readback_wins(void) {
    boot_off();
    click(0u);
    RawPrecaptureStatus claimed = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    expect_set(1u);
    response(FX_OK, 0, &claimed, sizeof(claimed));   /* A SET payload is not a confirmation. */
    step();
    expect_status();
    RawPrecaptureStatus actual = status(0u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    reply_status(&actual);
    step();
    finish_list_update(0u, u"  RAW预拍: 关 (未生效)", 0u, 1);

    /* Burst readback mismatch reports failure label. */
    click(0u);
    successful_set(1u, &claimed);
    finish_list_update(0u, u"* RAW预拍: 开 (RAW)", 0u, 1);
    click(2u);
    successful_set_burst(RAW_PRECAPTURE_BURST_2X, &claimed);
    finish_list_update(2u, u"* RAW预拍: 时长未生效", 0u, 1);
}

static void set_refused(void) {
    boot_off();
    click(0u);
    expect_set(1u);
    response(FX_STATE, 0, 0, 0);
    step();
    expect_status();
    RawPrecaptureStatus actual = status(0u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    reply_status(&actual);
    step();
    finish_list_update(0u, u"  RAW预拍: 关 (未生效)", 0u, 1);
}

static void off_failed(void) {
    boot_to_status();
    RawPrecaptureStatus on = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 1u);
    reply_status(&on);
    step();
    finish_list_update(0u, u"* RAW预拍: 开 (拍摄中)", 0u, 1);
    click(0u);
    expect_set(0u);
    response(FX_STATE, 0, 0, 0);
    step();
    expect_status();
    reply_status(&on);
    step();
    finish_list_update(0u, u"* RAW预拍: 开 (未关)", 0u, 1);
    click(0u);
    RawPrecaptureStatus draining = status(0u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 1u);
    successful_set(0u, &draining);
    finish_list_update(0u, u"  RAW预拍: 关 (排空中)", 0u, 1);
}

static void busy(void) {
    boot_off();
    click(0u);
    for (uint32_t attempt = 0u; attempt < 3u; ++attempt) {
        expect_set(1u);
        response(FX_BUSY, 0, 0, 0);
        step();
    }
    expect_set(1u);
    response(FX_BUSY, 0, 0, 0);
    step();
    expect_status();
    RawPrecaptureStatus off = status(0u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    reply_status(&off);
    step();
    finish_list_update(0u, u"  RAW预拍: 关 (未生效)", 0u, 1);
}

static void busy_recover(void) {
    boot_off();
    click(0u);
    for (uint32_t attempt = 0u; attempt < 2u; ++attempt) {
        expect_set(1u);
        response(FX_BUSY, 0, 0, 0);
        step();
    }
    RawPrecaptureStatus on = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    successful_set(1u, &on);
    finish_list_update(0u, u"* RAW预拍: 开 (RAW)", 0u, 1);
}

static void no_service(void) {
    boot_to_service_open();
    response(FX_CAPABILITY, 0, 0, 0);
    step();
    expect_list_update(0u, u"  RAW预拍: 未连接", 0u, 0);
    ack_menu();
    expect_poll();
    click(0u);
    expect_open(RAW_PRECAPTURE_VERSION, RAW_PRECAPTURE_NAME);
    response(FX_CAPABILITY, 0, 0, 0);
    step();
    expect_list_update(0u, u"  RAW预拍: 未连接", 0u, 0);
    ack_menu();
    expect_poll();
    click(0u);
    expect_open(RAW_PRECAPTURE_VERSION, RAW_PRECAPTURE_NAME);
    response(FX_OK, SERVICE_TOKEN, 0, 0);
    step();
    RawPrecaptureStatus on = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    successful_set(1u, &on);
    finish_list_update(0u, u"* RAW预拍: 开 (RAW)", 0u, 1);
}

static void open_busy(void) {
    boot_to_service_open();
    for (uint32_t attempt = 0u; attempt < 3u; ++attempt) {
        response(FX_BUSY, 0, 0, 0);
        step();
        expect_open(RAW_PRECAPTURE_VERSION, RAW_PRECAPTURE_NAME);
    }
    response(FX_BUSY, 0, 0, 0);
    step();
    expect_list_update(0u, u"  RAW预拍: 未连接", 0u, 0);
    ack_menu();
    expect_poll();
}

static void unavailable(void) {
    boot_to_status();
    RawPrecaptureStatus s = status(0u, RAW_PRECAPTURE_TAKEN, RAW_PRECAPTURE_MODE_C15, 0u);
    reply_status(&s);
    step();
    finish_list_update(0u, u"  RAW预拍: 关 (占用)", 0u, 1);
    s.reason = RAW_PRECAPTURE_FAILED;
    refresh_status(&s);
    finish_list_update(0u, u"  RAW预拍: 关 (失败)", 0u, 1);
}

static void invalid_status_shape(uint32_t shape) {
    RawPrecaptureStatus s = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    if (shape == 0u) {
        s.enabled = 2u;
        reply_status(&s);
    } else if (shape == 1u) {
        s.reason = RAW_PRECAPTURE_FAILED + 1u;
        reply_status(&s);
    } else if (shape == 2u) {
        s.burst_mode = RAW_PRECAPTURE_BURST_COUNT;
        reply_status(&s);
    } else if (shape == 3u) {
        s.reserved[0] = 1u;
        reply_status(&s);
    } else {
        response(FX_OK, 0, &s, (uint32_t)sizeof(s) - 1u);
    }
    step();
    finish_list_update(0u, u"  RAW预拍: ?", 0u, 0);
}

static void bad_status_shapes(void) {
    boot_off();
    for (uint32_t shape = 0u; shape < 5u; ++shape) {
        refresh_to_status();
        invalid_status_shape(shape);
    }
    RawPrecaptureStatus changed = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    refresh_status(&changed);
    finish_list_update(0u, u"* RAW预拍: 开 (RAW)", 0u, 1);
}

static void expect_lost_service(void) {
    expect(FX_BIND_CLOSE, SERVICE_TOKEN, 0u);
    assert(!Q.bytes);
    response(FX_OK, 0, 0, 0);
    step();
    expect_list_update(0u, u"  RAW预拍: 未连接", 0u, 0);
    ack_menu();
    expect_poll();
}

static void turn_on_again(void) {
    click(0u);
    expect_open(RAW_PRECAPTURE_VERSION, RAW_PRECAPTURE_NAME);
    response(FX_OK, SERVICE_TOKEN, 0, 0);
    step();
    RawPrecaptureStatus on = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    successful_set(1u, &on);
    finish_list_update(0u, u"* RAW预拍: 开 (RAW)", 0u, 1);
}

static void stale_status(void) {
    boot_off();
    refresh_to_status();
    response(FX_STALE, 0, 0, 0);
    step();
    expect_lost_service();
    turn_on_again();
}

static void stale_set(void) {
    boot_off();
    click(0u);
    expect_set(1u);
    response(FX_STALE, 0, 0, 0);
    step();
    expect_lost_service();
    turn_on_again();
}

static void master_switch(void) {
    boot_off();
    refresh_to_status();
    response(FX_INTERRUPTED, 0, 0, 0);
    step();
    finish_list_update(0u, u"  RAW预拍: ?", 0u, 0);
    refresh_to_status();
    response(FX_STALE, 0, 0, 0);
    step();
    expect_lost_service();
    api.time_ms += plugin.refresh_ms;
    response(FX_EMPTY, 0, 0, 0);
    step();
    expect_open(RAW_PRECAPTURE_VERSION, RAW_PRECAPTURE_NAME);
    response(FX_OK, SERVICE_TOKEN, 0, 0);
    step();
    expect_status();
    RawPrecaptureStatus off = status(0u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    reply_status(&off);
    step();
    finish_list_update(0u, u"  RAW预拍: 关", 0u, 1);
}

static void modes(void) {
    boot_to_status();
    RawPrecaptureStatus s = status(1u, RAW_PRECAPTURE_READY, 5u, 0u);
    reply_status(&s);
    step();
    finish_list_update(0u, u"* RAW预拍: 开 (等C15/30)", 0u, 1);
    s = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C30, 2u);
    refresh_status(&s);
    finish_list_update(0u, u"* RAW预拍: 开 (拍摄中)", 0u, 1);
    s.inflight = 0u;
    refresh_status(&s);
    finish_list_update(0u, u"* RAW预拍: 开 (RAW)", 0u, 1);
    s = status(1u, RAW_PRECAPTURE_TAKEN, RAW_PRECAPTURE_MODE_C30, 0u);
    refresh_status(&s);
    finish_list_update(0u, u"* RAW预拍: 开 (占用)", 0u, 1);
    s.enabled = 0u;
    refresh_status(&s);
    finish_list_update(0u, u"  RAW预拍: 关 (占用)", 0u, 1);
}

static void stop_bound(void) {
    boot_off();
    for (uint32_t round = 0u; round < 3u; ++round) {
        api.event = FX_EVENT_STOP;
        step();
        if (round == 0u) expect(FX_BIND_CLOSE, SERVICE_TOKEN, 0u);
        else if (round == 1u) expect(FX_BIND_CLOSE, MENU_TOKEN, 0u);
        else {
            assert(Q.operation == FX_S_EVENT && !Q.bytes);
            break;
        }
    }
}

static void stop_during_set(void) {
    boot_off();
    click(0u);
    expect_set(1u);
    api.event = FX_EVENT_STOP;
    step();
    expect(FX_BIND_CLOSE, SERVICE_TOKEN, 0u);
    step();
    expect(FX_BIND_CLOSE, MENU_TOKEN, 0u);
    step();
    assert(Q.operation == FX_S_EVENT && !Q.bytes);
}

static void bad_api(void) {
    assert(fenestra_module_entry(0) != 0);
    ++api.service_abi;
    assert(fenestra_module_entry(&api.base) != 0 && !Q.sequence);
}

static void stale_generation(void) {
    boot_off();
    ++api.generation;
    assert(fenestra_module_entry(&api.base) != 0);
}

static void invalid_event_case(int choice) {
    boot_off();
    const uint32_t sequence = Q.sequence;
    FxZ63Menu2Event event = {ROW, 1u, 1u, 0u};
    if (choice) event.value = 4u;
    else event.handle = ROW + 1u;
    response(FX_OK, 0, &event, sizeof(event));
    assert(fenestra_module_entry(&api.base) != 0);
    assert(Q.sequence == sequence);
}

static void cfg_persist_case(void) {
    const uint64_t CFG_TOK = 77u, FILE_H = 0x0003000000000005ull;
    step(); expect_open(1u, FX_Z63_MENU_BINDING); response(FX_OK, MENU_TOKEN, 0, 0);
    step(); expect_register(); response(FX_OK, ROW, 0, 0);
    step(); expect_open(Z502_CFG_VERSION, Z502_CFG_BINDING); response(FX_OK, CFG_TOK, 0, 0);
    step(); expect(FX_BIND_CALL, CFG_TOK, FX_FILE_OPEN); response(FX_EMPTY, 0, 0, 0);
    step(); expect_open(RAW_PRECAPTURE_VERSION, RAW_PRECAPTURE_NAME); response(FX_OK, SERVICE_TOKEN, 0, 0);
    step(); expect_status();
    RawPrecaptureStatus off = status(0u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    reply_status(&off); step(); finish_list_update(0u, u"  RAW预拍: 关", 0u, 1);

    /* Toggle On -> SET -> STATUS -> LIST_SET -> WRITE PRECAP.CFG (1, 0, 0) */
    click(0u); expect_set(1u); response(FX_OK, 0, 0, 0);
    step(); expect_status();
    RawPrecaptureStatus on = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    reply_status(&on); step(); expect_list_update(0u, u"* RAW预拍: 开 (RAW)", 0u, 1);
    ack_menu();
    expect(FX_BIND_CALL, CFG_TOK, FX_FILE_OPEN); response(FX_OK, FILE_H, 0, 0);
    step(); expect(FX_BIND_CALL, CFG_TOK, FX_FILE_WRITE);
    Z502CfgWrite w; assert(Q.bytes == sizeof(w)); memcpy(&w, Q.data, sizeof(w));
    assert(w.req.handle == FILE_H);
    uint32_t vals[3] = {0};
    assert(z502_cfg_decode(w.record, Z502_CFG_BYTES, "PRECAP.CFG", vals) && vals[0] == 1u && vals[1] == 0u);
    response(FX_OK, Z502_CFG_BYTES, 0, 0);
    step(); expect(FX_BIND_CALL, CFG_TOK, FX_FILE_CLOSE);
    FxFileRequest fr; memcpy(&fr, Q.data, sizeof(fr)); assert(fr.handle == FILE_H);
    response(FX_OK, 0, 0, 0);
    step(); expect_poll();

    /* Select Max burst -> SET_BURST -> STATUS -> LIST_SET -> WRITE PRECAP.CFG (1, 2, 0) */
    click(3u); expect_set_burst(RAW_PRECAPTURE_BURST_MAX); response(FX_OK, 0, 0, 0);
    step(); expect_status();
    RawPrecaptureStatus on_max = status_ex(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u, 2u);
    reply_status(&on_max); step(); expect_list_update(3u, u"* RAW预拍: 开 (RAW)", 2u, 1);
    ack_menu();
    expect(FX_BIND_CALL, CFG_TOK, FX_FILE_OPEN); response(FX_OK, FILE_H, 0, 0);
    step(); expect(FX_BIND_CALL, CFG_TOK, FX_FILE_WRITE);
    assert(Q.bytes == sizeof(w)); memcpy(&w, Q.data, sizeof(w));
    assert(z502_cfg_decode(w.record, Z502_CFG_BYTES, "PRECAP.CFG", vals) && vals[0] == 1u && vals[1] == 2u);
    response(FX_OK, Z502_CFG_BYTES, 0, 0);
    step(); expect(FX_BIND_CALL, CFG_TOK, FX_FILE_CLOSE);
    response(FX_OK, 0, 0, 0);
    step(); expect_poll();
}

static void cfg_restore_case(void) {
    const uint64_t CFG_TOK = 77u, FILE_H = 0x0004000000000008ull;
    uint8_t rec[Z502_CFG_BYTES];
    z502_cfg_encode(rec, "PRECAP.CFG", 1u, RAW_PRECAPTURE_BURST_MAX, 0u);
    step(); expect_open(1u, FX_Z63_MENU_BINDING); response(FX_OK, MENU_TOKEN, 0, 0);
    step(); expect_register(); response(FX_OK, ROW, 0, 0);
    step(); expect_open(Z502_CFG_VERSION, Z502_CFG_BINDING); response(FX_OK, CFG_TOK, 0, 0);
    step(); expect(FX_BIND_CALL, CFG_TOK, FX_FILE_OPEN); response(FX_OK, FILE_H, 0, 0);
    step(); expect(FX_BIND_CALL, CFG_TOK, FX_FILE_READ); response(FX_OK, Z502_CFG_BYTES, rec, Z502_CFG_BYTES);
    step(); expect(FX_BIND_CALL, CFG_TOK, FX_FILE_CLOSE); response(FX_OK, 0, 0, 0);
    step(); expect_open(RAW_PRECAPTURE_VERSION, RAW_PRECAPTURE_NAME); response(FX_OK, SERVICE_TOKEN, 0, 0);
    step(); expect_set(1u); response(FX_OK, 0, 0, 0);
    step(); expect_set_burst(RAW_PRECAPTURE_BURST_MAX); response(FX_OK, 0, 0, 0);
    step(); expect_status();
    RawPrecaptureStatus on = status_ex(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C30, 0u, 2u);
    reply_status(&on); step(); finish_list_update(0u, u"* RAW预拍: 开 (RAW)", 2u, 1);
}

static void burst_off_failed_case(void) {
    boot_off();
    const RawPrecaptureStatus off = status_ex(0u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u, 0u);
    click(3u);
    successful_set_burst(RAW_PRECAPTURE_BURST_MAX, &off);
    finish_list_update(3u, u"  RAW预拍: 关 (时长未生效)", 0u, 1);
}

static void cfg_restore_burst_failed_case(void) {
    const uint64_t CFG_TOK = 77u, FILE_H = 0x0004000000000009ull;
    uint8_t rec[Z502_CFG_BYTES];
    z502_cfg_encode(rec, "PRECAP.CFG", 1u, RAW_PRECAPTURE_BURST_MAX, 0u);
    step(); expect_open(1u, FX_Z63_MENU_BINDING); response(FX_OK, MENU_TOKEN, 0, 0);
    step(); expect_register(); response(FX_OK, ROW, 0, 0);
    step(); expect_open(Z502_CFG_VERSION, Z502_CFG_BINDING); response(FX_OK, CFG_TOK, 0, 0);
    step(); expect(FX_BIND_CALL, CFG_TOK, FX_FILE_OPEN); response(FX_OK, FILE_H, 0, 0);
    step(); expect(FX_BIND_CALL, CFG_TOK, FX_FILE_READ); response(FX_OK, Z502_CFG_BYTES, rec, Z502_CFG_BYTES);
    step(); expect(FX_BIND_CALL, CFG_TOK, FX_FILE_CLOSE); response(FX_OK, 0, 0, 0);
    step(); expect_open(RAW_PRECAPTURE_VERSION, RAW_PRECAPTURE_NAME); response(FX_OK, SERVICE_TOKEN, 0, 0);
    step(); expect_set(1u); response(FX_OK, 0, 0, 0);
    step(); expect_set_burst(RAW_PRECAPTURE_BURST_MAX); response(FX_STATE, 0, 0, 0);
    step(); expect_status();
    RawPrecaptureStatus on_stock = status_ex(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C30, 0u, 0u);
    reply_status(&on_stock); step(); finish_list_update(0u, u"* RAW预拍: 时长未生效", 0u, 1);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    api.base.abi = FX_ABI;
    api.base.bytes = sizeof(api);
    api.exchange = &ex;
    api.service_abi = FX_SERVICE_ABI;
    api.owner = 1u;
    api.generation = 4u;
    api.event = FX_EVENT_TICK;
    const char *test = argv[1];
    if (!strcmp(test, "bad_api")) bad_api();
    else if (!strcmp(test, "stale_generation")) stale_generation();
    else if (!strcmp(test, "invalid_event")) invalid_event_case(0);
    else if (!strcmp(test, "bad_choice")) invalid_event_case(1);
    else if (!strcmp(test, "cycle")) cycle();
    else if (!strcmp(test, "readback_wins")) readback_wins();
    else if (!strcmp(test, "set_refused")) set_refused();
    else if (!strcmp(test, "off_failed")) off_failed();
    else if (!strcmp(test, "busy")) busy();
    else if (!strcmp(test, "busy_recover")) busy_recover();
    else if (!strcmp(test, "no_service")) no_service();
    else if (!strcmp(test, "open_busy")) open_busy();
    else if (!strcmp(test, "unavailable")) unavailable();
    else if (!strcmp(test, "bad_status_shapes")) bad_status_shapes();
    else if (!strcmp(test, "stale_status")) stale_status();
    else if (!strcmp(test, "stale_set")) stale_set();
    else if (!strcmp(test, "master_switch")) master_switch();
    else if (!strcmp(test, "modes")) modes();
    else if (!strcmp(test, "stop_bound")) stop_bound();
    else if (!strcmp(test, "stop_during_set")) stop_during_set();
    else if (!strcmp(test, "cfg_persist")) cfg_persist_case();
    else if (!strcmp(test, "cfg_restore")) cfg_restore_case();
    else if (!strcmp(test, "burst_off_failed")) burst_off_failed_case();
    else if (!strcmp(test, "cfg_restore_burst_failed")) cfg_restore_burst_failed_case();
    else return 2;
    return 0;
}
