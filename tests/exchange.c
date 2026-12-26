#include <assert.h>
#include <string.h>
#include "../common/plugin.h"
#include "port_grid.h"
#include "port_language.h"
#include "port_power_status.h"
#include "port_module_memory.h"

extern int fenestra_module_entry(const FxModuleServices *);
static FxServiceExchange ex;
static FxServiceModule api;
enum { MENU_TOKEN = 51, ROW = 7, SERVICE_TOKEN = 89 };
#define MENU_OP(op) ((FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_##op)
#define Q ex.request

static void response(uint32_t rc, uint64_t value, const void *data, uint32_t n) {
    ex.reply = (FxServiceReply){.sequence = Q.sequence, .result = rc, .value = {value}, .bytes = n};
    if (data) memcpy(ex.reply.data, data, n);
}

static void step(void) {
    uint32_t seq = Q.sequence;
    assert(fenestra_module_entry(&api.base) == 0);
    assert(Q.sequence == seq + 1u && Q.generation == api.generation);
    assert(Q.operation == FX_S_PLATFORM && !Q.arg[3]);
}

static void expect(uint32_t op, uint64_t token, uint32_t sub) {
    assert(Q.arg[0] == op && Q.arg[1] == token && Q.arg[2] == sub);
}

static void poll(void) {
    expect(FX_BIND_CALL, MENU_TOKEN, MENU_OP(EVENT));
    FxZ63MenuHandle h;
    assert(Q.bytes == sizeof(h));
    memcpy(&h, Q.data, sizeof(h));
    assert(h.handle == ROW && !h.reserved);
}

static void choose(uint32_t value) {
    poll();
    FxZ63Menu2Event event = {ROW, 1, value, 0};
    response(FX_OK, 0, &event, sizeof(event));
    step();
}

static void update(uint32_t value, const char *label) {
    expect(FX_BIND_CALL, MENU_TOKEN, MENU_OP(UPDATE));
    FxZ63Menu2Update u;
    assert(Q.bytes == sizeof(u));
    memcpy(&u, Q.data, sizeof(u));
    assert(u.handle == ROW && u.visible && u.enabled && u.value == value);
    for (size_t i = 0; i <= strlen(label); ++i) assert(u.options[value][i] == label[i]);
    response(FX_OK, 0, 0, 0);
    step();
    poll();
}

static const char *service(uint32_t on) {
    assert(Q.arg[0] == FX_BIND_CALL && Q.arg[1] == SERVICE_TOKEN);
    if (!strcmp(plugin.service, GRID_NAME)) {
        GridUnlock g;
        assert(Q.arg[2] == GRID_SET_UNLOCK && Q.bytes == sizeof(g));
        memcpy(&g, Q.data, sizeof(g));
        assert(g.enable == on && g.photo == GRID_OFF && g.video == GRID_OFF && !g.reserved);
        GridStatus st = {on ? 3u : GRID_OFF, on ? 6u : GRID_OFF, GRID_READY, on};
        response(FX_OK, 0, &st, sizeof(st));
        return "On";
    }
    if (!strcmp(plugin.service, LANGUAGE_NAME)) {
        if (on) {
            LanguageSet s;
            assert(Q.arg[2] == LANG_SET && Q.bytes == sizeof(s));
            memcpy(&s, Q.data, sizeof(s));
            assert(s.preset == LANG_PRESET_UNLOCK_ONLY && !s.reserved);
        } else assert(Q.arg[2] == LANG_RESTORE && Q.bytes == 0);
        LanguageStatus st = {on ? LANG_PRESET_UNLOCK_ONLY : LANG_PRESET_OFF, on, LANG_READY, 4, 1, 0};
        response(FX_OK, 0, &st, sizeof(st));
        return "On";
    }
    assert(on && Q.bytes == 0);
    if (!strcmp(plugin.service, PORT_POWER_SERVICE)) {
        assert(Q.arg[2] == PORT_POWER_READ);
        PortPowerInfo st = {1, sizeof(st), PORT_POWER_BATTERY, 64, 0, 0, 0, 0};
        response(FX_OK, 0, &st, sizeof(st));
        return "64%";
    }
    assert(!strcmp(plugin.service, PORT_MEMORY_SERVICE) && Q.arg[2] == PORT_MEMORY_QUERY);
    PortMemoryInfo st = {1, sizeof(st), 4096u * 1024u, 2048u * 1024u, 0, 0, 0, 0};
    response(FX_OK, 0, &st, sizeof(st));
    return "4096/2048";
}

