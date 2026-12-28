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
    assert(row.place == FX_Z63_MENU_PLACE_CAT_PHOTO && row.control == FX_Z63_MENU2_CONTROL_CHOICE);
    assert(row.order == 20 && row.option_count == 2u && !row.value && row.visible && row.enabled);
    assert(!strcmp(row.id, "z502_precap"));
    assert(row.title_zh[0] == 'R' && row.title_en[0] == 'R' && row.help_en[0] == 'C');
    assert(row.options[0][0] == 'O' && row.options[0][1] == 'f' && row.options[0][2] == 'f');
    assert(row.options[1][0] == 'O' && row.options[1][1] == 'n' && !row.options[1][2]);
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

static void expect_label(const uint16_t label[FX_Z63_MENU2_OPTION_UTF16], const char *want) {
    size_t i = 0u;
    for (; i < FX_Z63_MENU2_OPTION_UTF16 && want[i]; ++i) assert(label[i] == (uint8_t)want[i]);
    assert(i < FX_Z63_MENU2_OPTION_UTF16);
    for (; i < FX_Z63_MENU2_OPTION_UTF16; ++i) assert(!label[i]);
}

static void expect_update(uint32_t selected, const char *off, const char *on) {
    expect(FX_BIND_CALL, MENU_TOKEN, MENU_OP(UPDATE));
    FxZ63Menu2Update update;
    assert(Q.bytes == sizeof(update));
    memcpy(&update, Q.data, sizeof(update));
    assert(update.handle == ROW && update.visible && update.enabled && !update.reserved);
    assert(update.value == selected);
    expect_label(update.options[0], off);
    expect_label(update.options[1], on);
    for (size_t i = 0u; i < FX_Z63_MENU2_OPTION_UTF16; ++i) {
        assert(!update.options[2][i] && !update.options[3][i]);
    }
}

