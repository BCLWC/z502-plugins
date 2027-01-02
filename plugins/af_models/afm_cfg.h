/* 176-byte AFMODEL.CFG persistence record for Z50II 5-slot dynamic AF model selection. */
#ifndef Z502_AFM_CFG_H
#define Z502_AFM_CFG_H
#include "port_af_models.h"
#include "../../common/cfg.h"

#define AFM_CFG_FILE "AFMODEL.CFG"
#define AFM_CFG_MAGIC 0x444d4641u /* "AFMD" */
#define AFM_CFG_VERSION_V1 1u
#define AFM_CFG_VERSION 2u

typedef struct {
    uint32_t magic;
    uint32_t version;
    char names[AF_MODELS_SLOTS][AF_MODELS_NAME_BYTES];
    uint32_t crc32;
    uint32_t sensitivity; /* v1: reserved (0); v2: AF_MODELS_SENS_* */
} AfmCfgRecord;

typedef struct {
    FxFileRequest req;
    AfmCfgRecord rec;
} AfmCfgWrite;

_Static_assert(sizeof(AfmCfgRecord) == 176u, "AFMODEL.CFG record size");
_Static_assert(sizeof(AfmCfgWrite) <= FX_SERVICE_BYTES, "AFMODEL.CFG fits one write");

static inline uint32_t afm_cfg_crc32_v2(const AfmCfgRecord *rec) {
    uint8_t buf[8u + AF_MODELS_SLOTS * AF_MODELS_NAME_BYTES + 4u];
    __builtin_memcpy(buf, rec, 8u + AF_MODELS_SLOTS * AF_MODELS_NAME_BYTES);
    z502_cfg_put32(buf + 8u + AF_MODELS_SLOTS * AF_MODELS_NAME_BYTES, rec->sensitivity);
    return z502_cfg_crc32(buf, (uint32_t)sizeof(buf));
}

static inline int afm_cfg_valid_name(const char *s) {
    if (!s || !s[0]) return 1; /* empty means Stock */
    if (s[0] == '.') return 0;
    uint32_t n = 0u;
    for (; n < AF_MODELS_NAME_BYTES && s[n]; ++n) {
        const unsigned char c = (unsigned char)s[n];
        if (c < 0x20u || c >= 0x7fu || c == '/' || c == '\\' || c == ':') return 0;
        if (c == '.' && n > 0u && s[n - 1u] == '.') return 0;
    }
    return n < AF_MODELS_NAME_BYTES && s[n] == '\0';
}

static inline void afm_cfg_copy(char dst[AF_MODELS_NAME_BYTES], const char *src) {
    uint32_t i = 0u;
    for (; i + 1u < AF_MODELS_NAME_BYTES && src && src[i]; ++i) dst[i] = src[i];
    for (; i < AF_MODELS_NAME_BYTES; ++i) dst[i] = '\0';
}

static inline void afm_cfg_encode(AfmCfgRecord *out,
                                  const char names[AF_MODELS_SLOTS][AF_MODELS_NAME_BYTES],
                                  uint32_t sensitivity) {
    z502_cfg_zero(out, sizeof(*out));
    out->magic = AFM_CFG_MAGIC;
    out->version = AFM_CFG_VERSION;
    for (uint32_t s = 0u; s < AF_MODELS_SLOTS; ++s) {
        if (afm_cfg_valid_name(names[s])) afm_cfg_copy(out->names[s], names[s]);
    }
    out->sensitivity = sensitivity < AF_MODELS_SENS_COUNT ? sensitivity : AF_MODELS_SENS_STOCK;
    out->crc32 = afm_cfg_crc32_v2(out);
}

static inline int afm_cfg_decode(const void *raw, uint32_t bytes,
                                 char out_names[AF_MODELS_SLOTS][AF_MODELS_NAME_BYTES],
                                 uint32_t *out_sensitivity) {
    if (!raw || bytes != sizeof(AfmCfgRecord)) return 0;
    AfmCfgRecord rec;
    __builtin_memcpy(&rec, raw, sizeof(rec));
    if (rec.magic != AFM_CFG_MAGIC) return 0;
    uint32_t sens = AF_MODELS_SENS_STOCK;
    if (rec.version == AFM_CFG_VERSION_V1) {
        if (rec.sensitivity != 0u) return 0;
        const uint32_t expect = z502_cfg_crc32((const uint8_t *)&rec, 8u + AF_MODELS_SLOTS * AF_MODELS_NAME_BYTES);
        if (rec.crc32 != expect) return 0;
    } else if (rec.version == AFM_CFG_VERSION) {
        if (rec.sensitivity >= AF_MODELS_SENS_COUNT) return 0;
        if (rec.crc32 != afm_cfg_crc32_v2(&rec)) return 0;
        sens = rec.sensitivity;
    } else {
        return 0;
    }
    for (uint32_t s = 0u; s < AF_MODELS_SLOTS; ++s) {
        rec.names[s][AF_MODELS_NAME_BYTES - 1u] = '\0';
        if (!afm_cfg_valid_name(rec.names[s])) return 0;
    }
    for (uint32_t s = 0u; s < AF_MODELS_SLOTS; ++s) afm_cfg_copy(out_names[s], rec.names[s]);
    if (out_sensitivity) *out_sensitivity = sens;
    return 1;
}
#endif
