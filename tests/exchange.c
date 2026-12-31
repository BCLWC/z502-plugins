#include <assert.h>
#include <string.h>
#include "../common/plugin.h"
#include "port_orientation.h"
#include "port_highlight_metering.h"
#include "port_grid.h"
#include "port_language.h"
#include "port_power_status.h"
#include "port_module_memory.h"
#include "port_shutter_count.h"
#include "port_iso_double.h"
#include "port_face_dpad.h"
#include "port_spaf.h"
#include "port_lens_info.h"

extern int fenestra_module_entry(const FxModuleServices *);
static FxServiceExchange ex;
static FxServiceModule api;
enum { MENU_TOKEN = 51, ROW = 7, SERVICE_TOKEN = 89, CFG_TOKEN = 77 };
/* Core file tokens include a nonzero slot generation. */
#define CFG_FD UINT64_C(0x100000005)
static uint8_t cfg_data[Z502_CFG_BYTES];
static uint32_t cfg_len, cfg_writes;
static int cfg_no_bind;
static int cfg_read_close_fail, cfg_write_fail_open, cfg_write_short, cfg_write_fail, cfg_write_fail_close;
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

static void poll(void);

static void cfg_name_ok(const FxFileRequest *req) {
    for (size_t i = 0; i <= strlen(plugin.cfg); ++i) assert(req->name[i] == plugin.cfg[i]);
}

/* Answer the boot-time card.files bind/open/read/close. Leaves the next plugin request pending. */
static void cfg_read_boot(void) {
    assert(Q.arg[0] == FX_BIND_OPEN && !strcmp((const char *)Q.data, Z502_CFG_BINDING));
    if (cfg_no_bind) {
        response(FX_CAPABILITY, 0, 0, 0);
        step();
        return;
    }
    response(FX_OK, CFG_TOKEN, 0, 0);
    step();
    FxFileRequest req;
    assert(Q.arg[0] == FX_BIND_CALL && Q.arg[1] == CFG_TOKEN && Q.arg[2] == FX_FILE_OPEN);
    assert(Q.bytes == sizeof(req));
    memcpy(&req, Q.data, sizeof(req));
    assert(req.mode == FX_FILE_READ_ONLY && !req.handle && !req.bytes);
    cfg_name_ok(&req);
    if (!cfg_len) {
        response(FX_EMPTY, 0, 0, 0);
        step();
        return;
    }
    response(FX_OK, CFG_FD, 0, 0);
    step();
    assert(Q.arg[0] == FX_BIND_CALL && Q.arg[1] == CFG_TOKEN && Q.arg[2] == FX_FILE_READ);
    memcpy(&req, Q.data, sizeof(req));
    assert(req.handle == CFG_FD && req.bytes == Z502_CFG_BYTES);
    response(FX_OK, 0, cfg_data, cfg_len);
    step();
    assert(Q.arg[0] == FX_BIND_CALL && Q.arg[1] == CFG_TOKEN && Q.arg[2] == FX_FILE_CLOSE);
    memcpy(&req, Q.data, sizeof(req));
    assert(req.handle == CFG_FD);
    response(cfg_read_close_fail ? FX_IO : FX_OK, 0, 0, 0);
    cfg_read_close_fail = 0;
    step();
}

