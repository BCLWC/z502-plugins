#include <assert.h>
#include <string.h>
#include "../module.c"

static FxServiceExchange ex;
static FxServiceModule api;
#define REQ ex.request
#define MENU_OP(name) ((FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_##name)
static void step(FxResult result, uint64_t value, const void *data, uint32_t bytes)
{
    uint32_t seq = REQ.sequence;
    ex.reply = (FxServiceReply){.sequence=seq,.result=result,.value={value},.bytes=bytes};
    if (data) memcpy(ex.reply.data,data,bytes);
    assert(!fenestra_module_entry(&api.base));
    assert(REQ.sequence == seq+1);
}
static void choose(uint32_t value)
{
    assert(REQ.arg[2] == MENU_OP(EVENT));
    FxZ63Menu2Event ev = {7,1,value,0};
    step(FX_OK,0,&ev,sizeof ev);
}
static void sample(FxSceneView v)
{
    step(FX_EMPTY,0,0,0);
    assert(REQ.arg[1] == 89 && REQ.arg[2] == FX_SCENE_VIEW);
    step(FX_OK,0,&v,sizeof v);
}
int main(void)
{
    api.base.abi = FX_ABI; api.base.bytes = sizeof api; api.exchange = &ex;
    api.owner = 1; api.generation = 4; api.service_abi = FX_SERVICE_ABI; api.event = FX_EVENT_TICK;
    step(FX_OK,0,0,0);
    assert(REQ.arg[0] == FX_BIND_OPEN && !strcmp((char *)REQ.data,"z63.menu"));
    step(FX_OK,51,0,0);
    FxZ63Menu2Row item;
    memcpy(&item,REQ.data,sizeof item);
    assert(REQ.arg[2] == MENU_OP(REGISTER) && item.place == FX_Z63_MENU_PLACE_CAT_ASSIST);
    assert(item.option_count == 2 && !item.value && !scene);
    step(FX_OK,7,0,0);
    step(FX_EMPTY,0,0,0);
    choose(1);
    assert(REQ.arg[0] == FX_BIND_OPEN && !strcmp((char *)REQ.data,"camera.display.scene"));
    step(FX_OK,89,0,0);
    assert(REQ.arg[2] == MENU_OP(UPDATE));
    step(FX_OK,0,0,0);
    FxSceneView v = {.abi=FX_SCENE_ABI,.bytes=sizeof v,.width=1024,.height=768};
    sample(v);
    assert(REQ.arg[2] == MENU_OP(EVENT));
    v.flags=FX_SCENE_VIEW_LIVE; v.y=42; v.w=1024; v.h=682;
    sample(v);
    FxSceneSubmission s;
    memcpy(&s,REQ.data,sizeof s);
    assert(REQ.arg[2] == FX_SCENE_SUBMIT && s.page == FX_SCENE_GLOBAL_PAGE && s.count == 8);
    assert(s.commands == (uintptr_t)boxes && boxes[0].scale == FX_SCENE_CLEAR_TRANSPARENT);
    assert(boxes[1].x == 102 && boxes[1].y == 110 && boxes[5].x == 480 && boxes[5].y == 381);
    step(FX_OK,1,0,0);
    sample(v);
    assert(REQ.arg[2] == MENU_OP(EVENT));
    v.y = 96; v.h = 576;
    sample(v);
    assert(REQ.arg[2] == FX_SCENE_SUBMIT && boxes[1].y == 153);
    step(FX_STATE,0,0,0);
    sample(v);
    assert(REQ.arg[2] == FX_SCENE_SUBMIT);
    step(FX_OK,2,0,0);
    choose(0);
    assert(REQ.arg[2] == FX_SCENE_HIDE);
    step(FX_OK,0,0,0);
    assert(REQ.arg[0] == FX_BIND_CLOSE && REQ.arg[1] == 89);
    step(FX_OK,0,0,0);
    assert(!scene && REQ.arg[2] == MENU_OP(UPDATE));
    step(FX_OK,0,0,0);
    choose(1);
    step(FX_OK,90,0,0);
    api.event = FX_EVENT_STOP;
    step(FX_OK,0,0,0);
    assert(REQ.arg[0] == FX_BIND_CLOSE && REQ.arg[1] == 90);
    step(FX_OK,0,0,0);
    assert(REQ.arg[0] == FX_BIND_CLOSE && REQ.arg[1] == 51);
}
