/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Clean-room streaming full-range 8-bit 4:2:2 Film FX DSP v0.3.0 for Fenestra Slot 11.
 * Zero dynamic allocation, zero floating-point, strip-height invariant across 1..PFX_ROWS.
 *
 * Focused 3-effect high-throughput pipeline per photo:
 *   1. Authentic Nikon Zf Twisted-Torus Silver-Halide Film Grain:
 *      - Clean-room 83x83 SplitMix32 + Irwin-Hall n=4 noise maps
 *      - Pre-baked seamless 512x256 twisted torus (twist_dx=192) cached across shots
 *      - Caller-supplied temporary bake scratch (reuses strip buffer -> 0 B permanent scratch)
 *      - 3 kernel sizes (Small 3x3 binomial, Medium 5x5 Gaussian, Large 9x9 two-stage 5x5->5x5)
 *        x 6 intensities (1..6) = 18 levels
 *      - Pure Y-luma only with Zf knees [32, 223] (pure black 0, pure white 255, Cb/Cr untouched)
 *   2. High-Resolution Optical Highlight Diffusion (Black Mist / Dual-Scale HDF):
 *      - Pure Y-luma Screen bloom (preserves colored light halos + skips C-plane completely!)
 *      - Compact uint8_t 16x16 cell grid, 1 row/cell Pass 1 with 0-division LUT
 *      - Skin-safe thresholds (Black Mist 172, HDF 152), pre-multiplied mist_alpha in Pass 1
 *      - Full-row & 16px-cell zero-bloom fast skip + zero-multiply linear ramp in Pass 2
 *   3. Posture-Aware Quartz 7-Segment LED Date Stamp with Amber Halation Glow:
 *      - Uses live camera RTC (FX_PHOTO_TIME) and orientation posture (0..3)
 *      - Only rows overlapping [stamp_y0, stamp_y1) need C-plane (97% of photo stays Y-only!)
 */
#ifndef PHOTOFX_DSP_H
#define PHOTOFX_DSP_H
#include <stdint.h>

#define PFX_WIDTH           6000u
#define PFX_MAX_HEIGHT      4200u
#define PFX_ROWS_YC         4u
#define PFX_ROWS_Y_ONLY     8u
#define PFX_ROWS            PFX_ROWS_Y_ONLY

/* 16x16 diffusion grid for up to 6000x4200 (4x finer than v0.2.0's 32x32 grid) */
#define PFX_MAX_GW          375u /* ceil(6000 / 16) */
#define PFX_MAX_GH          263u /* ceil(4200 / 16) */
#define PFX_MAX_WGW         188u /* ceil(PFX_MAX_GW / 2) */
#define PFX_MAX_WGH         132u /* ceil(PFX_MAX_GH / 2) */

/* Nikon Zf twisted-torus silver-halide grain geometry */
#define PFX_FG_MAP_DIM      83u
#define PFX_FG_MAP_ELEMENTS 6889u  /* 83 * 83 */
#define PFX_FG_TILE_W       512u
#define PFX_FG_TILE_H       256u
#define PFX_FG_TILE_TWIST   192u
#define PFX_FG_TILE_BYTES   (PFX_FG_TILE_W * PFX_FG_TILE_H) /* 131,072 B */
#define PFX_FG_ROW_PAD      16u
#define PFX_FG_ROW_STRIDE   (PFX_FG_TILE_W + 2u * PFX_FG_ROW_PAD) /* 544 */
#define PFX_FG_TILE_PERIOD  5u
#define PFX_FG_TILE_STEP    23u
#define PFX_FG_IDX_PERIOD   415u   /* 5 * 83 */
#define PFX_FG_BAKED_MAGIC  UINT32_C(0x5A464752) /* "ZFGR" */

/* Quartz 7-segment LED date stamp canvas */
#define PFX_DATE_W          240u
#define PFX_DATE_H          36u

enum PfxGrainLevel {
    PFX_GRAIN_OFF = 0,
    PFX_GRAIN_L1, PFX_GRAIN_L2, PFX_GRAIN_L3,
    PFX_GRAIN_L4, PFX_GRAIN_L5, PFX_GRAIN_L6,
    PFX_GRAIN_LEVEL_COUNT
};

enum PfxGrainSize {
    PFX_GRAIN_SMALL = 0,  /* 3x3 binomial */
    PFX_GRAIN_MEDIUM = 1, /* 5x5 Nikon Gaussian (default) */
    PFX_GRAIN_LARGE = 2,  /* 9x9 two-stage 5x5 -> 5x5 */
    PFX_GRAIN_SIZE_COUNT
};

enum PfxMist {
    PFX_MIST_OFF = 0,
    PFX_MIST_BLACK_SOFT,
    PFX_MIST_BLACK_STRONG,
    PFX_MIST_HDF_SOFT,
    PFX_MIST_HDF_STRONG,
    PFX_MIST_COUNT
};

enum PfxDate {
    PFX_DATE_OFF = 0,
    PFX_DATE_YYMMDD, PFX_DATE_YYYYMMDD, PFX_DATE_MMDDYY, PFX_DATE_DATETIME,
    PFX_DATE_COUNT
};

typedef struct {
    uint32_t grain_level; /* 0..6 */
    uint32_t grain_size;  /* 0..2 (Small / Medium / Large) */
    uint32_t mist;        /* 0..4 (Off / Black Soft / Black Strong / HDF Soft / HDF Strong) */
    uint32_t date;        /* 0..4 */
} PfxSettings;

typedef struct {
    uint16_t year;
    uint8_t  month, day, hour, minute, valid;
} PfxDateTime;

/* Temporary grain bake workspace (~29.5 KiB); caller supplies idle strip memory. */
typedef struct {
    int16_t  grain_map[6896];
    uint8_t  idx_lut[PFX_FG_TILE_W];
    uint32_t row_seed[PFX_FG_TILE_H];
    int16_t  raw_ring[5][PFX_FG_ROW_STRIDE];
    int16_t  mid_ring[5][PFX_FG_ROW_STRIDE];
    int16_t  twist_buf[2][PFX_FG_ROW_STRIDE];
    int16_t  out_row[PFX_FG_ROW_STRIDE];
} PfxGrainBakeScratch;

typedef struct {
    uint32_t width, height, posture, seed, next;
    uint32_t grain_level, grain_size, mist, date;
    uint32_t grain_ox, grain_oy;
    uint32_t grain_baked_magic, grain_baked_key;
    uint32_t mist_alpha;
    uint32_t cell_shift, pass1_step, pass1_offset, gw, gh, pass1_rows_seen;
    uint32_t stamp_on, stamp_mw, stamp_x0, stamp_y0, stamp_x1, stamp_y1, stamp_w, stamp_h;
    uint32_t date_ready;
    PfxDateTime dt;
    uint8_t  energy_lut[256];               /* 256 B: zero-division highlight energy curve */
    /* Persistent across shots: only rebaked when (grain_level, grain_size, hi_res) changes. */
    int8_t   grain_tile[PFX_FG_TILE_BYTES]; /* 131,072 B */
    uint8_t  core[PFX_MAX_GW * PFX_MAX_GH]; /*  98,625 B: 16x16 energy & pre-multiplied wa field */
    union {
        uint8_t wide[PFX_MAX_WGW * PFX_MAX_WGH]; /* 24,816 B: active only during pfx_finish_pass1() */
        struct {
            uint8_t mask[PFX_DATE_W * PFX_DATE_H]; /* 8,640 B: crisp 7-seg mask */
            uint8_t glow[PFX_DATE_W * PFX_DATE_H]; /* 8,640 B: blurred halation glow */
        } date;                             /* 17,280 B: active during Pass 2 */
    } u;                                    /* 24,816 B */
} PfxDsp;

