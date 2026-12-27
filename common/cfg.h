/* Small on-card settings record for the Z50II plugins.
 *
 * Every plugin keeps its user choice in one 32-byte file under
 * <boot>:\\FENESTRA\\ through the Core "card.files" binding (relative names
 * resolve on the active boot drive). The record is little endian and checked:
 *
 *   0..7   magic "Z502CFG1"
 *   8..11  tag: FNV-1a 32 of the 8.3 filename, so a renamed copy is rejected
 *   12..15 format (1)
 *   16..27 three caller defined words
 *   28..31 CRC-32 (IEEE) over bytes 0..27
 *
 * A missing, short, torn, foreign or out-of-range record means "no saved
 * choice" and plugins start at their default (Off). Writes use OPEN with
 * FX_FILE_WRITE_TRUNCATE, one exact-length write and CLOSE; all three replies
 * must succeed before the choice counts as saved. Preserve the entire uint64_t
 * handle from OPEN through CLOSE. Its high word is the Core slot generation. */
#ifndef Z502_CFG_H
#define Z502_CFG_H
#include "fenestra_sdk.h"
#include <stdint.h>

#define Z502_CFG_BINDING "card.files"
#define Z502_CFG_VERSION 1u
#define Z502_CFG_BYTES 32u
#define Z502_CFG_FORMAT 1u

typedef struct {
    FxFileRequest req;
    uint8_t record[Z502_CFG_BYTES];
} Z502CfgWrite;
_Static_assert(sizeof(FxFileRequest) == 80u, "copied FxFileRequest ABI");
_Static_assert(sizeof(Z502CfgWrite) <= FX_SERVICE_BYTES, "cfg write fits one request");

static inline void z502_cfg_zero(void *dst, size_t n) {
    uint8_t *p = dst;
    for (size_t i = 0; i < n; ++i) p[i] = 0u;
}

static inline uint32_t z502_cfg_crc32(const uint8_t *p, uint32_t n) {
    uint32_t c = 0xffffffffu;
    for (uint32_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (uint32_t b = 0; b < 8u; ++b)
            c = (c >> 1) ^ (0xedb88320u & (uint32_t)(-(int32_t)(c & 1u)));
    }
    return ~c;
}

static inline uint32_t z502_cfg_tag(const char *stem) {
    uint32_t h = 2166136261u;
    for (; stem && *stem; ++stem) {
        h ^= (uint8_t)*stem;
        h *= 16777619u;
    }
    return h ? h : 1u;
}

static inline void z502_cfg_put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static inline uint32_t z502_cfg_get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void z502_cfg_encode(uint8_t out[Z502_CFG_BYTES], const char *stem,
                                   uint32_t v0, uint32_t v1, uint32_t v2) {
    static const char magic[8] = {'Z', '5', '0', '2', 'C', 'F', 'G', '1'};
    for (uint32_t i = 0; i < 8u; ++i) out[i] = (uint8_t)magic[i];
    z502_cfg_put32(out + 8, z502_cfg_tag(stem));
    z502_cfg_put32(out + 12, Z502_CFG_FORMAT);
    z502_cfg_put32(out + 16, v0);
    z502_cfg_put32(out + 20, v1);
    z502_cfg_put32(out + 24, v2);
    z502_cfg_put32(out + 28, z502_cfg_crc32(out, 28u));
}

static inline int z502_cfg_decode(const uint8_t *in, uint32_t bytes, const char *stem,
                                  uint32_t out[3]) {
    static const char magic[8] = {'Z', '5', '0', '2', 'C', 'F', 'G', '1'};
    if (!in || !out || bytes != Z502_CFG_BYTES) return 0;
    for (uint32_t i = 0; i < 8u; ++i)
        if (in[i] != (uint8_t)magic[i]) return 0;
    if (z502_cfg_get32(in + 8) != z502_cfg_tag(stem) ||
        z502_cfg_get32(in + 12) != Z502_CFG_FORMAT ||
        z502_cfg_get32(in + 28) != z502_cfg_crc32(in, 28u)) return 0;
    out[0] = z502_cfg_get32(in + 16);
    out[1] = z502_cfg_get32(in + 20);
    out[2] = z502_cfg_get32(in + 24);
    return 1;
}

/* Fill an FX_FILE_OPEN request name field from an 8.3 constant. */
static inline void z502_cfg_name(FxFileRequest *req, const char *file) {
    for (uint32_t i = 0; i + 1u < sizeof(req->name) && file[i]; ++i) req->name[i] = file[i];
}

#endif
