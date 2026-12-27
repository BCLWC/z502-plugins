#include <assert.h>
#include <string.h>
#include "../common/plugin.h"
#include "port_orientation.h"
#include "port_highlight_metering.h"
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

static int orientation(void) {
    return !strcmp(plugin.service, ORIENTATION_NAME);
}

static int highlight(void) {
    return !strcmp(plugin.service, HIGHLIGHT_NAME);
}

static const char *const turns[] = {"Off", "90 CW", "90 CCW", "180", "Auto"};
static const char *const trims[] = {"Off", "-1/3 EV", "-1 EV", "-2 EV", "+1/3 EV", "+1 EV", "+2 EV"};
static unsigned count(void) {
    return highlight() ? sizeof(trims) / sizeof(*trims) : sizeof(turns) / sizeof(*turns);
}

static void update(uint32_t value, const char *label) {
    if (orientation() || highlight()) {
        const char *const *names = highlight() ? trims : turns;
        expect(FX_BIND_CALL, MENU_TOKEN, MENU_OP(LIST_SET));
        FxZ63Menu2ListChunk chunk;
        assert(Q.bytes == sizeof(chunk));
        memcpy(&chunk, Q.data, sizeof(chunk));
        assert(chunk.handle == ROW && chunk.total == count() && chunk.count == count());
        assert(chunk.selected == value && !chunk.reserved && !chunk.offset);
        for (unsigned i = 0; i < count(); ++i) {
            const char *expected = i == value ? label : names[i];
            assert(chunk.labels[i][0] == (i == value ? '*' : ' '));
            assert(chunk.labels[i][1] == ' ');
            for (size_t j = 0; j <= strlen(expected); ++j)
                assert(chunk.labels[i][j + 2] == expected[j]);
        }
        response(FX_OK, 0, 0, 0);
        step();
        poll();
        return;
    }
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
    if (orientation()) {
        OrientationSet set;
        assert(Q.arg[2] == ORIENTATION_SET && Q.bytes == sizeof(set));
        memcpy(&set, Q.data, sizeof(set));
        assert(set.direction == on && on <= ORIENTATION_AUTO && !set.reserved);
        OrientationStatus st = {on, ORIENTATION_READY, POSTURE_UNKNOWN, 0};
        response(FX_OK, 0, &st, sizeof(st));
        return turns[on];
    }
    if (highlight()) {
        static const int32_t amount[] = {0, -2, -6, -12, 2, 6, 12};
        HighlightSet set;
        assert(Q.arg[2] == HIGHLIGHT_SET && Q.bytes == sizeof(set));
        memcpy(&set, Q.data, sizeof(set));
        assert(on < count() && set.extra == amount[on] && !set.reserved);
        HighlightStatus st = {.extra = set.extra, .extra_max = 12, .total_max = 18,
                              .photo = HIGHLIGHT_YES, .video = HIGHLIGHT_UNKNOWN};
        response(FX_OK, 0, &st, sizeof(st));
        return trims[on];
    }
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
    assert(row.version == 2 && row.size == sizeof(row) && !row.value && row.visible && row.enabled);
    if (orientation() || highlight()) {
        assert(row.place == (highlight() ? FX_Z63_MENU_PLACE_CAT_PHOTO : FX_Z63_MENU_PLACE_CAT_VIDEO) && row.control == FX_Z63_MENU2_CONTROL_LIST);
        assert(!row.option_count && !plugin.refresh_ms && plugin.version == (highlight() ? HIGHLIGHT_VERSION : ORIENTATION_VERSION));
    } else {
        assert(row.control == FX_Z63_MENU2_CONTROL_CHOICE && row.option_count == 2);
    }
    assert(!strcmp(row.id, plugin.id) && row.place == plugin.place);
    response(FX_OK, ROW, 0, 0);
    step();
    if (orientation() || highlight()) update(0, "Off");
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
    if (!strcmp(test, "bad_choice")) {
        FxZ63Menu2Event bad = {ROW, 1, count(), 0};
        response(FX_OK, 0, &bad, sizeof(bad));
        assert(fenestra_module_entry(&api.base) != 0);
        return 0;
    }
    if (!strcmp(test, "off_idle")) {
        choose(0);
        update(0, "Off");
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
    if (orientation()) {
        OrientationStatus st = {1, ORIENTATION_READY, POSTURE_LEVEL, 0};
        if (!strcmp(test, "wrong_direction")) st.direction = ORIENTATION_180;
        if (!strcmp(test, "taken")) st.reason = ORIENTATION_TAKEN;
        if (!strcmp(test, "reserved")) st.reserved = 1;
        if (!strcmp(test, "bad_posture")) st.posture = POSTURE_UNKNOWN + 1;
        if (st.direction != 1 || st.reason || st.reserved || st.posture) {
            response(FX_OK, 0, &st, sizeof(st));
            bad = 1;
        }
    } else if (highlight() && !bad) {
        HighlightStatus st;
        memcpy(&st, ex.reply.data, sizeof(st));
        if (!strcmp(test, "wrong_offset")) st.extra = 2;
        else if (!strcmp(test, "taken")) st.reason = HIGHLIGHT_TAKEN;
        else if (!strcmp(test, "reserved")) st.reserved = 1;
        else if (!strcmp(test, "bad_photo")) st.photo = HIGHLIGHT_UNKNOWN + 1;
        else if (!strcmp(test, "bad_video")) st.video = HIGHLIGHT_UNKNOWN + 1;
        else if (!strcmp(test, "bad_limit")) st.extra_max = 1;
        if (memcmp(&st, ex.reply.data, sizeof(st))) {
            response(FX_OK, 0, &st, sizeof(st));
            bad = 1;
        }
    }
    if (!strcmp(test, "set_error")) {
        response(FX_STATE, 0, 0, 0);
        bad = 1;
    }
    step();
    if (!bad) {
        update(1, label);
        if (orientation() || highlight()) {
            choose(1); /* Already active. No second open or duplicate SET. */
            update(1, label);
            for (unsigned turn = 2; turn < count(); ++turn) {
                choose(turn);
                label = service(turn);
                step();
                update(turn, label);
            }
        }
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