_Static_assert(sizeof(PfxDsp) <= 252u * 1024u, "PhotoFX DSP state exceeds 252 KiB");

static inline uint32_t pfx_hash32(uint32_t x)
{
    x ^= x >> 16;
    x *= UINT32_C(0x7feb352d);
    x ^= x >> 15;
    x *= UINT32_C(0x846ca68b);
    x ^= x >> 16;
    return x;
}

static inline uint32_t pfx_xorshift32(uint32_t s)
{
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

static inline int32_t pfx_asr_s32(int32_t v, uint32_t shift)
{
    uint32_t u = (uint32_t)v;
    uint32_t sign = (v < 0) ? (~0u << (32u - shift)) : 0u;
    return (int32_t)((u >> shift) | sign);
}

static inline int32_t pfx_round_sym_s32(int32_t v, uint32_t shift)
{
    int32_t half = (int32_t)(1u << (shift - 1u));
    int32_t adj = (v < 0) ? -1 : 0;
    return pfx_asr_s32(v + half + adj, shift);
}

static inline int16_t pfx_clamp_s16(int32_t v)
{
    if (v < -32768) return (int16_t)-32768;
    if (v > 32767) return (int16_t)32767;
    return (int16_t)v;
}

static inline uint8_t pfx_clamp_u8(int32_t v)
{
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

/* ---- Nikon Zf Twisted-Torus Silver-Halide Grain Baker ---- */

static inline uint32_t pfx_fg_fold_seed(uint64_t seed)
{
    uint64_t x = seed ^ UINT64_C(0x9E3779B97F4A7C15);
    x = (x ^ (x >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    x = (x ^ (x >> 27)) * UINT64_C(0x94D049BB133111EB);
    x ^= (x >> 31);
    uint32_t s = (uint32_t)(x ^ (x >> 32));
    return s ? s : UINT32_C(0x12345678);
}

static inline void pfx_fg_synth_map(int16_t *dst, uint32_t seed, int32_t mul, uint32_t shift,
                                    uint32_t blend_w)
{
    uint32_t st = seed;
    int32_t half = (int32_t)(1u << (shift - 1u));
    int32_t sum = 0;

    for (uint32_t i = 0u; i < PFX_FG_MAP_ELEMENTS; ++i) {
        st += UINT32_C(0x9E3779B9);
        uint32_t z = st;
        z = (z ^ (z >> 16)) * UINT32_C(0x85EBCA6B);
        z = (z ^ (z >> 13)) * UINT32_C(0xC2B2AE35);
        z ^= (z >> 16);

        int32_t g = (int32_t)((z & 0xFFu) + ((z >> 8) & 0xFFu) +
                              ((z >> 16) & 0xFFu) + ((z >> 24) & 0xFFu)) - 510;
        int32_t scaled;
        if (g >= 0) scaled = (int32_t)(((uint32_t)(g * mul + half)) >> shift);
        else        scaled = -(int32_t)(((uint32_t)((-g) * mul + half)) >> shift);
        dst[i] = (int16_t)scaled;
        sum += scaled;
    }

    int32_t n = (int32_t)PFX_FG_MAP_ELEMENTS;
    int32_t dc = (sum >= 0) ? ((sum + (n >> 1)) / n) : -(((-sum) + (n >> 1)) / n);
    for (uint32_t i = 0u; i < PFX_FG_MAP_ELEMENTS; ++i) {
        int32_t zero_mean = (int32_t)dst[i] - dc;
        int32_t prod = (int32_t)blend_w * zero_mean;
        dst[i] = (int16_t)(uint16_t)(uint32_t)pfx_asr_s32(prod, 4u);
    }
}

static inline void pfx_fg_pad_periodic(int16_t *row, uint32_t r)
{
    for (uint32_t k = 1u; k <= r; ++k) {
        row[-(int32_t)k] = row[PFX_FG_TILE_W - k];
        row[PFX_FG_TILE_W - 1u + k] = row[k - 1u];
    }
}

static inline void pfx_fg_blur3_row(const int16_t *r0, const int16_t *r1, const int16_t *r2,
                                    int16_t *out)
{
    for (uint32_t x = 0u; x < PFX_FG_TILE_W; ++x) {
        int32_t ix = (int32_t)x;
        int32_t vl = (int32_t)r0[ix - 1] + 2 * (int32_t)r1[ix - 1] + (int32_t)r2[ix - 1];
        int32_t vc = (int32_t)r0[ix]     + 2 * (int32_t)r1[ix]     + (int32_t)r2[ix];
        int32_t vr = (int32_t)r0[ix + 1] + 2 * (int32_t)r1[ix + 1] + (int32_t)r2[ix + 1];
        out[ix] = pfx_clamp_s16(pfx_round_sym_s32(vl + 2 * vc + vr, 4u));
    }
}

static inline void pfx_fg_blur5_row(const int16_t *r0, const int16_t *r1, const int16_t *r2,
                                    const int16_t *r3, const int16_t *r4, int16_t *out)
{
    for (uint32_t x = 0u; x < PFX_FG_TILE_W; ++x) {
        int32_t ix = (int32_t)x;
        int32_t s0_m2 = r2[ix - 2], s0_m1 = r2[ix - 1], s0_0 = r2[ix],
                s0_p1 = r2[ix + 1], s0_p2 = r2[ix + 2];
        int32_t s1_m2 = (int32_t)r1[ix - 2] + (int32_t)r3[ix - 2];
        int32_t s1_m1 = (int32_t)r1[ix - 1] + (int32_t)r3[ix - 1];
        int32_t s1_0  = (int32_t)r1[ix]     + (int32_t)r3[ix];
        int32_t s1_p1 = (int32_t)r1[ix + 1] + (int32_t)r3[ix + 1];
        int32_t s1_p2 = (int32_t)r1[ix + 2] + (int32_t)r3[ix + 2];
        int32_t s2_m1 = (int32_t)r0[ix - 1] + (int32_t)r4[ix - 1];
        int32_t s2_0  = (int32_t)r0[ix]     + (int32_t)r4[ix];
        int32_t s2_p1 = (int32_t)r0[ix + 1] + (int32_t)r4[ix + 1];

        int32_t acc = 40 * s0_0
                    + 26 * (s0_m1 + s0_p1 + s1_0)
                    + 15 * (s1_m1 + s1_p1)
                    +  7 * (s0_m2 + s0_p2 + s2_0)
                    +  3 * (s1_m2 + s1_p2 + s2_m1 + s2_p1);
        out[ix] = pfx_clamp_s16(pfx_round_sym_s32(acc, 8u));
    }
}

static inline const int16_t *pfx_fg_fetch_torus_row(const int16_t *src_row, int32_t sy,
                                                    uint32_t r, PfxGrainBakeScratch *bs,
                                                    uint32_t *twist_slot)
{
    if (sy >= 0 && sy < (int32_t)PFX_FG_TILE_H) return src_row;
    uint32_t sx = (sy < 0) ? (PFX_FG_TILE_W - PFX_FG_TILE_TWIST) : PFX_FG_TILE_TWIST;
    int16_t *dst = bs->twist_buf[*twist_slot] + PFX_FG_ROW_PAD;
    *twist_slot = (*twist_slot + 1u) & 1u;

    uint32_t tail = PFX_FG_TILE_W - sx;
    for (uint32_t x = 0u; x < tail; ++x) dst[x] = src_row[x + sx];
    for (uint32_t x = 0u; x < sx; ++x)   dst[tail + x] = src_row[x];
    pfx_fg_pad_periodic(dst, r);
    return dst;
}

static inline void pfx_fg_gen_raw_row(const PfxGrainBakeScratch *bs, uint32_t ty,
                                      int16_t *dst_row, uint32_t r)
{
    const int16_t *gm_row = bs->grain_map + (uint32_t)bs->idx_lut[ty] * PFX_FG_MAP_DIM;
    uint32_t state = bs->row_seed[ty];

    for (uint32_t x = 0u; x < PFX_FG_TILE_W; x += 32u) {
        state = pfx_xorshift32(state);
        uint32_t bits = state;
        for (uint32_t b = 0u; b < 32u; ++b) {
            int16_t g = gm_row[bs->idx_lut[x + b]];
            dst_row[x + b] = (bits & 1u) ? g : (int16_t)(uint16_t)(0u - (uint16_t)g);
            bits >>= 1;
        }
    }
    if (r > 0u) pfx_fg_pad_periodic(dst_row, r);
}

static inline void pfx_fg_blur_torus_row(PfxGrainBakeScratch *bs,
                                         int16_t (*ring)[PFX_FG_ROW_STRIDE],
                                         int32_t center_lin, uint32_t center_ty,
                                         uint32_t r, int16_t *dst_row)
{
    uint32_t twist_slot = 0u;
    if (r == 1u) {
        const int16_t *a0 = pfx_fg_fetch_torus_row(
            ring[(uint32_t)(center_lin - 1 + 10) % 5u] + PFX_FG_ROW_PAD,
            (int32_t)center_ty - 1, 1u, bs, &twist_slot);
        const int16_t *a1 = ring[(uint32_t)(center_lin + 10) % 5u] + PFX_FG_ROW_PAD;
        const int16_t *a2 = pfx_fg_fetch_torus_row(
            ring[(uint32_t)(center_lin + 1 + 10) % 5u] + PFX_FG_ROW_PAD,
            (int32_t)center_ty + 1, 1u, bs, &twist_slot);
        pfx_fg_blur3_row(a0, a1, a2, dst_row);
    } else {
        const int16_t *a0 = pfx_fg_fetch_torus_row(
            ring[(uint32_t)(center_lin - 2 + 10) % 5u] + PFX_FG_ROW_PAD,
            (int32_t)center_ty - 2, 2u, bs, &twist_slot);
        const int16_t *a1 = pfx_fg_fetch_torus_row(
            ring[(uint32_t)(center_lin - 1 + 10) % 5u] + PFX_FG_ROW_PAD,
            (int32_t)center_ty - 1, 2u, bs, &twist_slot);
        const int16_t *a2 = ring[(uint32_t)(center_lin + 10) % 5u] + PFX_FG_ROW_PAD;
        const int16_t *a3 = pfx_fg_fetch_torus_row(
            ring[(uint32_t)(center_lin + 1 + 10) % 5u] + PFX_FG_ROW_PAD,
            (int32_t)center_ty + 1, 2u, bs, &twist_slot);
        const int16_t *a4 = pfx_fg_fetch_torus_row(
            ring[(uint32_t)(center_lin + 2 + 10) % 5u] + PFX_FG_ROW_PAD,
            (int32_t)center_ty + 2, 2u, bs, &twist_slot);
        pfx_fg_blur5_row(a0, a1, a2, a3, a4, dst_row);
    }
}

static inline void pfx_fg_store_s8(const int16_t *src, int8_t *dst)
{
    for (uint32_t x = 0u; x < PFX_FG_TILE_W; ++x) {
        int32_t v = src[x];
        if (v < -128) v = -128;
        if (v > 127) v = 127;
        dst[x] = (int8_t)v;
    }
}

static inline int pfx_fg_ensure_tile_ex(PfxDsp *s, PfxGrainBakeScratch *bs, int reuse_cached)
{
    static const uint8_t k_full_weights_q4[6] = { 2u, 3u, 7u, 11u, 16u, 16u };
    static const uint8_t k_full_blur_sizes[3] = { 3u, 5u, 9u };
    static const uint8_t k_red_blur_sizes[3]  = { 3u, 5u, 5u };
    static const uint8_t k_red_weights_q4[3][6] = {
        { 2u, 3u, 5u,  7u, 10u, 13u },
        { 2u, 3u, 6u,  9u, 13u, 16u },
        { 3u, 4u, 7u, 11u, 15u, 16u },
    };

    const uint32_t hi_res = (s->width >= 2400u) ? 1u : 0u;
    const uint32_t lvl = s->grain_level;
    const uint32_t sz = s->grain_size;
    const uint32_t key = (hi_res << 16) | (lvl << 8) | (sz + 1u);

    /* Fresh per-shot random torus origin shift (even when baked tile is cached!) */
    uint32_t h = pfx_hash32(s->seed ^ (key * UINT32_C(0x9e3779b1)));
    s->grain_ox = h & (PFX_FG_TILE_W - 1u);
    s->grain_oy = (h >> 16) & (PFX_FG_TILE_H - 1u);

    if (s->grain_baked_magic == PFX_FG_BAKED_MAGIC &&
        (s->grain_baked_key == key ||
         (reuse_cached && (s->grain_baked_key & 0xffffu) == (key & 0xffffu))))
        return 1;
    if (!bs) return 0;

    uint32_t blend_w, blur_size, use_map1;
    uint64_t bake_seed;
    if (hi_res) {
        blend_w   = k_full_weights_q4[lvl - 1u];
        blur_size = k_full_blur_sizes[sz];
        use_map1  = (lvl == PFX_GRAIN_L6) ? 1u : 0u;
        bake_seed = UINT64_C(0x5A35303246554C4C) ^ (uint64_t)((lvl << 8) | (sz + 1u));
    } else {
        blend_w   = k_red_weights_q4[sz][lvl - 1u];
        blur_size = k_red_blur_sizes[sz];
        use_map1  = (lvl == PFX_GRAIN_L6 && sz == PFX_GRAIN_LARGE) ? 1u : 0u;
        bake_seed = UINT64_C(0x5A35303252454431) ^ (uint64_t)((lvl << 8) | (sz + 1u));
    }

    if (use_map1) pfx_fg_synth_map(bs->grain_map, UINT32_C(0x5A384702), 21, 5u, blend_w);
    else          pfx_fg_synth_map(bs->grain_map, UINT32_C(0x5A384701),  7, 4u, blend_w);

    for (uint32_t k = 0u; k < PFX_FG_IDX_PERIOD; ++k) {
        bs->idx_lut[k] = (uint8_t)(((k / PFX_FG_TILE_PERIOD) * PFX_FG_TILE_STEP +
                                    (k % PFX_FG_TILE_PERIOD)) % PFX_FG_MAP_DIM);
    }
    for (uint32_t k = PFX_FG_IDX_PERIOD; k < PFX_FG_TILE_W; ++k)
        bs->idx_lut[k] = bs->idx_lut[k - PFX_FG_IDX_PERIOD];

    uint32_t st = pfx_fg_fold_seed(bake_seed);
    for (uint32_t y = 0u; y < PFX_FG_TILE_H; ++y) {
        bs->row_seed[y] = st;
        for (uint32_t blk = 0u; blk < (PFX_FG_TILE_W >> 5); ++blk)
            st = pfx_xorshift32(st);
    }

    uint32_t r1 = 0u, r2 = 1u;
    if (blur_size == 3u)      { r1 = 0u; r2 = 1u; }
    else if (blur_size == 5u) { r1 = 0u; r2 = 2u; }
    else                      { r1 = 2u; r2 = 2u; } /* 9x9: two-stage 5x5 -> 5x5 */

    int16_t *out_row = bs->out_row + PFX_FG_ROW_PAD;
    if (r1 == 0u) {
        int32_t raw_next = -(int32_t)r2;
        for (uint32_t oy = 0u; oy < PFX_FG_TILE_H; ++oy) {
            while (raw_next <= (int32_t)oy + (int32_t)r2) {
                uint32_t ty = (uint32_t)raw_next & (PFX_FG_TILE_H - 1u);
                int16_t *dst = bs->raw_ring[(uint32_t)(raw_next + 10) % 5u] + PFX_FG_ROW_PAD;
                pfx_fg_gen_raw_row(bs, ty, dst, r2);
                ++raw_next;
            }
            pfx_fg_blur_torus_row(bs, bs->raw_ring, (int32_t)oy, oy, r2, out_row);
            pfx_fg_store_s8(out_row, s->grain_tile + (uint32_t)oy * PFX_FG_TILE_W);
        }
    } else {
        int32_t raw_next = -(int32_t)(r1 + r2);
        int32_t mid_next = -(int32_t)r2;
        for (uint32_t oy = 0u; oy < PFX_FG_TILE_H; ++oy) {
            while (mid_next <= (int32_t)oy + (int32_t)r2) {
                while (raw_next <= mid_next + (int32_t)r1) {
                    uint32_t rty = (uint32_t)raw_next & (PFX_FG_TILE_H - 1u);
                    int16_t *rdst = bs->raw_ring[(uint32_t)(raw_next + 10) % 5u] + PFX_FG_ROW_PAD;
                    pfx_fg_gen_raw_row(bs, rty, rdst, r1);
                    ++raw_next;
                }
                uint32_t mty = (uint32_t)mid_next & (PFX_FG_TILE_H - 1u);
                int16_t *mdst = bs->mid_ring[(uint32_t)(mid_next + 10) % 5u] + PFX_FG_ROW_PAD;
                pfx_fg_blur_torus_row(bs, bs->raw_ring, mid_next, mty, r1, mdst);
                pfx_fg_pad_periodic(mdst, r2);
                ++mid_next;
            }
            pfx_fg_blur_torus_row(bs, bs->mid_ring, (int32_t)oy, oy, r2, out_row);
            pfx_fg_store_s8(out_row, s->grain_tile + (uint32_t)oy * PFX_FG_TILE_W);
        }
    }

    s->grain_baked_magic = PFX_FG_BAKED_MAGIC;
    s->grain_baked_key = key;
    return 1;
}

static inline int pfx_fg_ensure_tile(PfxDsp *s, PfxGrainBakeScratch *bs)
{
    return pfx_fg_ensure_tile_ex(s, bs, 0);
}

static inline uint8_t pfx_grain_pixel_zf(uint32_t yv, int32_t g)
{
    int32_t out_v;
    if ((uint32_t)(yv - 32u) <= 191u) {
        /* Midtone [32..223]: Zf tone curve == 64/64 = 1.0 -> zero multiply */
        out_v = (int32_t)yv + g;
    } else {
        uint32_t t = (yv < 32u) ? (yv << 1) : ((255u - yv) << 1);
        int32_t delta = pfx_asr_s32(g * (int32_t)t + 32, 6u);
        out_v = (int32_t)yv + delta;
    }
    if (out_v < 0) return 0u;
    if (out_v > 255) return 255u;
    return (uint8_t)out_v;
}

static inline void pfx_apply_grain_row(uint8_t *row_ptr, uint32_t w,
                                       const int8_t *tile, uint32_t ox, uint32_t oy,
                                       uint32_t row)
{
    const uint32_t tw_mask = PFX_FG_TILE_W - 1u;
    const uint32_t th_mask = PFX_FG_TILE_H - 1u;
    uint32_t gy = row + oy;
    const int8_t *trow = tile + (uint32_t)(gy & th_mask) * PFX_FG_TILE_W;
    uint32_t tx = (ox + ((gy >> 8) * PFX_FG_TILE_TWIST)) & tw_mask;
    uint32_t x = 0u, rem = w;
    while (rem > 0u) {
        uint32_t seg = PFX_FG_TILE_W - tx;
        if (seg > rem) seg = rem;
        uint8_t *p = row_ptr + x;
        const int8_t *g = trow + tx;
        uint32_t i = 0u;
        for (; i + 4u <= seg; i += 4u) {
            p[i + 0u] = pfx_grain_pixel_zf(p[i + 0u], g[i + 0u]);
            p[i + 1u] = pfx_grain_pixel_zf(p[i + 1u], g[i + 1u]);
            p[i + 2u] = pfx_grain_pixel_zf(p[i + 2u], g[i + 2u]);
            p[i + 3u] = pfx_grain_pixel_zf(p[i + 3u], g[i + 3u]);
        }
        for (; i < seg; ++i) p[i] = pfx_grain_pixel_zf(p[i], g[i]);
        x += seg;
        rem -= seg;
        tx = (tx + seg) & tw_mask;
    }
}

/* ---- Quartz 7-Segment LED Date Stamp Setup ---- */

static inline void pfx_date_plot(uint8_t *mask, int32_t x, int32_t y, uint8_t v)
{
    if (x >= 0 && x < (int32_t)PFX_DATE_W && y >= 0 && y < (int32_t)PFX_DATE_H) {
        uint8_t *p = &mask[(uint32_t)y * PFX_DATE_W + (uint32_t)x];
        if (v > *p) *p = v;
    }
}

static inline void pfx_date_hbar(uint8_t *mask, int32_t ox, int32_t oy, int32_t w, int32_t t)
{
    for (int32_t dy = 0; dy < t; ++dy)
        for (int32_t dx = 0; dx < w; ++dx)
            pfx_date_plot(mask, ox + dx, oy + dy, (dx == 0 || dx == w - 1) ? 180u : 255u);
}

static inline void pfx_date_vbar(uint8_t *mask, int32_t ox, int32_t oy, int32_t h, int32_t t)
{
    for (int32_t dy = 0; dy < h; ++dy)
        for (int32_t dx = 0; dx < t; ++dx)
            pfx_date_plot(mask, ox + dx, oy + dy, (dy == 0 || dy == h - 1) ? 180u : 255u);
}

static inline void pfx_date_put2(char *dst, uint32_t *pos, uint32_t v)
{
    v %= 100u;
    dst[(*pos)++] = (char)('0' + v / 10u);
    dst[(*pos)++] = (char)('0' + v % 10u);
}

static inline void pfx_date_blur(const uint8_t *src, uint8_t *dst, uint32_t mw)
{
    uint8_t row_tmp[PFX_DATE_W];
    uint8_t col_tmp[PFX_DATE_H];
    for (uint32_t y = 0u; y < PFX_DATE_H; ++y) {
        const uint8_t *sr = src + y * PFX_DATE_W;
        for (uint32_t x = 0u; x < mw; ++x) {
            uint32_t l = x > 0u ? sr[x - 1u] : sr[0u];
            uint32_t r = x + 1u < mw ? sr[x + 1u] : sr[mw - 1u];
            row_tmp[x] = (uint8_t)((l + 2u * sr[x] + r + 2u) >> 2);
        }
        uint8_t *dr = dst + y * PFX_DATE_W;
        for (uint32_t x = 0u; x < mw; ++x) dr[x] = row_tmp[x];
    }
    for (uint32_t x = 0u; x < mw; ++x) {
        for (uint32_t y = 0u; y < PFX_DATE_H; ++y) {
            uint32_t u = y > 0u ? dst[(y - 1u) * PFX_DATE_W + x] : dst[x];
            uint32_t c = dst[y * PFX_DATE_W + x];
            uint32_t d = y + 1u < PFX_DATE_H ? dst[(y + 1u) * PFX_DATE_W + x]
                                             : dst[(PFX_DATE_H - 1u) * PFX_DATE_W + x];
            col_tmp[y] = (uint8_t)((u + 2u * c + d + 2u) >> 2);
        }
        for (uint32_t y = 0u; y < PFX_DATE_H; ++y) dst[y * PFX_DATE_W + x] = col_tmp[y];
    }
}

static inline void pfx_build_date_stamp(PfxDsp *s)
{
    static const uint8_t k_seg7[10] = {
        0x3fu, 0x06u, 0x5bu, 0x4fu, 0x66u, 0x6du, 0x7du, 0x07u, 0x7fu, 0x6fu
    };
    s->stamp_on = 0u;
    s->date_ready = 1u;
    if (!s->date || s->date >= PFX_DATE_COUNT || !s->dt.valid) return;
    if (s->width < 160u || s->height < 120u) return;

    char text[20];
    uint32_t n = 0u;
    if (s->date == PFX_DATE_YYMMDD) {
        text[n++] = '\'';
        pfx_date_put2(text, &n, s->dt.year % 100u);
        text[n++] = ' '; pfx_date_put2(text, &n, s->dt.month);
        text[n++] = ' '; pfx_date_put2(text, &n, s->dt.day);
    } else if (s->date == PFX_DATE_YYYYMMDD) {
        pfx_date_put2(text, &n, s->dt.year / 100u);
        pfx_date_put2(text, &n, s->dt.year % 100u);
        text[n++] = '.'; pfx_date_put2(text, &n, s->dt.month);
        text[n++] = '.'; pfx_date_put2(text, &n, s->dt.day);
    } else if (s->date == PFX_DATE_MMDDYY) {
        pfx_date_put2(text, &n, s->dt.month);
        text[n++] = ' '; pfx_date_put2(text, &n, s->dt.day);
        text[n++] = ' '; text[n++] = '\'';
        pfx_date_put2(text, &n, s->dt.year % 100u);
    } else {
        text[n++] = '\'';
        pfx_date_put2(text, &n, s->dt.year % 100u);
        text[n++] = ' '; pfx_date_put2(text, &n, s->dt.month);
        text[n++] = ' '; pfx_date_put2(text, &n, s->dt.day);
        text[n++] = ' '; pfx_date_put2(text, &n, s->dt.hour);
        text[n++] = ':'; pfx_date_put2(text, &n, s->dt.minute);
    }

    uint8_t *mask = s->u.date.mask;
    uint8_t *glow = s->u.date.glow;
    for (uint32_t i = 0u; i < PFX_DATE_W * PFX_DATE_H; ++i) { mask[i] = 0u; glow[i] = 0u; }

    uint32_t cx = 6u;
    for (uint32_t i = 0u; i < n; ++i) {
        char ch = text[i];
        int32_t ox = (int32_t)cx;
        if (ch >= '0' && ch <= '9') {
            uint8_t seg = k_seg7[ch - '0'];
            if (cx + 16u >= PFX_DATE_W) break;
            if (seg & 0x01u) pfx_date_hbar(mask, ox + 1,  6, 11, 3);
            if (seg & 0x02u) pfx_date_vbar(mask, ox + 10, 8,  9, 3);
            if (seg & 0x04u) pfx_date_vbar(mask, ox + 10, 19, 9, 3);
            if (seg & 0x08u) pfx_date_hbar(mask, ox + 1,  27, 11, 3);
            if (seg & 0x10u) pfx_date_vbar(mask, ox + 0,  19, 9, 3);
            if (seg & 0x20u) pfx_date_vbar(mask, ox + 0,  8,  9, 3);
            if (seg & 0x40u) pfx_date_hbar(mask, ox + 1,  17, 11, 3);
            cx += 15u;
        } else if (ch == '\'') {
            if (cx + 8u >= PFX_DATE_W) break;
            pfx_date_vbar(mask, ox + 2, 6, 7, 3);
            cx += 7u;
        } else if (ch == '.') {
            if (cx + 8u >= PFX_DATE_W) break;
            pfx_date_hbar(mask, ox + 1, 27, 3, 3);
            cx += 7u;
        } else if (ch == ':') {
            if (cx + 10u >= PFX_DATE_W) break;
            pfx_date_hbar(mask, ox + 3, 12, 3, 3);
            pfx_date_hbar(mask, ox + 3, 21, 3, 3);
            cx += 9u;
        } else {
            cx += 7u;
        }
    }
    uint32_t mw = cx + 6u;
    if (mw > PFX_DATE_W) mw = PFX_DATE_W;
    s->stamp_mw = mw;

    pfx_date_blur(mask, glow, mw);
    pfx_date_blur(glow, glow, mw);
    pfx_date_blur(glow, glow, mw);

    uint32_t iw = s->width, ih = s->height;
    uint32_t rot = (s->posture == 1u || s->posture == 2u) ? 1u : 0u;
    uint32_t up_w = rot ? ih : iw;
    uint32_t up_h = rot ? iw : ih;
    uint32_t short_side = up_w < up_h ? up_w : up_h;
    uint32_t margin = (short_side * 40u) / 1000u;
    if (margin < 6u) margin = 6u;

    uint32_t dst_h = (up_h * 32u) / 1000u;
    if (dst_h < 18u) dst_h = 18u;
    if (dst_h > 144u) dst_h = 144u;
    uint32_t dst_w = (dst_h * mw) / PFX_DATE_H;
    if (dst_w + 2u * margin > up_w) {
        dst_w = up_w > 2u * margin ? up_w - 2u * margin : up_w / 2u;
        dst_h = (dst_w * PFX_DATE_H) / mw;
    }
    if (dst_w < 16u || dst_h < 12u) return;

    s->stamp_w = dst_w;
    s->stamp_h = dst_h;
    if (s->posture == 0u || s->posture >= 4u) {
        s->stamp_x0 = iw - margin - dst_w;
        s->stamp_y0 = ih - margin - dst_h;
        s->stamp_x1 = s->stamp_x0 + dst_w;
        s->stamp_y1 = s->stamp_y0 + dst_h;
    } else if (s->posture == 1u) {
        s->stamp_x0 = margin;
        s->stamp_y0 = ih - margin - dst_w;
        s->stamp_x1 = s->stamp_x0 + dst_h;
        s->stamp_y1 = s->stamp_y0 + dst_w;
    } else if (s->posture == 2u) {
        s->stamp_x0 = iw - margin - dst_h;
        s->stamp_y0 = margin;
        s->stamp_x1 = s->stamp_x0 + dst_h;
        s->stamp_y1 = s->stamp_y0 + dst_w;
    } else {
        s->stamp_x0 = margin;
        s->stamp_y0 = margin;
        s->stamp_x1 = s->stamp_x0 + dst_w;
        s->stamp_y1 = s->stamp_y0 + dst_h;
    }
    s->stamp_on = 1u;
}

/* ---- Symmetric 2D Causal+Anti-Causal 1st-Order IIR Blur (uint8_t storage, Q8 accumulator) ---- */

static inline void pfx_iir2d_pass_u8(uint8_t *grid, uint32_t gw, uint32_t gh, uint32_t pole256)
{
    uint32_t inv = 256u - pole256;
    for (uint32_t y = 0u; y < gh; ++y) {
        uint8_t *row = grid + y * gw;
        uint32_t acc = (uint32_t)row[0] << 8;
        for (uint32_t x = 1u; x < gw; ++x) {
            acc = (acc * pole256 + ((uint32_t)row[x] << 8) * inv + 128u) >> 8;
            row[x] = (uint8_t)((acc + 128u) >> 8);
        }
        acc = (uint32_t)row[gw - 1u] << 8;
        for (uint32_t x = gw - 1u; x > 0u; --x) {
            acc = (acc * pole256 + ((uint32_t)row[x - 1u] << 8) * inv + 128u) >> 8;
            row[x - 1u] = (uint8_t)((acc + 128u) >> 8);
        }
    }
    for (uint32_t x = 0u; x < gw; ++x) {
        uint32_t acc = (uint32_t)grid[x] << 8;
        for (uint32_t y = 1u; y < gh; ++y) {
            uint8_t *cell = &grid[y * gw + x];
            acc = (acc * pole256 + ((uint32_t)*cell << 8) * inv + 128u) >> 8;
            *cell = (uint8_t)((acc + 128u) >> 8);
        }
        acc = (uint32_t)grid[(gh - 1u) * gw + x] << 8;
        for (uint32_t y = gh - 1u; y > 0u; --y) {
            uint8_t *cell = &grid[(y - 1u) * gw + x];
            acc = (acc * pole256 + ((uint32_t)*cell << 8) * inv + 128u) >> 8;
            *cell = (uint8_t)((acc + 128u) >> 8);
        }
    }
}

/* ---- Public API ---- */

static inline int pfx_needs_pass1(const PfxDsp *s)
{
    return s && s->width && s->mist != PFX_MIST_OFF;
}

static inline uint32_t pfx_pass1_step(const PfxDsp *s)
{
    return (s && s->width) ? s->pass1_step : 0u;
}

static inline uint32_t pfx_pass1_first(const PfxDsp *s)
{
    return (s && s->width) ? s->pass1_offset : 0u;
}

/* Only the Date Stamp touches Cb/Cr; Mist/HDF & Zf Grain are 100% Y-only! */
static inline int pfx_needs_chroma(const PfxDsp *s)
{
    if (!s || !s->width) return 0;
    return s->stamp_on ? 1 : 0;
}

/* True only for strips overlapping the small Date Stamp bounding box (~3% of photo rows). */
static inline int pfx_range_needs_chroma(const PfxDsp *s, uint32_t first, uint32_t rows)
{
    if (!s || !s->width || !s->stamp_on || !rows) return 0;
    return (first < s->stamp_y1 && first + rows > s->stamp_y0) ? 1 : 0;
}

/* Compute optimal strip height starting at `first` so non-stamp rows use full 32-row Y-only! */
static inline uint32_t pfx_strip_rows(const PfxDsp *s, uint32_t first, int *out_need_c)
{
    if (!s || !s->width || first >= s->height) {
        if (out_need_c) *out_need_c = 0;
        return 0u;
    }
    uint32_t rem = s->height - first;
    if (!s->stamp_on || first >= s->stamp_y1) {
        if (out_need_c) *out_need_c = 0;
        return rem < PFX_ROWS_Y_ONLY ? rem : PFX_ROWS_Y_ONLY;
    }
    if (first < s->stamp_y0) {
        uint32_t until = s->stamp_y0 - first;
        uint32_t rows = until < PFX_ROWS_Y_ONLY ? until : PFX_ROWS_Y_ONLY;
        if (out_need_c) *out_need_c = 0;
        return rows < rem ? rows : rem;
    }
    uint32_t until_end = s->stamp_y1 - first;
    uint32_t rows = until_end < PFX_ROWS_YC ? until_end : PFX_ROWS_YC;
    if (out_need_c) *out_need_c = 1;
    return rows < rem ? rows : rem;
}

static inline int pfx_is_noop(const PfxDsp *s)
{
    if (!s || !s->width) return 1;
    return (!s->grain_level && !s->mist && !s->stamp_on) ? 1 : 0;
}

static inline void pfx_begin_photo(PfxDsp *s, uint32_t width, uint32_t height,
                                   uint32_t posture, uint32_t seed,
                                   PfxSettings fx, PfxDateTime dt,
                                   PfxGrainBakeScratch *bake_scratch,
                                   int is_preview)
{
    if (!s) return;
    s->width = 0u;
    if (!width || (width & 1u) || width > PFX_WIDTH || !height || height > PFX_MAX_HEIGHT ||
        fx.grain_level >= PFX_GRAIN_LEVEL_COUNT || fx.grain_size >= PFX_GRAIN_SIZE_COUNT ||
        fx.mist >= PFX_MIST_COUNT || fx.date >= PFX_DATE_COUNT) return;

    s->width = width;
    s->height = height;
    s->posture = posture;
    s->seed = seed ? seed : UINT32_C(0xc513fa01);
    s->next = 0u;
    s->grain_level = fx.grain_level;
    s->grain_size = fx.grain_size;
    s->mist = fx.mist;
    s->date = fx.date;
    s->dt = dt;
    s->stamp_on = 0u;
    s->date_ready = 0u;

    /* 16x16 cell grid when max(w, h) > 2104 (8x8 for 320..2104 so 1620x1080 preview halo
     * matches 5568x3712 relative radius while keeping gh <= PFX_MAX_GH=263; 4x4 for tiny). */
    uint32_t max_dim = width > height ? width : height;
    s->cell_shift = (max_dim > 2104u) ? 4u : ((max_dim >= 320u) ? 3u : 2u);
    uint32_t cell = 1u << s->cell_shift;
    s->pass1_step = cell;
    s->pass1_offset = (cell >> 1) < height ? (cell >> 1) : 0u;
    s->gw = (width + cell - 1u) >> s->cell_shift;
    s->gh = (height + cell - 1u) >> s->cell_shift;
    if (s->gw > PFX_MAX_GW || s->gh > PFX_MAX_GH) { s->width = 0u; return; }
    s->pass1_rows_seen = 0u;

    if (s->mist) {
        for (uint32_t i = 0u; i < s->gw * s->gh; ++i) s->core[i] = 0u;
        const int is_hdf = (s->mist == PFX_MIST_HDF_SOFT || s->mist == PFX_MIST_HDF_STRONG);
        const uint32_t thresh = is_hdf ? 152u : 172u;
        const uint32_t span = 255u - thresh;
        const uint32_t denom = span * span;
        for (uint32_t p = 0u; p < 256u; ++p) {
            if (p <= thresh) {
                s->energy_lut[p] = 0u;
            } else {
                uint32_t a = p - thresh;
                uint32_t e = (a * a * 255u + (denom >> 1)) / denom;
                s->energy_lut[p] = (uint8_t)(e > 255u ? 255u : e);
            }
        }
        switch (s->mist) {
        case PFX_MIST_BLACK_SOFT:   s->mist_alpha = 120u; break;
        case PFX_MIST_BLACK_STRONG: s->mist_alpha = 196u; break;
        case PFX_MIST_HDF_SOFT:     s->mist_alpha = 200u; break;
        case PFX_MIST_HDF_STRONG:   s->mist_alpha = 236u; break;
        default:                    s->mist_alpha = 0u;   break;
        }
    } else {
        s->mist_alpha = 0u;
    }

    if (s->grain_level && !pfx_fg_ensure_tile_ex(s, bake_scratch, is_preview)) {
        s->width = 0u;
        return;
    }

    /* Build date stamp immediately when no Pass 1 (u.wide) is needed */
    if (!s->mist && s->date) pfx_build_date_stamp(s);
}

static inline void pfx_begin_ex(PfxDsp *s, uint32_t width, uint32_t height,
                                uint32_t posture, uint32_t seed,
                                PfxSettings fx, PfxDateTime dt,
                                PfxGrainBakeScratch *bake_scratch)
{
    pfx_begin_photo(s, width, height, posture, seed, fx, dt, bake_scratch, 0);
}

static inline void pfx_begin(PfxDsp *s, uint32_t width, uint32_t height,
                             uint32_t posture, uint32_t seed, PfxSettings fx,
                             PfxGrainBakeScratch *bake_scratch)
{
    pfx_begin_ex(s, width, height, posture, seed, fx, (PfxDateTime){0}, bake_scratch);
}

static inline void pfx_pass1_rows(PfxDsp *s, const uint8_t *y,
                                  uint32_t first, uint32_t rows,
                                  uint32_t every, uint32_t stride)
{
    if (!s || !s->width || !s->mist || !y || !rows || every != s->pass1_step ||
        stride < s->width || first >= s->height) return;

    const uint32_t shift = s->cell_shift;
    const uint32_t cell = 1u << shift;
    const uint32_t gw = s->gw;
    const uint32_t x_step = (cell >= 16u) ? 4u : ((cell >= 8u) ? 2u : 1u);
    const uint8_t *lut = s->energy_lut;

    for (uint32_t i = 0u; i < rows; ++i) {
        uint32_t r = first + i * every;
        if (r >= s->height) break;
        uint32_t by = r >> shift;
        if (by >= s->gh) by = s->gh - 1u;
        const uint8_t *yr = y + i * stride;
        uint8_t *crow = s->core + by * gw;

        for (uint32_t bx = 0u; bx < gw; ++bx) {
            uint32_t x0 = bx << shift;
            uint32_t x1 = x0 + cell;
            if (x1 > s->width) x1 = s->width;
            uint32_t sum = 0u, peak = 0u, cnt = 0u;
            for (uint32_t x = x0; x < x1; x += x_step) {
                uint32_t e = lut[yr[x]];
                sum += e;
                if (e > peak) peak = e;
                ++cnt;
            }
            /* Fast zero-skip + peak-aware blend (3*avg + peak)/4 */
            if (!peak) {
                crow[bx] = 0u;
            } else {
                uint32_t avg = (cnt == 4u) ? ((sum + 2u) >> 2) : ((sum + (cnt >> 1)) / cnt);
                uint32_t val = (3u * avg + peak + 2u) >> 2;
                crow[bx] = (uint8_t)(val > 255u ? 255u : val);
            }
        }
        ++s->pass1_rows_seen;
    }
}

static inline void pfx_finish_pass1(PfxDsp *s)
{
    if (!s || !s->width) return;
    if (s->mist) {
        const uint32_t gw = s->gw, gh = s->gh;
        const int is_hdf = (s->mist == PFX_MIST_HDF_SOFT || s->mist == PFX_MIST_HDF_STRONG);
        if (is_hdf) {
            uint32_t strong = (s->mist == PFX_MIST_HDF_STRONG) ? 1u : 0u;
            uint32_t pole_c = (gw >= 240u) ? (strong ? 182u : 168u) : (strong ? 136u : 122u);
            uint32_t pole_w = (gw >= 240u) ? (strong ? 216u : 204u) : (strong ? 172u : 156u);
            uint32_t k_core = strong ? 540u : 300u;
            uint32_t k_wide = strong ? 1040u : 520u;
            uint32_t wgw = (gw + 1u) >> 1;
            uint32_t wgh = (gh + 1u) >> 1;

            pfx_iir2d_pass_u8(s->core, gw, gh, pole_c);
            for (uint32_t ky = 0u; ky < wgh; ++ky) {
                uint32_t by0 = ky << 1;
                uint32_t by1 = by0 + 1u < gh ? by0 + 1u : gh - 1u;
                for (uint32_t kx = 0u; kx < wgw; ++kx) {
                    uint32_t bx0 = kx << 1;
                    uint32_t bx1 = bx0 + 1u < gw ? bx0 + 1u : gw - 1u;
                    uint32_t v = (uint32_t)s->core[by0 * gw + bx0] + s->core[by0 * gw + bx1] +
                                 s->core[by1 * gw + bx0] + s->core[by1 * gw + bx1];
                    s->u.wide[ky * wgw + kx] = (uint8_t)((v + 2u) >> 2);
                }
            }
            pfx_iir2d_pass_u8(s->core, gw, gh, pole_c);
            pfx_iir2d_pass_u8(s->u.wide, wgw, wgh, pole_w);
            pfx_iir2d_pass_u8(s->u.wide, wgw, wgh, pole_w);

            for (uint32_t by = 0u; by < gh; ++by) {
                uint32_t ky = by >> 1;
                uint32_t kyo = ((by & 1u) == 0u) ? (ky > 0u ? ky - 1u : 0u)
                                                 : (ky + 1u < wgh ? ky + 1u : wgh - 1u);
                uint8_t *crow = s->core + by * gw;
                const uint8_t *wr0 = s->u.wide + ky * wgw;
                const uint8_t *wr1 = s->u.wide + kyo * wgw;
                for (uint32_t bx = 0u; bx < gw; ++bx) {
                    uint32_t kx = bx >> 1;
                    uint32_t kxo = ((bx & 1u) == 0u) ? (kx > 0u ? kx - 1u : 0u)
                                                     : (kx + 1u < wgw ? kx + 1u : wgw - 1u);
                    uint32_t wv = ((uint32_t)wr0[kx] * 9u + wr0[kxo] * 3u +
                                   wr1[kx] * 3u + wr1[kxo] + 8u) >> 4;
                    uint32_t raw = ((uint32_t)crow[bx] * k_core + wv * k_wide + 128u) >> 8;
                    if (!raw) {
                        crow[bx] = 0u;
                    } else {
                        uint32_t fused = (raw * 255u + ((raw + 141u) >> 1)) / (raw + 141u);
                        if (fused > 255u) fused = 255u;
                        uint32_t wa = (fused * s->mist_alpha + 128u) >> 8;
                        crow[bx] = (uint8_t)(wa > 255u ? 255u : wa);
                    }
                }
            }
        } else {
            uint32_t pole = (gw >= 240u) ? 180u : 132u;
            pfx_iir2d_pass_u8(s->core, gw, gh, pole);
            pfx_iir2d_pass_u8(s->core, gw, gh, pole);
            for (uint32_t i = 0u; i < gw * gh; ++i) {
                uint32_t c = s->core[i];
                s->core[i] = c ? (uint8_t)((c * s->mist_alpha + 128u) >> 8) : 0u;
            }
        }
    }
    if (s->date && !s->date_ready) pfx_build_date_stamp(s);
}

/* ---- Pass 2 Row Processing (Decoupled Cell-Skipped Mist + Unrolled Grain + BBox Stamp) ---- */

static inline void pfx_apply_mist_row(uint8_t *yp, uint32_t w,
                                      const uint8_t *diff_row, uint32_t gw, uint32_t shift)
{
    const uint32_t cell = 1u << shift;
    const uint32_t half = cell >> 1;

    /* Left half-cell [0 .. half): constant diff_row[0] */
    uint32_t wa0 = diff_row[0];
    uint32_t x = 0u;
    uint32_t left_end = half < w ? half : w;
    if (wa0) {
        for (; x < left_end; ++x) {
            uint32_t p = yp[x];
            yp[x] = (uint8_t)(p + ((wa0 * (255u - p) + 128u) >> 8));
        }
    } else {
        x = left_end;
    }

    /* Interior cell-center spans [half + bx*cell .. half + (bx+1)*cell): zero-bloom skip! */
    for (uint32_t bx = 0u; bx < gw && x < w; ++bx) {
        uint32_t seg = cell;
        if (x + seg > w) seg = w - x;
        uint32_t d0 = diff_row[bx];
        uint32_t d1 = diff_row[bx + 1u];
        if (d0 | d1) {
            int32_t wa_q = (int32_t)d0 << shift;
            int32_t step = (int32_t)d1 - (int32_t)d0;
            uint32_t rnd = half;
            uint8_t *dst = yp + x;
            for (uint32_t k = 0u; k < seg; ++k) {
                uint32_t wa = (uint32_t)((wa_q + (int32_t)rnd) >> shift);
                if (wa) {
                    uint32_t p = dst[k];
                    dst[k] = (uint8_t)(p + ((wa * (255u - p) + 128u) >> 8));
                }
                wa_q += step;
            }
        }
        x += seg;
    }
}

static inline void pfx_apply_stamp_row(const PfxDsp *s, uint8_t *yp, uint8_t *cp, uint32_t row)
{
    uint32_t x0 = s->stamp_x0 & ~1u;
    uint32_t x1 = (s->stamp_x1 + 1u) & ~1u;
    if (x1 > s->width) x1 = s->width;
    const uint32_t dy = row - s->stamp_y0;

    for (uint32_t x = x0; x < x1; x += 2u) {
        int32_t a = yp[x], b = yp[x + 1u];
        int32_t cb = cp ? cp[x] : 128, cr = cp ? cp[x + 1u] : 128;
        int dirty = 0;
        for (uint32_t k = 0u; k < 2u; ++k) {
            uint32_t px = x + k;
            if (px < s->stamp_x0 || px >= s->stamp_x1) continue;
            uint32_t dx = px - s->stamp_x0;
            uint32_t u_dst, v_dst;
            if (s->posture == 0u || s->posture >= 4u) {
                u_dst = dx; v_dst = dy;
            } else if (s->posture == 1u) {
                u_dst = dy; v_dst = (s->stamp_h - 1u) - dx;
            } else if (s->posture == 2u) {
                u_dst = (s->stamp_w - 1u) - dy; v_dst = dx;
            } else {
                u_dst = (s->stamp_w - 1u) - dx; v_dst = (s->stamp_h - 1u) - dy;
            }
            uint32_t sx = (u_dst * s->stamp_mw) / s->stamp_w;
            uint32_t sy = (v_dst * PFX_DATE_H) / s->stamp_h;
            if (sx >= s->stamp_mw) sx = s->stamp_mw - 1u;
            if (sy >= PFX_DATE_H) sy = PFX_DATE_H - 1u;
            uint32_t midx = sy * PFX_DATE_W + sx;
            uint32_t gm = s->u.date.glow[midx];
            uint32_t cm = s->u.date.mask[midx];
            if (gm || cm) {
                int32_t *lv = (k == 0u) ? &a : &b;
                if (gm) {
                    *lv += (int32_t)((gm * 130u) >> 8);
                    cb = (cb * (256 - (int32_t)gm / 2) + 72 * ((int32_t)gm / 2)) >> 8;
                    cr = (cr * (256 - (int32_t)gm / 2) + 232 * ((int32_t)gm / 2)) >> 8;
                }
                if (cm) {
                    *lv = (*lv * (256 - (int32_t)cm) + 245 * (int32_t)cm) >> 8;
                    cb = (cb * (256 - (int32_t)cm) + 48 * (int32_t)cm) >> 8;
                    cr = (cr * (256 - (int32_t)cm) + 224 * (int32_t)cm) >> 8;
                }
                dirty = 1;
            }
        }
        if (dirty) {
            yp[x] = pfx_clamp_u8(a);
            yp[x + 1u] = pfx_clamp_u8(b);
            if (cp) {
                cp[x] = pfx_clamp_u8(cb);
                cp[x + 1u] = pfx_clamp_u8(cr);
            }
        }
    }
}

static inline void pfx_process(PfxDsp *s, uint8_t *y, uint8_t *c,
                               uint32_t first, uint32_t rows, uint32_t stride)
{
    if (!s || !s->width || !y || first != s->next || first > s->height ||
        !rows || rows > PFX_ROWS || rows > s->height - first ||
        stride < s->width || stride > UINT32_MAX / PFX_ROWS) return;
    if (!c && pfx_range_needs_chroma(s, first, rows)) return;
    s->next += rows;

    const uint32_t w = s->width;
    const uint32_t shift = s->cell_shift;
    const uint32_t gw = s->gw, gh = s->gh;

    for (uint32_t j = 0u; j < rows; ++j) {
        const uint32_t row = first + j;
        uint8_t *yp = y + j * stride;

        /* Stage 1: Optical Highlight Diffusion (Y-only, cell-level zero-bloom skip) */
        if (s->mist) {
            uint8_t diff_row[PFX_MAX_GW + 1u];
            uint32_t y_pos = (row << 8) >> shift;
            uint32_t ry = y_pos > 128u ? y_pos - 128u : 0u;
            uint32_t gy0 = ry >> 8;
            if (gy0 >= gh) gy0 = gh - 1u;
            uint32_t gy1 = gy0 + 1u < gh ? gy0 + 1u : gh - 1u;
            uint32_t wy = ry & 255u, iwy = 256u - wy;
            const uint8_t *dr0 = s->core + gy0 * gw;
            const uint8_t *dr1 = s->core + gy1 * gw;
            uint32_t row_has_bloom = 0u;
            for (uint32_t gx = 0u; gx < gw; ++gx) {
                uint8_t v = (uint8_t)(((uint32_t)dr0[gx] * iwy + (uint32_t)dr1[gx] * wy + 128u) >> 8);
                diff_row[gx] = v;
                row_has_bloom |= v;
            }
            diff_row[gw] = diff_row[gw - 1u];
            if (row_has_bloom) pfx_apply_mist_row(yp, w, diff_row, gw, shift);
        }

        /* Stage 2: Authentic Nikon Zf Twisted-Torus Film Grain (Y-only, 4px unrolled) */
        if (s->grain_level)
            pfx_apply_grain_row(yp, w, s->grain_tile, s->grain_ox, s->grain_oy, row);

        /* Stage 3: Quartz 7-Segment LED Date Stamp (only ~3% of rows + narrow x bbox) */
        if (s->stamp_on && row >= s->stamp_y0 && row < s->stamp_y1)
            pfx_apply_stamp_row(s, yp, c ? (c + j * stride) : 0, row);
    }
}
#endif