static RawPrecaptureStatus status(uint32_t enabled, uint32_t reason, uint32_t mode, uint32_t inflight) {
    RawPrecaptureStatus s = {0};
    s.enabled = enabled;
    s.reason = reason;
    s.mode = mode;
    s.inflight = inflight;
    s.marks = 17u;
    s.keeps = 9u;
    return s;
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

static void finish_status_update(uint32_t selected, const char *off, const char *on) {
    expect_update(selected, off, on);
    ack_menu();
    expect_poll();
}

static void boot_off(void) {
    boot_to_status();
    RawPrecaptureStatus s = status(0u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    reply_status(&s);
    step();
    finish_status_update(0u, "Off", "On");
}

static void choose(uint32_t value) {
    expect_poll();
    FxZ63Menu2Event event = {ROW, 1u, value, 0u};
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
    const RawPrecaptureStatus draining = status(0u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 1u);
    const RawPrecaptureStatus off = status(0u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    for (uint32_t turn = 0u; turn < 2u; ++turn) {
        choose(1u);
        successful_set(1u, &on);
        finish_status_update(1u, "Off", "On (RAW)");
        choose(0u);
        successful_set(0u, &draining);
        finish_status_update(0u, "Off (draining)", "On");
        refresh_status(&off);
        finish_status_update(0u, "Off", "On");
    }
}

static void readback_wins(void) {
    boot_off();
    choose(1u);
    RawPrecaptureStatus claimed = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    expect_set(1u);
    response(FX_OK, 0, &claimed, sizeof(claimed));   /* A SET payload is not a confirmation. */
    step();
    expect_status();
    RawPrecaptureStatus actual = status(0u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    reply_status(&actual);
    step();
    finish_status_update(0u, "Off", "On (not active)");
    choose(0u);
    successful_set(0u, &actual);
    finish_status_update(0u, "Off", "On");
}

static void set_refused(void) {
    boot_off();
    choose(1u);
    expect_set(1u);
    response(FX_STATE, 0, 0, 0);
    step();
    expect_status();
    RawPrecaptureStatus actual = status(0u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    reply_status(&actual);
    step();
    finish_status_update(0u, "Off", "On (not active)");
}

static void off_failed(void) {
    boot_to_status();
    RawPrecaptureStatus on = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 1u);
    reply_status(&on);
    step();
    finish_status_update(1u, "Off", "On (in flight)");
    choose(0u);
    expect_set(0u);
    response(FX_STATE, 0, 0, 0);
    step();
    expect_status();
    reply_status(&on);
    step();
    finish_status_update(1u, "Off", "On (still on)");
    choose(0u);
    RawPrecaptureStatus draining = status(0u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 1u);
    successful_set(0u, &draining);
    finish_status_update(0u, "Off (draining)", "On");
}

static void busy(void) {
    boot_off();
    choose(1u);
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
    finish_status_update(0u, "Off", "On (not active)");
}

static void busy_recover(void) {
    boot_off();
    choose(1u);
    for (uint32_t attempt = 0u; attempt < 2u; ++attempt) {
        expect_set(1u);
        response(FX_BUSY, 0, 0, 0);
        step();
    }
    RawPrecaptureStatus on = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    successful_set(1u, &on);
    finish_status_update(1u, "Off", "On (RAW)");
}

static void no_service(void) {
    boot_to_service_open();
    response(FX_CAPABILITY, 0, 0, 0);
    step();
    expect_update(0u, "Off (unbound)", "On (no service)");
    ack_menu();
    expect_poll();
    choose(1u);
    expect_open(RAW_PRECAPTURE_VERSION, RAW_PRECAPTURE_NAME);
    response(FX_CAPABILITY, 0, 0, 0);
    step();
    expect_update(0u, "Off (unbound)", "On (no service)");
    ack_menu();
    expect_poll();
    choose(0u);
    expect_update(0u, "Off (unbound)", "On (no service)");
    ack_menu();
    expect_poll();
    choose(1u);
    expect_open(RAW_PRECAPTURE_VERSION, RAW_PRECAPTURE_NAME);
    response(FX_OK, SERVICE_TOKEN, 0, 0);
    step();
    RawPrecaptureStatus on = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    successful_set(1u, &on);
    finish_status_update(1u, "Off", "On (RAW)");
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
    expect_update(0u, "Off (unbound)", "On (no service)");
    ack_menu();
    expect_poll();
}

static void unavailable(void) {
    boot_to_status();
    RawPrecaptureStatus s = status(0u, RAW_PRECAPTURE_TAKEN, RAW_PRECAPTURE_MODE_C15, 0u);
    reply_status(&s);
    step();
    finish_status_update(0u, "Off", "On (route busy)");
    s.reason = RAW_PRECAPTURE_FAILED;
    refresh_status(&s);
    finish_status_update(0u, "Off", "On (fault)");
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
        s.reserved[0] = 1u;
        reply_status(&s);
    } else {
        response(FX_OK, 0, &s, (uint32_t)sizeof(s) - 1u);
    }
    step();
    finish_status_update(0u, "Off (status ?)", "On (status ?)");
}

static void bad_status_shapes(void) {
    boot_off();
    for (uint32_t shape = 0u; shape < 4u; ++shape) {
        refresh_to_status();
        invalid_status_shape(shape);
    }
    RawPrecaptureStatus changed = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    refresh_status(&changed);
    finish_status_update(1u, "Off", "On (RAW)");
}

/* The old handle has to be closed before the next open: Core returns a leased handle again. */
static void expect_lost_service(void) {
    expect(FX_BIND_CLOSE, SERVICE_TOKEN, 0u);
    assert(!Q.bytes);
    response(FX_OK, 0, 0, 0);
    step();
    expect_update(0u, "Off (unbound)", "On (no service)");
    ack_menu();
    expect_poll();
}

static void turn_on_again(void) {
    choose(1u);
    expect_open(RAW_PRECAPTURE_VERSION, RAW_PRECAPTURE_NAME);
    response(FX_OK, SERVICE_TOKEN, 0, 0);
    step();
    RawPrecaptureStatus on = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    successful_set(1u, &on);
    finish_status_update(1u, "Off", "On (RAW)");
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
    choose(1u);
    expect_set(1u);
    response(FX_STALE, 0, 0, 0);
    step();
    expect_lost_service();
    turn_on_again();
}

/* Fenestra master switch off (interrupted) and on again (stale), then back by itself. */
static void master_switch(void) {
    boot_off();
    refresh_to_status();
    response(FX_INTERRUPTED, 0, 0, 0);
    step();
    finish_status_update(0u, "Off (status ?)", "On (status ?)");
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
    finish_status_update(0u, "Off", "On");
}

static void modes(void) {
    boot_to_status();
    RawPrecaptureStatus s = status(1u, RAW_PRECAPTURE_READY, 5u, 0u);
    reply_status(&s);
    step();
    finish_status_update(1u, "Off", "On (wait mode)");
    s = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C30, 2u);
    refresh_status(&s);
    finish_status_update(1u, "Off", "On (in flight)");
    s.inflight = 0u;
    refresh_status(&s);
    finish_status_update(1u, "Off", "On (RAW)");
    s = status(1u, RAW_PRECAPTURE_TAKEN, RAW_PRECAPTURE_MODE_C30, 0u);
    refresh_status(&s);
    finish_status_update(1u, "Off", "On (route busy)");
    s.enabled = 0u;
    refresh_status(&s);
    finish_status_update(0u, "Off", "On (route busy)");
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
    choose(1u);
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
    if (choice) event.value = 2u;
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
    reply_status(&off); step(); finish_status_update(0u, "Off", "On");

    /* Toggle On -> SET -> STATUS -> UPDATE -> WRITE PRECAP.CFG with 64-bit handle */
    choose(1u); expect_set(1u); response(FX_OK, 0, 0, 0);
    step(); expect_status();
    RawPrecaptureStatus on = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C15, 0u);
    reply_status(&on); step(); expect_update(1u, "Off", "On (RAW)");
    ack_menu();
    expect(FX_BIND_CALL, CFG_TOK, FX_FILE_OPEN); response(FX_OK, FILE_H, 0, 0);
    step(); expect(FX_BIND_CALL, CFG_TOK, FX_FILE_WRITE);
    Z502CfgWrite w; assert(Q.bytes == sizeof(w)); memcpy(&w, Q.data, sizeof(w));
    assert(w.req.handle == FILE_H);
    uint32_t vals[3] = {0};
    assert(z502_cfg_decode(w.record, Z502_CFG_BYTES, "PRECAP.CFG", vals) && vals[0] == 1u);
    response(FX_OK, Z502_CFG_BYTES, 0, 0);
    step(); expect(FX_BIND_CALL, CFG_TOK, FX_FILE_CLOSE);
    FxFileRequest fr; memcpy(&fr, Q.data, sizeof(fr)); assert(fr.handle == FILE_H);
    response(FX_OK, 0, 0, 0);
    step(); expect_poll();
}

static void cfg_restore_case(void) {
    const uint64_t CFG_TOK = 77u, FILE_H = 0x0004000000000008ull;
    uint8_t rec[Z502_CFG_BYTES];
    z502_cfg_encode(rec, "PRECAP.CFG", 1u, 0u, 0u);
    step(); expect_open(1u, FX_Z63_MENU_BINDING); response(FX_OK, MENU_TOKEN, 0, 0);
    step(); expect_register(); response(FX_OK, ROW, 0, 0);
    step(); expect_open(Z502_CFG_VERSION, Z502_CFG_BINDING); response(FX_OK, CFG_TOK, 0, 0);
    step(); expect(FX_BIND_CALL, CFG_TOK, FX_FILE_OPEN); response(FX_OK, FILE_H, 0, 0);
    step(); expect(FX_BIND_CALL, CFG_TOK, FX_FILE_READ); response(FX_OK, Z502_CFG_BYTES, rec, Z502_CFG_BYTES);
    step(); expect(FX_BIND_CALL, CFG_TOK, FX_FILE_CLOSE); response(FX_OK, 0, 0, 0);
    step(); expect_open(RAW_PRECAPTURE_VERSION, RAW_PRECAPTURE_NAME); response(FX_OK, SERVICE_TOKEN, 0, 0);
    step(); expect_set(1u); response(FX_OK, 0, 0, 0);
    step(); expect_status();
    RawPrecaptureStatus on = status(1u, RAW_PRECAPTURE_READY, RAW_PRECAPTURE_MODE_C30, 0u);
    reply_status(&on); step(); finish_status_update(1u, "Off", "On (RAW)");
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
    else return 2;
    return 0;
}
