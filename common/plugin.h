#ifndef Z502_PLUGIN_H
#define Z502_PLUGIN_H
#include "fenestra_sdk.h"
#include "port_menu.h"
#include "cfg.h"

typedef struct {
    char id[FX_Z63_MENU2_ID_BYTES], service[64];
    uint16_t title[FX_Z63_MENU2_TEXT_UTF16];
    uint16_t help[FX_Z63_MENU2_HELP_UTF16];
    uint32_t version, place, refresh_ms;
    int32_t order;
    const char *cfg; /* 8.3 settings file under A:\\FENESTRA\\ */
    uint16_t title_zh[FX_Z63_MENU2_TEXT_UTF16];
    uint16_t help_zh[FX_Z63_MENU2_HELP_UTF16];
} Plugin;

typedef uint16_t Label[FX_Z63_MENU2_OPTION_UTF16];
extern const Plugin plugin;

/* Called only after a user opt-in. Monitors may only query on enable/refresh. */
FxResult request(FxSdkClient *, const FxServiceModule *, uint64_t handle, uint32_t enable);
int decode(const FxServiceReply *, uint32_t enable, Label label);

static inline void copy_bytes(void *dst, const void *src, size_t n) {
    for (size_t i = 0; i < n; ++i) ((uint8_t *)dst)[i] = ((const uint8_t *)src)[i];
}
static inline void text(Label dst, const char *src) {
    for (size_t i = 0; i < FX_Z63_MENU2_OPTION_UTF16; ++i)
        dst[i] = (*src && i + 1u < FX_Z63_MENU2_OPTION_UTF16) ? (uint8_t)*src++ : 0u;
}
#endif
