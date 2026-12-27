#include <assert.h>
#include <string.h>
#include "../module.c"

static FxServiceExchange ex;
static FxServiceModule api;
#define REQ ex.request
#define MENU_OP(name) ((FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_##name)
enum { MENU_TOK = 51u, ROW_ID = 7u, SCENE_TOK = 89u, CFG_TOK = 77u };
/* Core file tokens include a nonzero slot generation. */
#define CFG_FD UINT64_C(0x100000005)
static uint8_t cfg_data[Z502_CFG_BYTES];
static uint32_t cfg_len, cfg_writes, cfg_closes;

static void step(FxResult result, uint64_t value, const void *data, uint32_t bytes)
{
    uint32_t seq = REQ.sequence;
    ex.reply = (FxServiceReply){.sequence = seq, .result = result, .value = {value}, .bytes = bytes};
    if (data) memcpy(ex.reply.data, data, bytes);
    assert(!fenestra_module_entry(&api.base));
    assert(REQ.sequence == seq + 1u);
}

static void expect_call(uint64_t token, uint32_t command)
{
    assert(REQ.operation == FX_S_PLATFORM && REQ.arg[0] == FX_BIND_CALL &&
           REQ.arg[1] == token && REQ.arg[2] == command);
}

static void choose(uint32_t value)
{
    expect_call(MENU_TOK, MENU_OP(EVENT));
    FxZ63Menu2Event ev = {ROW_ID, 1u, value, 0u};
    step(FX_OK, 0, &ev, sizeof ev);
}

/* Complete the automatic save that follows a confirmed menu change. */
static void finish_write(void)
{
    expect_call(CFG_TOK, FX_FILE_OPEN);
    FxFileRequest f;
    assert(REQ.bytes == sizeof(f));
    memcpy(&f, REQ.data, sizeof(f));
    assert(f.mode == FX_FILE_WRITE_TRUNCATE && !f.handle && !f.bytes && !strcmp(f.name, "HUDDEMO.CFG"));
    step(FX_OK, CFG_FD, 0, 0);
    expect_call(CFG_TOK, FX_FILE_WRITE);
    assert(REQ.bytes == sizeof(Z502CfgWrite));
    Z502CfgWrite w;
    memcpy(&w, REQ.data, sizeof(w));
    assert(w.req.handle == CFG_FD && w.req.bytes == Z502_CFG_BYTES);
    memcpy(cfg_data, w.record, Z502_CFG_BYTES);
    cfg_len = Z502_CFG_BYTES;
    ++cfg_writes;
    step(FX_OK, Z502_CFG_BYTES, 0, 0);
    expect_call(CFG_TOK, FX_FILE_CLOSE);
    memcpy(&f, REQ.data, sizeof(f));
    assert(f.handle == CFG_FD);
    ++cfg_closes;
    step(FX_OK, 0, 0, 0);
    assert(REQ.operation == FX_S_PLATFORM && REQ.arg[0] == FX_BIND_CALL &&
           REQ.arg[1] == MENU_TOK && REQ.arg[2] == MENU_OP(EVENT));
}

static void idle_and_save(void)
{
    expect_call(MENU_TOK, MENU_OP(EVENT));
    step(FX_EMPTY, 0, 0, 0);
    finish_write();
}

static void sample(FxSceneView v)
{
    expect_call(MENU_TOK, MENU_OP(EVENT));
    step(FX_EMPTY, 0, 0, 0);
    assert(REQ.arg[1] == SCENE_TOK && REQ.arg[2] == FX_SCENE_VIEW);
    step(FX_OK, 0, &v, sizeof v);
}