/* Answer the pending card.files write sequence; leaves the next POLL (menu EVENT) pending. */
static void cfg_write_answer(void) {
    FxFileRequest req;
    assert(Q.arg[0] == FX_BIND_CALL && Q.arg[1] == CFG_TOKEN && Q.arg[2] == FX_FILE_OPEN);
    assert(Q.bytes == sizeof(req));
    memcpy(&req, Q.data, sizeof(req));
    assert(req.mode == FX_FILE_WRITE_TRUNCATE && !req.handle && !req.bytes);
    cfg_name_ok(&req);
    if (cfg_write_fail_open) {
        cfg_write_fail_open = 0;
        response(FX_IO, 0, 0, 0);
        step();
        return;
    }
    response(FX_OK, CFG_FD, 0, 0);
    step();
    assert(Q.arg[0] == FX_BIND_CALL && Q.arg[1] == CFG_TOKEN && Q.arg[2] == FX_FILE_WRITE);
    Z502CfgWrite w;
    assert(Q.bytes == sizeof(w));
    memcpy(&w, Q.data, sizeof(w));
    assert(w.req.handle == CFG_FD && w.req.bytes == Z502_CFG_BYTES);
    if (cfg_write_short) {
        cfg_write_short = 0;
        memcpy(cfg_data, w.record, Z502_CFG_BYTES - 1u);
        cfg_len = Z502_CFG_BYTES - 1u;
        response(FX_OK, Z502_CFG_BYTES - 1u, 0, 0);
    } else if (cfg_write_fail) {
        cfg_write_fail = 0;
        response(FX_IO, 0, 0, 0);
    } else {
        memcpy(cfg_data, w.record, Z502_CFG_BYTES);
        cfg_len = Z502_CFG_BYTES;
        ++cfg_writes;
        response(FX_OK, Z502_CFG_BYTES, 0, 0);
    }
    step();
    assert(Q.arg[0] == FX_BIND_CALL && Q.arg[1] == CFG_TOKEN && Q.arg[2] == FX_FILE_CLOSE);
    memcpy(&req, Q.data, sizeof(req));
    assert(req.handle == CFG_FD);
    response(cfg_write_fail_close ? FX_IO : FX_OK, 0, 0, 0);
    cfg_write_fail_close = 0;
    step();
}