static void setup(void) {
    step();
    expect(FX_BIND_OPEN, 1, 0);
    assert(!strcmp((const char *)Q.data, FX_Z63_MENU_BINDING));
    response(FX_OK, MENU_TOKEN, 0, 0);
    step();
    expect(FX_BIND_CALL, MENU_TOKEN, MENU_OP(REGISTER));
    FxZ63Menu2Row row;
    assert(Q.bytes == sizeof(row));
    memcpy(&row, Q.data, sizeof(row));
    assert(row.version == 2 && row.size == sizeof(row) && row.control == FX_Z63_MENU2_CONTROL_CHOICE);
    assert(row.value == 0 && row.option_count == 2 && row.visible && row.enabled);
    assert(!strcmp(row.id, plugin.id) && row.place == plugin.place);
    response(FX_OK, ROW, 0, 0);
    step();
    poll();
    api.time_ms = 60000;
    response(FX_EMPTY, 0, 0, 0);
    step();
    poll();
}

int main(int argc, char **argv) {
    assert(argc == 3 && !strcmp(argv[2], plugin.service));
    const char *test = argv[1];
    api.base.abi = FX_ABI;
    api.base.bytes = sizeof(api);
    api.exchange = &ex;
    api.service_abi = FX_SERVICE_ABI;
    api.owner = 1;
    api.generation = 4;
    api.event = FX_EVENT_TICK;
    if (!strcmp(test, "bad_api")) {
        assert(fenestra_module_entry(0) != 0);
        ++api.service_abi;
        assert(fenestra_module_entry(&api.base) != 0 && Q.sequence == 0);
        return 0;
    }
    setup();
    if (!strcmp(test, "stale")) {
        ++api.generation;
        assert(fenestra_module_entry(&api.base) != 0);
        return 0;
    }
    if (!strcmp(test, "invalid_event")) {
        FxZ63Menu2Event bad = {ROW + 1, 1, 1, 0};
        response(FX_OK, 0, &bad, sizeof(bad));
        assert(fenestra_module_entry(&api.base) != 0);
        return 0;
    }
    choose(1);
    expect(FX_BIND_OPEN, 1, 0);
    assert(!strcmp((const char *)Q.data, plugin.service));
    if (!strcmp(test, "unavailable")) {
        response(FX_CAPABILITY, 0, 0, 0);
        step();
        update(0, "Off (retry)");
        return 0;
    }
    if (!strcmp(test, "retry_limit")) {
        for (int i = 0; i < 4; ++i) {
            expect(FX_BIND_OPEN, 1, 0);
            response(FX_BUSY, 0, 0, 0);
            step();
        }
        update(0, "Off (retry)");
        return 0;
    }
    if (!strcmp(test, "busy")) {
        uint32_t seq = Q.sequence;
        assert(fenestra_module_entry(&api.base) == 0 && Q.sequence == seq);
        response(FX_BUSY, 0, 0, 0);
        step();
        expect(FX_BIND_OPEN, 1, 0);
    }
    response(FX_OK, SERVICE_TOKEN, 0, 0);
    step();
    const char *label = service(1);
    if (!strcmp(test, "stopping")) {
        ex.reply = (FxServiceReply){0};
        api.event = FX_EVENT_STOP;
        step();
        expect(FX_BIND_CLOSE, SERVICE_TOKEN, 0);
        step();
        expect(FX_BIND_CLOSE, MENU_TOKEN, 0);
        assert(fenestra_module_entry(&api.base) == 0 && Q.operation == FX_S_EVENT);
        return 0;
    }
    int bad = !strcmp(test, "bad_data");
    if (bad) --ex.reply.bytes;
    step();
    if (!bad) {
        update(1, label);
        if (plugin.refresh_ms) {
            api.time_ms += plugin.refresh_ms - 1;
            response(FX_EMPTY, 0, 0, 0);
            step();
            poll();
            ++api.time_ms;
            response(FX_EMPTY, 0, 0, 0);
            step();
            (void)service(1);
            step();
            poll(); /* No page refresh if unchanged. */
            api.time_ms += plugin.refresh_ms;
            response(FX_EMPTY, 0, 0, 0);
            step();
            (void)service(1);
            if (!strcmp(plugin.service, PORT_POWER_SERVICE)) {
                PortPowerInfo p = {1, sizeof(p), PORT_POWER_EXTERNAL, PORT_POWER_NO_PERCENT, 0, 0, 0, 0};
                response(FX_OK, 0, &p, sizeof(p));
                label = "External";
            } else {
                PortMemoryInfo m = {1, sizeof(m), 0, 0, 0, 0, 0, 0};
                response(FX_OK, 0, &m, sizeof(m));
                label = "0/0";
            }
            step();
            update(1, label);
        }
        choose(0);
        if (!plugin.refresh_ms) {
            (void)service(0);
            step();
        }
    }
    expect(FX_BIND_CLOSE, SERVICE_TOKEN, 0);
    if (!strcmp(test, "close_error")) {
        response(FX_STALE, 0, 0, 0);
        assert(fenestra_module_entry(&api.base) != 0);
        return 0;
    }
    response(FX_OK, 0, 0, 0);
    step();
    update(0, bad ? "Off (retry)" : "Off");
    choose(1);
    expect(FX_BIND_OPEN, 1, 0);
    response(FX_OK, SERVICE_TOKEN, 0, 0);
    step();
    label = service(1);
    step();
    update(1, label);
    return 0;
}