static void boot(const uint8_t *saved, uint32_t saved_len)
{
    step(FX_OK, 0, 0, 0);
    assert(REQ.arg[0] == FX_BIND_OPEN && !strcmp((char *)REQ.data, "z63.menu"));
    step(FX_OK, MENU_TOK, 0, 0);
    FxZ63Menu2Row item;
    memcpy(&item, REQ.data, sizeof item);
    assert(REQ.arg[2] == MENU_OP(REGISTER) && item.place == FX_Z63_MENU_PLACE_CAT_ASSIST);
    assert(item.option_count == 2 && !item.value && !scene);
    step(FX_OK, ROW_ID, 0, 0);
    assert(REQ.arg[0] == FX_BIND_OPEN && !strcmp((char *)REQ.data, "card.files"));
    assert(REQ.arg[1] == Z502_CFG_VERSION);
    step(FX_OK, CFG_TOK, 0, 0);
    expect_call(CFG_TOK, FX_FILE_OPEN);
    FxFileRequest f;
    memcpy(&f, REQ.data, sizeof(f));
    assert(f.mode == FX_FILE_READ_ONLY && !f.handle && !f.bytes && !strcmp(f.name, "HUDDEMO.CFG"));
    if (!saved_len) {
        step(FX_EMPTY, 0, 0, 0);
        expect_call(MENU_TOK, MENU_OP(EVENT));
        return;
    }
    step(FX_OK, CFG_FD, 0, 0);
    expect_call(CFG_TOK, FX_FILE_READ);
    memcpy(&f, REQ.data, sizeof(f));
    assert(f.handle == CFG_FD && f.bytes == Z502_CFG_BYTES);
    step(FX_OK, 0, saved, saved_len);
    expect_call(CFG_TOK, FX_FILE_CLOSE);
    memcpy(&f, REQ.data, sizeof(f));
    assert(f.handle == CFG_FD);
    ++cfg_closes;
    step(FX_OK, 0, 0, 0);
    /* A saved On opens the scene before the menu is painted; no user click. */
    assert(REQ.arg[0] == FX_BIND_OPEN && !strcmp((char *)REQ.data, "camera.display.scene"));
    step(FX_OK, SCENE_TOK, 0, 0);
    expect_call(MENU_TOK, MENU_OP(UPDATE));
    FxZ63Menu2Update u;
    memcpy(&u, REQ.data, sizeof(u));
    assert(u.value == 1u);
    step(FX_OK, 0, 0, 0);
    expect_call(MENU_TOK, MENU_OP(EVENT));
}