/* One idle poll round: FX_EMPTY is answered, a pending config write is served, then EVENT again. */
static void idle_step(void) {
    poll();
    response(FX_EMPTY, 0, 0, 0);
    step();
    if (Q.arg[0] == FX_BIND_CALL && Q.arg[1] == CFG_TOKEN) cfg_write_answer();
    poll();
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

static int spaf(void) {
    return !strcmp(plugin.service, FX_SPAF_SVC);
}

static int lens_info(void) {
    return !strcmp(plugin.service, FX_LENS_INFO_SVC);
}

static int is_list_plugin(void) {
    return orientation() || highlight() || spaf() || lens_info();
}

static const char *const turns[] = {"Off", "90 CW", "90 CCW", "180", "Auto"};
static const char *const trims[] = {"Off", "-1/3 EV", "-1 EV", "-2 EV", "+1/3 EV", "+1 EV", "+2 EV"};
static const char *const spaf_labels[] = {"Off", "3x3 + Dual", "1x1 + Dual", "3x3 Single", "1x1 Single"};
static const char *const lens_labels[] = {
    "Off", "Top-L (m)", "Top-R (m)", "Bot-L (m)", "Bot-R (m)",
    "Top-L (35eq/m)", "Top-R (35eq/m)", "Bot-L (35eq/m)", "Top-L (ft)", "Top-R (ft)"
};
static unsigned count(void) {
    if (highlight()) return sizeof(trims) / sizeof(*trims);
    if (spaf()) return sizeof(spaf_labels) / sizeof(*spaf_labels);
    if (lens_info()) return sizeof(lens_labels) / sizeof(*lens_labels);
    return sizeof(turns) / sizeof(*turns);
}

static void update(uint32_t value, const char *label) {
    if (is_list_plugin()) {
        const char *const *names = highlight() ? trims : (spaf() ? spaf_labels : (lens_info() ? lens_labels : turns));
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
    if (!strcmp(plugin.service, PORT_ISO_DOUBLE_SERVICE)) {
        if (on) {
            PortIsoDoubleSet s;
            assert(Q.arg[2] == PORT_ISO_DOUBLE_SET && Q.bytes == sizeof(s));
            memcpy(&s, Q.data, sizeof(s));
            assert(s.enabled == 1u && !s.reserved);
        } else assert(Q.arg[2] == PORT_ISO_DOUBLE_RESTORE && Q.bytes == 0);
        PortIsoDoubleStatus st = {
            PORT_ISO_DOUBLE_VERSION, sizeof(st), PORT_ISO_DOUBLE_READY, on, 0u, 0u, 0u, 0u
        };
        response(FX_OK, 0, &st, sizeof(st));
        return "On";
    }
    if (!strcmp(plugin.service, PORT_FACE_DPAD_SERVICE)) {
        if (on) {
            PortFaceDpadSet s;
            assert(Q.arg[2] == PORT_FACE_DPAD_SET && Q.bytes == sizeof(s));
            memcpy(&s, Q.data, sizeof(s));
            assert(s.enabled == 1u && !s.reserved);
        } else assert(Q.arg[2] == PORT_FACE_DPAD_RESTORE && Q.bytes == 0);
        PortFaceDpadStatus st = {
            PORT_FACE_DPAD_VERSION, sizeof(st), PORT_FACE_DPAD_READY, on, 0u, 0u, -1, 0u
        };
        response(FX_OK, 0, &st, sizeof(st));
        return "On";
    }
    if (spaf()) {
        static const FxSpafConfig want[] = {
            {0u, FX_SPAF_HYST_3X3, 1u, 0u},
            {1u, FX_SPAF_HYST_3X3, 1u, 0u},
            {1u, FX_SPAF_HYST_1X1, 1u, 0u},
            {1u, FX_SPAF_HYST_3X3, 0u, 0u},
            {1u, FX_SPAF_HYST_1X1, 0u, 0u},
        };
        assert(on < count());
        FxSpafStatus st = {want[on], on ? 1u : 0u, 0u, 0u, 0u, 0u, 0u};
        if (on == 0u) {
            assert(Q.arg[2] == FX_SPAF_RESTORE && Q.bytes == 0);
        } else {
            FxSpafConfig s;
            assert(Q.arg[2] == FX_SPAF_SET && Q.bytes == sizeof(s));
            memcpy(&s, Q.data, sizeof(s));
            assert(!s.reserved && s.enabled == want[on].enabled &&
                   s.hysteresis_mode == want[on].hysteresis_mode &&
                   s.dual_box == want[on].dual_box);
        }
        response(FX_OK, 0, &st, sizeof(st));
        return spaf_labels[on];
    }
    if (lens_info()) {
        static const FxLensInfoConfig want[] = {
            {0u, FX_LENS_UNIT_METERS, 0u, FX_LENS_POS_TL},
            {1u, FX_LENS_UNIT_METERS, 0u, FX_LENS_POS_TL},
            {1u, FX_LENS_UNIT_METERS, 0u, FX_LENS_POS_TR},
            {1u, FX_LENS_UNIT_METERS, 0u, FX_LENS_POS_BL},
            {1u, FX_LENS_UNIT_METERS, 0u, FX_LENS_POS_BR},
            {1u, FX_LENS_UNIT_METERS, 1u, FX_LENS_POS_TL},
            {1u, FX_LENS_UNIT_METERS, 1u, FX_LENS_POS_TR},
            {1u, FX_LENS_UNIT_METERS, 1u, FX_LENS_POS_BL},
            {1u, FX_LENS_UNIT_FEET,   0u, FX_LENS_POS_TL},
            {1u, FX_LENS_UNIT_FEET,   0u, FX_LENS_POS_TR},
        };
        assert(on < count());
        FxLensInfoStatus st = {
            FX_LENS_INFO_VERSION, sizeof(st), 0u, 0u, want[on], 500u, 0u, 1850u, 6070u, 0, 0u
        };
        if (on == 0u) {
            assert(Q.arg[2] == FX_LENS_INFO_RESTORE && Q.bytes == 0);
        } else {
            FxLensInfoConfig s;
            assert(Q.arg[2] == FX_LENS_INFO_SET && Q.bytes == sizeof(s));
            memcpy(&s, Q.data, sizeof(s));
            assert(s.enabled == want[on].enabled && s.unit == want[on].unit &&
                   s.eq35 == want[on].eq35 && s.position == want[on].position);
        }
        response(FX_OK, 0, &st, sizeof(st));
        return lens_labels[on];
    }
    assert(on && Q.bytes == 0);
    if (!strcmp(plugin.service, PORT_POWER_SERVICE)) {
        assert(Q.arg[2] == PORT_POWER_READ);
        PortPowerInfo st = {1, sizeof(st), PORT_POWER_BATTERY, 64, 0, 0, 0, 0};
        response(FX_OK, 0, &st, sizeof(st));
        return "64%";
    }
    if (!strcmp(plugin.service, PORT_SHUTTER_COUNT_SERVICE)) {
        assert(Q.arg[2] == PORT_SHUTTER_COUNT_READ);
        PortShutterCountInfo st = {
            PORT_SHUTTER_COUNT_VERSION, sizeof(st),
            PORT_SHUTTER_COUNT_FLAG_TOTAL | PORT_SHUTTER_COUNT_FLAG_MECHANICAL | PORT_SHUTTER_COUNT_FLAG_ELECTRONIC,
            0u, 12345u, 8900u, 3445u, 0u
        };
        response(FX_OK, 0, &st, sizeof(st));
        return "12345/8900";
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
    if (is_list_plugin()) {
        uint32_t want_place = highlight() ? FX_Z63_MENU_PLACE_CAT_PHOTO :
                              (spaf() ? FX_Z63_MENU_PLACE_CAT_FOCUS :
                              (lens_info() ? FX_Z63_MENU_PLACE_CAT_ASSIST : FX_Z63_MENU_PLACE_CAT_VIDEO));
        uint32_t want_ver = highlight() ? HIGHLIGHT_VERSION :
                            (spaf() ? FX_SPAF_VERSION :
                            (lens_info() ? FX_LENS_INFO_VERSION : ORIENTATION_VERSION));
        assert(row.place == want_place && row.control == FX_Z63_MENU2_CONTROL_LIST);
        assert(!row.option_count && !plugin.refresh_ms && plugin.version == want_ver);
    } else {
        assert(row.control == FX_Z63_MENU2_CONTROL_CHOICE && row.option_count == 2);
    }
    assert(!strcmp(row.id, plugin.id) && row.place == plugin.place);
    response(FX_OK, ROW, 0, 0);
    step();
    cfg_read_boot();
    uint32_t saved[3];
    int restored = cfg_len == Z502_CFG_BYTES && z502_cfg_decode(cfg_data, cfg_len, plugin.cfg, saved);
    if (restored && saved[0] >= (is_list_plugin() ? count() : 2u)) restored = 0;
    if (restored && saved[0]) {
        expect(FX_BIND_OPEN, 1, 0);
        assert(!strcmp((const char *)Q.data, plugin.service));
        response(FX_OK, SERVICE_TOKEN, 0, 0);
        step();
        const char *label = service(1);
        step();
        update(1, label);
    } else {
        if (is_list_plugin()) update(0, "Off");
        poll();
    }
    /* Restored periodic monitors are sampled at APPLY; keep their first idle
     * tick below the refresh interval so the caller still sees the EVENT poll. */
    api.time_ms = restored ? 1u : 60000u;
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
    if (!strcmp(test, "restore")) {
        z502_cfg_encode(cfg_data, plugin.cfg, 1u, 0u, 0u);
        cfg_len = Z502_CFG_BYTES;
    } else if (!strcmp(test, "corrupt")) {
        for (uint32_t i = 0; i < Z502_CFG_BYTES; ++i) cfg_data[i] = (uint8_t)(0xa5u ^ i);
        cfg_len = Z502_CFG_BYTES;
    } else if (!strcmp(test, "short_cfg")) {
        z502_cfg_encode(cfg_data, plugin.cfg, 1u, 0u, 0u);
        cfg_len = Z502_CFG_BYTES - 1u;
    } else if (!strcmp(test, "foreign_cfg")) {
        z502_cfg_encode(cfg_data, "OTHER.CFG", 1u, 0u, 0u);
        cfg_len = Z502_CFG_BYTES;
    } else if (!strcmp(test, "bad_value")) {
        z502_cfg_encode(cfg_data, plugin.cfg, 0xffffffffu, 0u, 0u);
        cfg_len = Z502_CFG_BYTES;
    }
    if (!strcmp(test, "no_cfg")) cfg_no_bind = 1;
    if (!strcmp(test, "read_close_error")) {
        z502_cfg_encode(cfg_data, plugin.cfg, 1u, 0u, 0u);
        cfg_len = Z502_CFG_BYTES;
        cfg_read_close_fail = 1;
    }
    setup();
    if (!strcmp(test, "restore") || !strcmp(test, "no_cfg") ||
        !strcmp(test, "read_close_error")) return 0;
    if (!strcmp(test, "corrupt") || !strcmp(test, "short_cfg") ||
        !strcmp(test, "foreign_cfg") || !strcmp(test, "bad_value")) {
        assert(!cfg_writes && !cfg_no_bind);
        return 0;
    }
    if (!strcmp(test, "persist")) {
        choose(1);
        expect(FX_BIND_OPEN, 1, 0);
        assert(!strcmp((const char *)Q.data, plugin.service));
        response(FX_OK, SERVICE_TOKEN, 0, 0);
        step();
        const char *label = service(1);
        step();
        update(1, label);
        response(FX_EMPTY, 0, 0, 0);
        step();
        cfg_write_answer();
        uint32_t v[3] = {0, 0, 0};
        assert(cfg_len == Z502_CFG_BYTES &&
               z502_cfg_decode(cfg_data, cfg_len, plugin.cfg, v) && v[0] == 1u);
        poll();
        choose(0);
        if (!plugin.refresh_ms) {
            (void)service(0);
            step();
        }
        expect(FX_BIND_CLOSE, SERVICE_TOKEN, 0);
        response(FX_OK, 0, 0, 0);
        step();
        update(0, "Off");
        response(FX_EMPTY, 0, 0, 0);
        step();
        cfg_write_answer();
        assert(z502_cfg_decode(cfg_data, Z502_CFG_BYTES, plugin.cfg, v) && v[0] == 0u);
        poll();
        return 0;
    }
    if (!strncmp(test, "off_", 4) && strcmp(test, "off_idle")) {
        /* Off is saved even if the service does not answer it: after the master switch went
         * off and on the binding is dead, and the next start must not turn the row on again. */
        choose(1);
        expect(FX_BIND_OPEN, 1, 0);
        response(FX_OK, SERVICE_TOKEN, 0, 0);
        step();
        const char *label = service(1);
        step();
        update(1, label);
        idle_step();
        uint32_t v[3] = {0, 0, 0};
        assert(z502_cfg_decode(cfg_data, cfg_len, plugin.cfg, v) && v[0] == 1u);
        choose(0);
        (void)service(0);
        const int refused = !strcmp(test, "off_refused");
        response(refused ? FX_STATE : !strcmp(test, "off_stale") ? FX_STALE : FX_INTERRUPTED, 0, 0, 0);
        step();
        expect(FX_BIND_CLOSE, SERVICE_TOKEN, 0);
        response(FX_OK, 0, 0, 0);
        step();
        update(0, refused ? "Off (retry)" : "Off");
        idle_step();
        assert(cfg_writes == 2u && z502_cfg_decode(cfg_data, cfg_len, plugin.cfg, v) && !v[0]);
        return 0;
    }
    if (!strncmp(test, "write_", 6)) {
        choose(1);
        expect(FX_BIND_OPEN, 1, 0);
        response(FX_OK, SERVICE_TOKEN, 0, 0);
        step();
        const char *label = service(1);
        step();
        update(1, label);
        if (!strcmp(test, "write_open")) cfg_write_fail_open = 1;
        else if (!strcmp(test, "write_short")) cfg_write_short = 1;
        else if (!strcmp(test, "write_io")) cfg_write_fail = 1;
        else if (!strcmp(test, "write_close")) cfg_write_fail_close = 1;
        else assert(0);
        idle_step(); /* first attempt fails at the injected phase, leaves EVENT pending */
        uint32_t v[3] = {0, 0, 0};
        if (!strcmp(test, "write_open") || !strcmp(test, "write_io") ||
            !strcmp(test, "write_short"))
            assert(!z502_cfg_decode(cfg_data, cfg_len, plugin.cfg, v));
        idle_step(); /* next idle tick retries and commits the complete record */
        assert(cfg_writes >= 1u && cfg_len == Z502_CFG_BYTES &&
               z502_cfg_decode(cfg_data, cfg_len, plugin.cfg, v) && v[0] == 1u);
        return 0;
    }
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
        expect(FX_BIND_CLOSE, CFG_TOKEN, 0);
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
        if (is_list_plugin()) {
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
            if (Q.arg[0] == FX_BIND_CALL && Q.arg[1] == CFG_TOKEN) cfg_write_answer();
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
            } else if (!strcmp(plugin.service, PORT_SHUTTER_COUNT_SERVICE)) {
                PortShutterCountInfo sc = {
                    PORT_SHUTTER_COUNT_VERSION, sizeof(sc),
                    PORT_SHUTTER_COUNT_FLAG_TOTAL | PORT_SHUTTER_COUNT_FLAG_MECHANICAL | PORT_SHUTTER_COUNT_FLAG_ELECTRONIC,
                    0u, 12346u, 8900u, 3446u, 0u
                };
                response(FX_OK, 0, &sc, sizeof(sc));
                label = "12346/8900";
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
