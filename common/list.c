/* Explicit choice list. Index zero is Off. */
#include "plugin.h"
_Static_assert(FX_Z63_MENU2_LIST_LABEL_UTF16 >= 2 + FX_Z63_MENU2_OPTION_UTF16,
               "List label must fit the selection marker and full option");
extern const Label choices[];
extern const uint32_t choice_count;

static FxResult list_update(FxSdkClient *client, const FxServiceModule *api, uint64_t menu,
                            uint32_t row, uint32_t selected, uint32_t failed) {
    FxZ63Menu2ListChunk chunk = {0};
    if (choice_count > FX_Z63_MENU2_LIST_CHUNK || selected >= choice_count) return FX_ARGUMENT;
    chunk.handle = row;
    chunk.count = chunk.total = choice_count;
    chunk.selected = selected;
    for (uint32_t i = 0; i < choice_count; ++i) {
        chunk.labels[i][0] = i == selected ? '*' : ' ';
        chunk.labels[i][1] = ' ';
        if (!i && failed) text(chunk.labels[i] + 2, "Off (retry)");
        else copy_bytes(chunk.labels[i] + 2, choices[i], sizeof(Label));
    }
    return fx_sdk_platform(client, api, FX_BIND_CALL, menu,
                           (FX_Z63_MENU2_VERSION << 8) | FX_Z63_MENU2_LIST_SET,
                           0, &chunk, sizeof(chunk));
}

#define Z502_LIST_MENU
#include "entry.inc"