int main(void)
{
    api.base.abi = FX_ABI; api.base.bytes = sizeof api; api.exchange = &ex;
    api.owner = 1; api.generation = 4; api.service_abi = FX_SERVICE_ABI; api.event = FX_EVENT_TICK;

    /* First boot: no file, default Off. */
    boot(0, 0);
    assert(cfg_writes == 0u);
    choose(1u);
    assert(REQ.arg[0] == FX_BIND_OPEN && !strcmp((char *)REQ.data, "camera.display.scene"));
    step(FX_OK, SCENE_TOK, 0, 0);
    expect_call(MENU_TOK, MENU_OP(UPDATE));
    step(FX_OK, 0, 0, 0);
    expect_call(MENU_TOK, MENU_OP(EVENT));
    idle_and_save();
    uint32_t v[3];
    assert(cfg_writes == 1u && z502_cfg_decode(cfg_data, cfg_len, "HUDDEMO.CFG", v) && v[0] == 1u);

    /* A waiting On redraws and saves again without opening a second scene binding. */
    choose(1u);
    expect_call(MENU_TOK, MENU_OP(UPDATE));
    step(FX_OK, 0, 0, 0);
    idle_and_save();
    assert(cfg_writes == 2u && cfg_len == Z502_CFG_BYTES);

    FxSceneView view = {.abi = FX_SCENE_ABI, .bytes = sizeof view, .width = 1024, .height = 768};
    sample(view);
    assert(REQ.arg[2] == MENU_OP(EVENT));
    view.flags = FX_SCENE_VIEW_LIVE; view.y = 42; view.w = 1024; view.h = 682;
    sample(view);
    FxSceneSubmission s;
    memcpy(&s, REQ.data, sizeof s);
    assert(REQ.arg[2] == FX_SCENE_SUBMIT && s.page == FX_SCENE_GLOBAL_PAGE && s.count == 8);
    assert(s.commands == (uintptr_t)boxes && boxes[0].scale == FX_SCENE_CLEAR_TRANSPARENT);
    assert(boxes[1].x == 102 && boxes[1].y == 110 && boxes[5].x == 480 && boxes[5].y == 381);
    step(FX_OK, 1, 0, 0);
    sample(view);
    assert(REQ.arg[2] == MENU_OP(EVENT));
    view.y = 96; view.h = 576;
    sample(view);
    assert(REQ.arg[2] == FX_SCENE_SUBMIT && boxes[1].y == 153);
    step(FX_STATE, 0, 0, 0);
    sample(view);
    assert(REQ.arg[2] == FX_SCENE_SUBMIT);
    step(FX_OK, 2, 0, 0);

    /* Off hides and closes the overlay, then persists Off. */
    choose(0u);
    assert(REQ.arg[2] == FX_SCENE_HIDE);
    step(FX_OK, 0, 0, 0);
    assert(REQ.arg[0] == FX_BIND_CLOSE && REQ.arg[1] == SCENE_TOK);
    step(FX_OK, 0, 0, 0);
    assert(!scene);
    expect_call(MENU_TOK, MENU_OP(UPDATE));
    step(FX_OK, 0, 0, 0);
    idle_and_save();
    assert(cfg_writes == 3u && z502_cfg_decode(cfg_data, cfg_len, "HUDDEMO.CFG", v) && v[0] == 0u);

    /* Re-enable then STOP while the confirmed save is pending: close scene, card.files, menu. */
    choose(1u);
    assert(REQ.arg[0] == FX_BIND_OPEN && !strcmp((char *)REQ.data, "camera.display.scene"));
    step(FX_OK, 90, 0, 0);
    api.event = FX_EVENT_STOP;
    step(FX_OK, 0, 0, 0);
    assert(REQ.arg[0] == FX_BIND_CLOSE && REQ.arg[1] == 90);
    step(FX_OK, 0, 0, 0);
    assert(REQ.arg[0] == FX_BIND_CLOSE && REQ.arg[1] == CFG_TOK);
    step(FX_OK, 0, 0, 0);
    assert(REQ.arg[0] == FX_BIND_CLOSE && REQ.arg[1] == MENU_TOK);
    step(FX_OK, 0, 0, 0);
    assert(REQ.operation == FX_S_EVENT);

    /* Reboot with a saved On: reset module RAM and exchange, keep the card record. */
    z502_cfg_encode(cfg_data, "HUDDEMO.CFG", 1u, 0u, 0u);
    cfg_len = Z502_CFG_BYTES;
    memset(&client, 0, sizeof client);
    phase = MENU; menu = scene = cfg = 0u; row = owner = generation = stopping = retries = painted = want_on = 0u;
    cfg_file = cfg_dirty = cfg_tries = cfg_failed = 0u;
    memset((void *)&view, 0, sizeof view);
    memset(&ex, 0, sizeof ex);
    api.event = FX_EVENT_TICK;
    uint32_t writes_before_reboot = cfg_writes;
    boot(cfg_data, cfg_len);
    assert(scene == SCENE_TOK && want_on == 1u && cfg_writes == writes_before_reboot);
    /* The restored overlay starts drawing from the first live view, without another click. */
    view = (FxSceneView){.abi = FX_SCENE_ABI, .bytes = sizeof view, .width = 1024, .height = 768,
                         .flags = FX_SCENE_VIEW_LIVE, .y = 42, .w = 1024, .h = 682};
    sample(view);
    assert(REQ.arg[2] == FX_SCENE_SUBMIT && boxes[0].scale == FX_SCENE_CLEAR_TRANSPARENT);
    return 0;
}
