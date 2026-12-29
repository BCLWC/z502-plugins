/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Clean-room streaming full-range 8-bit 4:2:2 Film FX DSP for Fenestra Slot 11.
 * Zero dynamic allocation, zero floating-point, strip-height invariant across 1..PFX_ROWS.
 *
 * Optical pipeline per photo:
 *   Pass 1 (only when mist != 0): subsampled Y-only reads via pfx_pass1_rows() ->
 *          pfx_finish_pass1() builds dual-scale IIR diffusion field in core[].
 *   Pass 2 (rows 0..height-1 in strips of 1..PFX_ROWS):
 *          1. Optical Diffusion (pre-interpolated row LUT, White/Black Mist, Dual-Scale HDF)
 *          2. Procedural Random Light Leak (16px anchor 2D cubic B-spline Screen + warm chroma)
 *          3. Optical Vignette
 *          4. Multi-Scale Silver-Salt Film Grain (zero-div 1x1 + 2x2 + 4x4 clumps, H&D curve)
 *          5. Posture-Aware Quartz 7-Segment LED Date Stamp with Halation Glow
 *          6. Orientation-Aware Print Border (White / Polaroid / Black)
 *
 * Chroma skip: when only B&W grain is enabled (!pfx_needs_chroma(s)), c may be NULL.
 */
#ifndef PHOTOFX_DSP_H
#define PHOTOFX_DSP_H
#include <stdint.h>

#define PFX_WIDTH       6000u
#define PFX_ROWS        8u
#define PFX_MAX_GW      188u /* ceil(6000 / 32) */
#define PFX_MAX_GH      125u /* ceil(4000 / 32) */
#define PFX_MAX_WGW     94u  /* ceil(PFX_MAX_GW / 2) */
#define PFX_MAX_WGH     63u  /* ceil(PFX_MAX_GH / 2) */
#define PFX_LEAK_GW     65u
#define PFX_LEAK_GH     45u
#define PFX_LEAK_NODES  (PFX_LEAK_GW * PFX_LEAK_GH) /* 2925 */
#define PFX_LEAK_ANC_MAX ((PFX_WIDTH >> 4) + 2u)    /* 377 anchors @ 16px */
#define PFX_DATE_W      240u
#define PFX_DATE_H      36u
#define PFX_GRAIN_MASK  511u
#define PFX_GRAIN_SIZE  528u

enum PfxMist {
    PFX_MIST_OFF = 0,
    PFX_MIST_WHITE_25, PFX_MIST_WHITE_50, PFX_MIST_WHITE_100,
    PFX_MIST_BLACK_25, PFX_MIST_BLACK_50, PFX_MIST_BLACK_100,
    PFX_MIST_HDF_LO,   PFX_MIST_HDF_MD,   PFX_MIST_HDF_HI,
    PFX_MIST_COUNT
};

enum PfxGrain {
    PFX_GRAIN_OFF = 0,
    PFX_GRAIN_CNEG_LO, PFX_GRAIN_CNEG_MD, PFX_GRAIN_CNEG_HI,
    PFX_GRAIN_BW_LO,   PFX_GRAIN_BW_MD,   PFX_GRAIN_BW_HI,
    PFX_GRAIN_COUNT
};

enum PfxLeak {
    PFX_LEAK_OFF = 0,
    PFX_LEAK_SOFT, PFX_LEAK_MED, PFX_LEAK_HIGH, PFX_LEAK_RETRO,
    PFX_LEAK_COUNT
};

enum PfxDate {
    PFX_DATE_OFF = 0,
    PFX_DATE_YYMMDD, PFX_DATE_YYYYMMDD, PFX_DATE_MMDDYY, PFX_DATE_DATETIME,
    PFX_DATE_COUNT
};

enum PfxVignette {
    PFX_VIG_OFF = 0, PFX_VIG_MILD, PFX_VIG_STRONG, PFX_VIG_COUNT
};

enum PfxBorder {
    PFX_BORDER_OFF = 0, PFX_BORDER_WHITE, PFX_BORDER_POLAROID, PFX_BORDER_BLACK,
    PFX_BORDER_COUNT
};

typedef struct {
    uint32_t grain;    /* 0..6 */
    uint32_t mist;     /* 0..9 */
    uint32_t vignette; /* 0..2 */
    uint32_t border;   /* 0..3 */
    uint32_t leak;     /* 0..4 */
    uint32_t date;     /* 0..4 */
} PfxSettings;

typedef struct {
    uint16_t year;
    uint8_t  month, day, hour, minute, valid;
} PfxDateTime;

typedef struct {
    uint8_t  ly[PFX_LEAK_NODES];
    int8_t   scb[PFX_LEAK_NODES];
    int8_t   scr[PFX_LEAK_NODES];
    uint8_t  row_nz[PFX_LEAK_GH];
    uint16_t y_min, y_max;
} PfxLeakGrid;

typedef struct {
    uint32_t width, height, posture, seed, next;
    uint32_t mist, grain, leak, date, border;
    uint32_t falloff, mist_alpha;
    uint32_t cell_shift, pass1_step, gw, gh, pass1_rows_seen;
    uint32_t left, right, top, bottom, paper;
    uint32_t stamp_on, stamp_mw, stamp_x0, stamp_y0, stamp_x1, stamp_y1, stamp_w, stamp_h;
    uint32_t grain_hi_res, grain_do_uv;
    uint32_t leak_on;
    uint32_t date_ready;
    uint32_t leak_step_q16;
    PfxDateTime dt;
    uint8_t  x2[PFX_WIDTH / 2u];
    int8_t   grain_tile[PFX_GRAIN_SIZE];
    uint8_t  hd_luma[64];
    uint8_t  hd_chroma[64];
    PfxLeakGrid leak_grid;
    uint16_t core[PFX_MAX_GW * PFX_MAX_GH]; /* 47,000 B: energy & final bloom field */
    union {
        uint16_t wide[PFX_MAX_WGW * PFX_MAX_WGH]; /* 11,844 B: HDF wide veil during Pass 1 */
        struct {
            uint8_t mask[PFX_DATE_W * PFX_DATE_H]; /* 8,640 B: crisp 7-seg mask */
            uint8_t glow[PFX_DATE_W * PFX_DATE_H]; /* 8,640 B: blurred halation glow */
        } date;
    } u; /* 17,280 B */
} PfxDsp;

_Static_assert(sizeof(PfxDsp) <= 84u * 1024u, "PhotoFX filter state exceeds 84 KiB");

static inline uint32_t pfx_hash32(uint32_t x)
{
    x ^= x >> 16;
    x *= UINT32_C(0x7feb352d);
    x ^= x >> 15;
    x *= UINT32_C(0x846ca68b);
    x ^= x >> 16;
    return x;
}

static inline uint32_t pfx_xorshift(uint32_t *rng)
{
    uint32_t v = *rng ? *rng : UINT32_C(0xc513fa01);
    v ^= v << 13;
    v ^= v >> 17;
    v ^= v << 5;
    *rng = v;
    return v;
}

static inline int32_t pfx_clamp_i32(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline uint8_t pfx_clamp_u8(int32_t v)
{
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static inline uint32_t pfx_axis2(uint32_t at, uint32_t n)
{
    uint32_t t = 2u * at + 1u;
    uint32_t d = (t > n) ? t - n : n - t;
    uint64_t size2 = (uint64_t)n * n;
    return (uint32_t)(((uint64_t)d * d * 255u + size2 / 2u) / size2);
}

static inline uint32_t pfx_isqrt32(uint32_t n)
{
    uint32_t res = 0u, bit = UINT32_C(1) << 30;
    while (bit > n) bit >>= 2;
    while (bit) {
        if (n >= res + bit) { n -= res + bit; res = (res >> 1) + bit; }
        else res >>= 1;
        bit >>= 2;
    }
    return res;
}

static inline int32_t pfx_sin_q10(int32_t idx)
{
    static const uint16_t k_sin[65] = {
           0,   25,   50,   75,  100,  125,  150,  175,  200,  224,  249,  273,  297,
         321,  345,  369,  392,  415,  438,  460,  483,  505,  527,  548,  569,  590,
         610,  630,  650,  669,  688,  706,  724,  742,  759,  775,  791,  807,  822,
         837,  851,  865,  878,  891,  903,  915,  926,  936,  946,  955,  964,  972,
         980,  987,  993,  999, 1004, 1009, 1013, 1016, 1019, 1021, 1023, 1024, 1024
    };
    uint32_t q = (uint32_t)idx & 255u;
    if (q <= 64u)  return (int32_t)k_sin[q];
    if (q <= 128u) return (int32_t)k_sin[128u - q];
    if (q <= 192u) return -(int32_t)k_sin[q - 128u];
    return -(int32_t)k_sin[256u - q];
}

/* ---- Silver-Salt Film Grain Setup ---- */
static inline void pfx_init_grain(PfxDsp *s)
{
    static const uint8_t k_hd_luma[64] = {
          0,   6,  15,  28,  45,  65,  86, 108, 130, 152, 172, 190, 206, 220, 232, 241,
        248, 252, 255, 255, 254, 251, 247, 242, 236, 229, 221, 213, 205, 196, 187, 178,
        169, 160, 151, 142, 133, 124, 115, 106,  97,  88,  79,  71,  63,  55,  48,  41,
         35,  29,  24,  19,  15,  11,   8,   6,   4,   2,   1,   1,   0,   0,   0,   0
    };
    static const uint8_t k_hd_chroma[64] = {
          0,   8,  18,  32,  50,  70,  92, 114, 136, 156, 176, 194, 210, 224, 235, 243,
        249, 253, 255, 254, 252, 248, 242, 235, 226, 217, 206, 195, 184, 172, 160, 148,
        136, 124, 113, 102,  92,  82,  73,  65,  57,  50,  44,  38,  33,  28,  24,  20,
         16,  13,  10,   8,   6,   4,   3,   2,   1,   1,   0,   0,   0,   0,   0,   0
    };
    s->grain_hi_res = (s->width >= 2400u) ? 1u : 0u;
    uint32_t amp = 0u, uv_amp = 0u;
    switch (s->grain) {
    case PFX_GRAIN_CNEG_LO: amp = s->grain_hi_res ? 16u : 14u; uv_amp = 6u;  break;
    case PFX_GRAIN_CNEG_MD: amp = s->grain_hi_res ? 28u : 24u; uv_amp = 10u; break;
    case PFX_GRAIN_CNEG_HI: amp = s->grain_hi_res ? 42u : 36u; uv_amp = 14u; break;
    case PFX_GRAIN_BW_LO:   amp = s->grain_hi_res ? 20u : 17u; uv_amp = 0u;  break;
    case PFX_GRAIN_BW_MD:   amp = s->grain_hi_res ? 34u : 28u; uv_amp = 0u;  break;
    case PFX_GRAIN_BW_HI:   amp = s->grain_hi_res ? 50u : 42u; uv_amp = 0u;  break;
    default: return;
    }
    s->grain_do_uv = (uv_amp != 0u) ? 1u : 0u;
    for (uint32_t i = 0u; i < 64u; ++i) {
        s->hd_luma[i]   = (uint8_t)(((uint32_t)k_hd_luma[i] * amp + 128u) >> 8);
        s->hd_chroma[i] = (uint8_t)(((uint32_t)k_hd_chroma[i] * uv_amp + 128u) >> 8);
    }
    /* Zero-mean approximate-Gaussian tile via sum of 3 uniform bytes (*85 >> 8 ~ /3) */
    uint32_t rng = pfx_hash32(s->seed ^ UINT32_C(0x51a7c3d9));
    for (uint32_t i = 0u; i < 512u; ++i) {
        uint32_t r = pfx_xorshift(&rng);
        int32_t g = (int32_t)(r & 255u) + (int32_t)((r >> 8) & 255u) + (int32_t)((r >> 16) & 255u) - 384;
        g = (g * 85) >> 8;
        s->grain_tile[i] = (int8_t)pfx_clamp_i32(g, -127, 127);
    }
    for (uint32_t i = 0u; i < (PFX_GRAIN_SIZE - 512u); ++i)
        s->grain_tile[512u + i] = s->grain_tile[i];
}

/* ---- Procedural Random Light Leak Setup (65x45 grid) ---- */
typedef struct {
    int32_t cx, cy;
    int32_t rx, ry;
    int32_t cos_a, sin_a;
    int32_t gain;
    int32_t dcb, dcr;
} PfxLobe;

static inline void pfx_init_leak(PfxDsp *s)
{
    s->leak_on = 0u;
    if (!s->leak || s->leak >= PFX_LEAK_COUNT || s->width < 16u || s->height < 16u) return;

    uint32_t rng = pfx_hash32(s->seed ^ (s->leak * UINT32_C(0x9e3779b9)) ^ UINT32_C(0x4c45414b));
    uint32_t strength_q8 = 0u;
    int32_t retro = 0;
    switch (s->leak) {
    case PFX_LEAK_SOFT:  strength_q8 = 108u; break;
    case PFX_LEAK_MED:   strength_q8 = 164u; break;
    case PFX_LEAK_HIGH:  strength_q8 = 224u; break;
    case PFX_LEAK_RETRO: strength_q8 = 186u; retro = 1; break;
    default: return;
    }

    uint32_t edge = pfx_xorshift(&rng) & 3u;
    uint32_t lobe_count = 2u + (pfx_xorshift(&rng) & 1u);
    PfxLobe lobes[3];

    for (uint32_t l = 0u; l < lobe_count; ++l) {
        PfxLobe *lb = &lobes[l];
        int32_t pos = (int32_t)(pfx_xorshift(&rng) % 768u) + 128;
        int32_t inset = (int32_t)(pfx_xorshift(&rng) % 140u) - 40;
        if (edge == 0u)      { lb->cx = inset;        lb->cy = pos; }
        else if (edge == 1u) { lb->cx = 1024 - inset; lb->cy = pos; }
        else if (edge == 2u) { lb->cx = pos;          lb->cy = inset; }
        else                 { lb->cx = pos;          lb->cy = 1024 - inset; }
        if (l == 2u) {
            lb->cx = 1024 - lb->cx;
            lb->cy = (lb->cy + 360) & 1023;
        }
        int32_t ang = (int32_t)(pfx_xorshift(&rng) & 255u);
        lb->cos_a = pfx_sin_q10(ang + 64);
        lb->sin_a = pfx_sin_q10(ang);
        lb->rx = 180 + (int32_t)(pfx_xorshift(&rng) % 240u);
        lb->ry = 280 + (int32_t)(pfx_xorshift(&rng) % 340u);
        lb->gain = (int32_t)((strength_q8 * (l == 0u ? 256u : (l == 1u ? 184u : 132u))) >> 8);
        if (retro && l == 1u)      { lb->dcb = 16;  lb->dcr = 58; }
        else if (retro && l == 2u) { lb->dcb = -10; lb->dcr = 40; }
        else if (l == 0u)          { lb->dcb = -54; lb->dcr = 74; }
        else                       { lb->dcb = -48; lb->dcr = 48; }
    }

    PfxLeakGrid *g = &s->leak_grid;
    uint16_t ymin = PFX_LEAK_GH, ymax = 0u;
    for (uint32_t gy = 0u; gy < PFX_LEAK_GH; ++gy) {
        int32_t vn = (int32_t)((gy * 1024u) / (PFX_LEAK_GH - 1u));
        uint8_t nz = 0u;
        for (uint32_t gx = 0u; gx < PFX_LEAK_GW; ++gx) {
            int32_t un = (int32_t)((gx * 1024u) / (PFX_LEAK_GW - 1u));
            int32_t sum_y = 0, sum_cb = 0, sum_cr = 0;
            for (uint32_t l = 0u; l < lobe_count; ++l) {
                const PfxLobe *lb = &lobes[l];
                int32_t du = un - lb->cx;
                int32_t dv = vn - lb->cy;
                int32_t ru = (du * lb->cos_a - dv * lb->sin_a) >> 10;
                int32_t rv = (du * lb->sin_a + dv * lb->cos_a) >> 10;
                int32_t su = (ru * 256) / lb->rx;
                int32_t sv = (rv * 256) / lb->ry;
                uint32_t d2 = (uint32_t)(su * su + sv * sv);
                if (d2 >= 65536u) continue;
                uint32_t d = pfx_isqrt32(d2);
                uint32_t fall = 256u - d;
                uint32_t w = (fall * fall) >> 8;
                w = (w * fall) >> 8;
                int32_t contrib = (int32_t)((w * (uint32_t)lb->gain) >> 8);
                if (contrib > 0) {
                    sum_y  += contrib;
                    sum_cb += (contrib * lb->dcb) >> 8;
                    sum_cr += (contrib * lb->dcr) >> 8;
                }
            }
            uint32_t idx = gy * PFX_LEAK_GW + gx;
            if (sum_y > 220) sum_y = 220;
            g->ly[idx]  = (uint8_t)sum_y;
            g->scb[idx] = (int8_t)pfx_clamp_i32(sum_cb, -96, 96);
            g->scr[idx] = (int8_t)pfx_clamp_i32(sum_cr, -96, 96);
            if (sum_y >= 2) nz = 1u;
        }
        g->row_nz[gy] = nz;
        if (nz) {
            if (gy < ymin) ymin = (uint16_t)gy;
            if (gy > ymax) ymax = (uint16_t)gy;
        }
    }

    if (ymin <= ymax) {
        uint32_t r0 = ymin > 2u ? ymin - 2u : 0u;
        uint32_t r1 = ymax + 2u < PFX_LEAK_GH ? ymax + 2u : PFX_LEAK_GH - 1u;
        g->y_min = (uint16_t)((r0 * s->height) / (PFX_LEAK_GH - 1u));
        g->y_max = (uint16_t)(((r1 * s->height) + (PFX_LEAK_GH - 2u)) / (PFX_LEAK_GH - 1u));
        if (g->y_max >= s->height) g->y_max = (uint16_t)(s->height - 1u);
        s->leak_step_q16 = (uint32_t)(((uint64_t)(PFX_LEAK_GW - 1u) << 20) / (s->width > 1u ? s->width - 1u : 1u));
        s->leak_on = 1u;
    }
}

/* Evaluate 2D cubic B-spline row into 16-pixel anchors (0 divisions in anchor loop) */
static inline void pfx_leak_eval_row(const PfxDsp *s, const uint32_t lgy[4], const int32_t lw[4],
                                     uint8_t *anc_ly, int8_t *anc_cb, int8_t *anc_cr)
{
    const PfxLeakGrid *lg = &s->leak_grid;
    int16_t knot_ly[PFX_LEAK_GW], knot_cb[PFX_LEAK_GW], knot_cr[PFX_LEAK_GW];
    const uint32_t b0 = lgy[0] * PFX_LEAK_GW, b1 = lgy[1] * PFX_LEAK_GW;
    const uint32_t b2 = lgy[2] * PFX_LEAK_GW, b3 = lgy[3] * PFX_LEAK_GW;
    const int32_t w0 = lw[0], w1 = lw[1], w2 = lw[2], w3 = lw[3];

    for (uint32_t gx = 0u; gx < PFX_LEAK_GW; ++gx) {
        knot_ly[gx] = (int16_t)((w0 * lg->ly[b0 + gx]  + w1 * lg->ly[b1 + gx] +
                                 w2 * lg->ly[b2 + gx]  + w3 * lg->ly[b3 + gx]) >> 8);
        knot_cb[gx] = (int16_t)((w0 * lg->scb[b0 + gx] + w1 * lg->scb[b1 + gx] +
                                 w2 * lg->scb[b2 + gx] + w3 * lg->scb[b3 + gx]) >> 8);
        knot_cr[gx] = (int16_t)((w0 * lg->scr[b0 + gx] + w1 * lg->scr[b1 + gx] +
                                 w2 * lg->scr[b2 + gx] + w3 * lg->scr[b3 + gx]) >> 8);
    }

    const uint32_t n_anc = ((s->width + 15u) >> 4) + 1u;
    const uint32_t max_pos = (PFX_LEAK_GW - 1u) << 16;
    const uint32_t step = s->leak_step_q16;
    uint32_t pos = 0u;
    for (uint32_t a = 0u; a < n_anc; ++a) {
        uint32_t p = pos < max_pos ? pos : max_pos;
        int32_t ix = (int32_t)(p >> 16);
        int32_t tx = (int32_t)((p >> 8) & 255u);
        int32_t tx2 = (tx * tx) >> 8;
        int32_t tx3 = (tx2 * tx) >> 8;
        int32_t kw0 = pfx_clamp_i32(((256 - 3 * tx + 3 * tx2 - tx3) * 43) >> 8, 0, 256);
        int32_t kw1 = pfx_clamp_i32(((1024 - 6 * tx2 + 3 * tx3) * 43) >> 8, 0, 256);
        int32_t kw2 = pfx_clamp_i32(((256 + 3 * tx + 3 * tx2 - 3 * tx3) * 43) >> 8, 0, 256);
        int32_t kw3 = pfx_clamp_i32(256 - kw0 - kw1 - kw2, 0, 256);
        uint32_t x0 = ix > 0 ? (uint32_t)(ix - 1) : 0u;
        uint32_t x1 = (uint32_t)ix;
        uint32_t x2 = ix + 1 < (int32_t)PFX_LEAK_GW ? (uint32_t)(ix + 1) : PFX_LEAK_GW - 1u;
        uint32_t x3 = ix + 2 < (int32_t)PFX_LEAK_GW ? (uint32_t)(ix + 2) : PFX_LEAK_GW - 1u;
        int32_t ly_v = (kw0 * knot_ly[x0] + kw1 * knot_ly[x1] + kw2 * knot_ly[x2] + kw3 * knot_ly[x3]) >> 8;
        int32_t cb_v = (kw0 * knot_cb[x0] + kw1 * knot_cb[x1] + kw2 * knot_cb[x2] + kw3 * knot_cb[x3]) >> 8;
        int32_t cr_v = (kw0 * knot_cr[x0] + kw1 * knot_cr[x1] + kw2 * knot_cr[x2] + kw3 * knot_cr[x3]) >> 8;
        anc_ly[a] = (uint8_t)pfx_clamp_i32(ly_v, 0, 220);
        anc_cb[a] = (int8_t)pfx_clamp_i32(cb_v, -96, 96);
        anc_cr[a] = (int8_t)pfx_clamp_i32(cr_v, -96, 96);
        pos += step;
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
            uint32_t d = y + 1u < PFX_DATE_H ? dst[(y + 1u) * PFX_DATE_W + x] : dst[(PFX_DATE_H - 1u) * PFX_DATE_W + x];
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

    uint32_t iw = s->right > s->left ? s->right - s->left : 0u;
    uint32_t ih = s->bottom > s->top ? s->bottom - s->top : 0u;
    if (iw < 160u || ih < 120u) return;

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
        s->stamp_x0 = s->right - margin - dst_w;
        s->stamp_y0 = s->bottom - margin - dst_h;
        s->stamp_x1 = s->stamp_x0 + dst_w;
        s->stamp_y1 = s->stamp_y0 + dst_h;
    } else if (s->posture == 1u) {
        s->stamp_x0 = s->left + margin;
        s->stamp_y0 = s->bottom - margin - dst_w;
        s->stamp_x1 = s->stamp_x0 + dst_h;
        s->stamp_y1 = s->stamp_y0 + dst_w;
    } else if (s->posture == 2u) {
        s->stamp_x0 = s->right - margin - dst_h;
        s->stamp_y0 = s->top + margin;
        s->stamp_x1 = s->stamp_x0 + dst_h;
        s->stamp_y1 = s->stamp_y0 + dst_w;
    } else {
        s->stamp_x0 = s->left + margin;
        s->stamp_y0 = s->top + margin;
        s->stamp_x1 = s->stamp_x0 + dst_w;
        s->stamp_y1 = s->stamp_y0 + dst_h;
    }
    s->stamp_on = 1u;
}

/* ---- Symmetric 2D Causal+Anti-Causal 1st-Order IIR Blur ---- */
static inline void pfx_iir2d_pass(uint16_t *grid, uint32_t gw, uint32_t gh, uint32_t pole256)
{
    uint32_t inv = 256u - pole256;
    for (uint32_t y = 0u; y < gh; ++y) {
        uint16_t *row = grid + y * gw;
        uint32_t acc = (uint32_t)row[0] << 8;
        for (uint32_t x = 1u; x < gw; ++x) {
            acc = (acc * pole256 + ((uint32_t)row[x] << 8) * inv + 128u) >> 8;
            row[x] = (uint16_t)((acc + 128u) >> 8);
        }
        acc = (uint32_t)row[gw - 1u] << 8;
        for (uint32_t x = gw - 1u; x > 0u; --x) {
            acc = (acc * pole256 + ((uint32_t)row[x - 1u] << 8) * inv + 128u) >> 8;
            row[x - 1u] = (uint16_t)((acc + 128u) >> 8);
        }
    }
    for (uint32_t x = 0u; x < gw; ++x) {
        uint32_t acc = (uint32_t)grid[x] << 8;
        for (uint32_t y = 1u; y < gh; ++y) {
            uint16_t *cell = &grid[y * gw + x];
            acc = (acc * pole256 + ((uint32_t)*cell << 8) * inv + 128u) >> 8;
            *cell = (uint16_t)((acc + 128u) >> 8);
        }
        acc = (uint32_t)grid[(gh - 1u) * gw + x] << 8;
        for (uint32_t y = gh - 1u; y > 0u; --y) {
            uint16_t *cell = &grid[(y - 1u) * gw + x];
            acc = (acc * pole256 + ((uint32_t)*cell << 8) * inv + 128u) >> 8;
            *cell = (uint16_t)((acc + 128u) >> 8);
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

static inline int pfx_needs_chroma(const PfxDsp *s)
{
    if (!s || !s->width) return 0;
    return (s->border || s->falloff || s->mist || s->leak_on || s->stamp_on || s->grain_do_uv) ? 1 : 0;
}

static inline void pfx_begin_ex(PfxDsp *s, uint32_t width, uint32_t height,
                                uint32_t posture, uint32_t seed,
                                PfxSettings fx, PfxDateTime dt)
{
    if (!s) return;
    s->width = 0u;
    if (!width || (width & 1u) || width > PFX_WIDTH || !height || height > 65535u ||
        fx.grain >= PFX_GRAIN_COUNT || fx.mist >= PFX_MIST_COUNT ||
        fx.vignette >= PFX_VIG_COUNT || fx.border >= PFX_BORDER_COUNT ||
        fx.leak >= PFX_LEAK_COUNT || fx.date >= PFX_DATE_COUNT) return;

    s->width = width;
    s->height = height;
    s->posture = posture;
    s->seed = seed ? seed : UINT32_C(0xc513fa01);
    s->next = 0u;
    s->mist = fx.mist;
    s->grain = fx.grain;
    s->leak = fx.leak;
    s->date = fx.date;
    s->border = fx.border;
    s->dt = dt;
    s->stamp_on = 0u;
    s->date_ready = 0u;
    s->leak_on = 0u;
    s->grain_hi_res = 0u;
    s->grain_do_uv = 0u;
    s->leak_step_q16 = 0u;

    s->cell_shift = (width >= 1024u) ? 5u : ((width >= 320u) ? 4u : 3u);
    s->pass1_step = 1u << (s->cell_shift - 1u);
    s->gw = (width + (1u << s->cell_shift) - 1u) >> s->cell_shift;
    s->gh = (height + (1u << s->cell_shift) - 1u) >> s->cell_shift;
    if (s->gw > PFX_MAX_GW || s->gh > PFX_MAX_GH) { s->width = 0u; return; }
    s->pass1_rows_seen = 0u;
    if (s->mist) {
        for (uint32_t i = 0u; i < s->gw * s->gh; ++i) s->core[i] = 0u;
        switch (s->mist) {
        case PFX_MIST_WHITE_25:  s->mist_alpha = 56u;  break;
        case PFX_MIST_WHITE_50:  s->mist_alpha = 104u; break;
        case PFX_MIST_WHITE_100: s->mist_alpha = 152u; break;
        case PFX_MIST_BLACK_25:  s->mist_alpha = 88u;  break;
        case PFX_MIST_BLACK_50:  s->mist_alpha = 152u; break;
        case PFX_MIST_BLACK_100: s->mist_alpha = 216u; break;
        case PFX_MIST_HDF_LO:    s->mist_alpha = 200u; break;
        case PFX_MIST_HDF_MD:    s->mist_alpha = 228u; break;
        case PFX_MIST_HDF_HI:    s->mist_alpha = 246u; break;
        default: s->mist_alpha = 0u; break;
        }
    } else {
        s->mist_alpha = 0u;
    }

    s->falloff = fx.vignette == 2u ? 146u : fx.vignette * 70u;
    if (s->falloff) {
        for (uint32_t i = 0u; i < width / 2u; ++i)
            s->x2[i] = (uint8_t)pfx_axis2(i, width / 2u);
    }

    s->left = s->top = 0u;
    s->right = width;
    s->bottom = height;
    s->paper = fx.border == 3u ? 12u : 248u;
    if (fx.border) {
        uint32_t short_side = width < height ? width : height;
        uint32_t per_mille = fx.border == 1u ? 26u : (fx.border == 2u ? 43u : 12u);
        uint32_t narrow = (short_side * per_mille + 500u) / 1000u;
        uint32_t wide = (short_side * 155u + 500u) / 1000u;
        if (!narrow) narrow = 1u;
        if (wide < narrow) wide = narrow;
        uint32_t side = fx.border == 2u ? (posture < 4u ? posture : 0u) : 4u;
        s->left = ((side == 1u ? wide : narrow) + 1u) & ~1u;
        s->right = width - (((side == 2u ? wide : narrow) + 1u) & ~1u);
        s->top = side == 3u ? wide : narrow;
        s->bottom = height - (side == 0u ? wide : narrow);
    }

    if (s->grain) pfx_init_grain(s);
    if (s->leak) pfx_init_leak(s);
    if (!s->mist && s->date) pfx_build_date_stamp(s);
}

static inline void pfx_begin(PfxDsp *s, uint32_t width, uint32_t height,
                             uint32_t posture, uint32_t seed, PfxSettings fx)
{
    pfx_begin_ex(s, width, height, posture, seed, fx, (PfxDateTime){0});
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
    const uint32_t x_step = (cell >= 16u) ? 4u : 2u;
    const int is_white = (s->mist >= PFX_MIST_WHITE_25 && s->mist <= PFX_MIST_WHITE_100);
    const int is_hdf   = (s->mist >= PFX_MIST_HDF_LO && s->mist <= PFX_MIST_HDF_HI);

    for (uint32_t i = 0u; i < rows; ++i) {
        uint32_t r = first + i * every;
        if (r >= s->height) break;
        uint32_t by = r >> shift;
        if (by >= s->gh) by = s->gh - 1u;
        const uint8_t *yr = y + i * stride;
        uint16_t *crow = s->core + by * gw;
        uint32_t is_second = ((r & (cell - 1u)) != 0u) ? 1u : 0u;

        for (uint32_t bx = 0u; bx < gw; ++bx) {
            uint32_t x0 = bx << shift;
            uint32_t x1 = x0 + cell;
            if (x1 > s->width) x1 = s->width;
            uint32_t sum = 0u, cnt = 0u;
            for (uint32_t x = x0; x < x1; x += x_step) {
                uint32_t p = yr[x];
                uint32_t e;
                if (is_white) {
                    e = (p * p + 127u) >> 8;
                } else if (is_hdf) {
                    uint32_t a = p > 112u ? p - 112u : 0u;
                    e = (a * a * 255u + 10224u) / 20449u;
                    if (e > 255u) e = 255u;
                } else {
                    uint32_t a = p > 128u ? p - 128u : 0u;
                    e = (a * a + 31u) >> 6;
                    if (e > 255u) e = 255u;
                }
                sum += e;
                ++cnt;
            }
            uint32_t q8 = cnt ? ((sum << 8) / cnt) : 0u;
            if (q8 > 65280u) q8 = 65280u;
            if (is_second) crow[bx] = (uint16_t)((crow[bx] + q8 + 1u) >> 1);
            else crow[bx] = (uint16_t)q8;
        }
        ++s->pass1_rows_seen;
    }
}

static inline void pfx_finish_pass1(PfxDsp *s)
{
    if (!s || !s->width) return;
    if (s->mist) {
        const uint32_t gw = s->gw, gh = s->gh;
        const int is_hdf = (s->mist >= PFX_MIST_HDF_LO && s->mist <= PFX_MIST_HDF_HI);
        if (is_hdf) {
            uint32_t tier = s->mist - PFX_MIST_HDF_LO;
            uint32_t pole_c = (gw >= 140u) ? (122u + tier * 10u) : (96u + tier * 12u);
            uint32_t pole_w = (gw >= 140u) ? (168u + tier * 10u) : (136u + tier * 12u);
            uint32_t k_core = (tier == 0u) ? 260u : (tier == 1u ? 440u : 680u);
            uint32_t k_wide = (tier == 0u) ? 420u : (tier == 1u ? 820u : 1440u);
            uint32_t wgw = (gw + 1u) >> 1;
            uint32_t wgh = (gh + 1u) >> 1;

            pfx_iir2d_pass(s->core, gw, gh, pole_c);
            for (uint32_t ky = 0u; ky < wgh; ++ky) {
                uint32_t by0 = ky << 1;
                uint32_t by1 = by0 + 1u < gh ? by0 + 1u : gh - 1u;
                for (uint32_t kx = 0u; kx < wgw; ++kx) {
                    uint32_t bx0 = kx << 1;
                    uint32_t bx1 = bx0 + 1u < gw ? bx0 + 1u : gw - 1u;
                    uint32_t v = (uint32_t)s->core[by0 * gw + bx0] + s->core[by0 * gw + bx1] +
                                 s->core[by1 * gw + bx0] + s->core[by1 * gw + bx1];
                    s->u.wide[ky * wgw + kx] = (uint16_t)((v + 2u) >> 2);
                }
            }
            pfx_iir2d_pass(s->core, gw, gh, pole_c);
            pfx_iir2d_pass(s->u.wide, wgw, wgh, pole_w);
            pfx_iir2d_pass(s->u.wide, wgw, wgh, pole_w);

            for (uint32_t by = 0u; by < gh; ++by) {
                uint32_t ky = by >> 1;
                uint32_t kyo = ((by & 1u) == 0u) ? (ky > 0u ? ky - 1u : 0u) : (ky + 1u < wgh ? ky + 1u : wgh - 1u);
                uint16_t *crow = s->core + by * gw;
                const uint16_t *wr0 = s->u.wide + ky * wgw;
                const uint16_t *wr1 = s->u.wide + kyo * wgw;
                for (uint32_t bx = 0u; bx < gw; ++bx) {
                    uint32_t kx = bx >> 1;
                    uint32_t kxo = ((bx & 1u) == 0u) ? (kx > 0u ? kx - 1u : 0u) : (kx + 1u < wgw ? kx + 1u : wgw - 1u);
                    uint32_t wv = ((uint32_t)wr0[kx] * 9u + wr0[kxo] * 3u + wr1[kx] * 3u + wr1[kxo] + 8u) >> 4;
                    uint32_t raw = ((uint32_t)crow[bx] * k_core + wv * k_wide + 128u) >> 8;
                    uint32_t fused = (uint32_t)(((uint64_t)raw * 65280u) / (raw + 36000u));
                    crow[bx] = (uint16_t)(fused > 65280u ? 65280u : fused);
                }
            }
        } else {
            uint32_t pole = (gw >= 140u) ? 148u : 112u;
            pfx_iir2d_pass(s->core, gw, gh, pole);
            pfx_iir2d_pass(s->core, gw, gh, pole);
        }
    }
    if (s->date && !s->date_ready) pfx_build_date_stamp(s);
}

/* ---- Pass 2 Row Processing (Strip-Height Invariant, Optional c == NULL for B&W Grain) ---- */
static inline void pfx_process(PfxDsp *s, uint8_t *y, uint8_t *c,
                               uint32_t first, uint32_t rows, uint32_t stride)
{
    if (!s || !s->width || !y || first != s->next || first > s->height ||
        !rows || rows > PFX_ROWS || rows > s->height - first ||
        stride < s->width || stride > UINT32_MAX / PFX_ROWS) return;
    if (!c && pfx_needs_chroma(s)) return;
    s->next += rows;

    const uint32_t w = s->width, h = s->height;
    const uint32_t n = w >> 1;
    const uint32_t shift = s->cell_shift;
    const uint32_t gw = s->gw, gh = s->gh;
    const uint32_t wx_step = 512u >> shift; /* per pixel-pair step in Q8 cell coords */
    const int is_white = (s->mist >= PFX_MIST_WHITE_25 && s->mist <= PFX_MIST_WHITE_100);
    const int is_hdf   = (s->mist >= PFX_MIST_HDF_LO && s->mist <= PFX_MIST_HDF_HI);
    const int do_chroma = (c != 0);

    for (uint32_t j = 0u; j < rows; ++j) {
        const uint32_t row = first + j;
        uint8_t *yp = y + j * stride;
        uint8_t *cp = do_chroma ? (c + j * stride) : 0;
        const int frame_row = (row < s->top || row >= s->bottom);

        /* Precompute diffusion vertical-lerp row (<= 188 elements) */
        uint16_t diff_row[PFX_MAX_GW + 1u];
        if (s->mist) {
            uint32_t y_pos = (row << 8) >> shift;
            uint32_t ry = y_pos > 128u ? y_pos - 128u : 0u;
            uint32_t gy0 = ry >> 8;
            if (gy0 >= gh) gy0 = gh - 1u;
            uint32_t gy1 = gy0 + 1u < gh ? gy0 + 1u : gh - 1u;
            uint32_t wy = ry & 255u, iwy = 256u - wy;
            const uint16_t *dr0 = s->core + gy0 * gw;
            const uint16_t *dr1 = s->core + gy1 * gw;
            for (uint32_t gx = 0u; gx < gw; ++gx)
                diff_row[gx] = (uint16_t)((dr0[gx] * iwy + dr1[gx] * wy + 128u) >> 8);
            diff_row[gw] = diff_row[gw - 1u];
        }

        /* Precompute 16-pixel Light Leak anchors for this row */
        int leak_row_active = 0;
        uint8_t anc_ly[PFX_LEAK_ANC_MAX];
        int8_t  anc_cb[PFX_LEAK_ANC_MAX], anc_cr[PFX_LEAK_ANC_MAX];
        const PfxLeakGrid *lg = &s->leak_grid;
        if (s->leak_on && row >= lg->y_min && row <= lg->y_max) {
            uint32_t vy_q8 = (row * (PFX_LEAK_GH - 1u) * 256u) / (h > 1u ? h - 1u : 1u);
            int32_t iy = (int32_t)(vy_q8 >> 8);
            int32_t t = (int32_t)(vy_q8 & 255u);
            int32_t t2 = (t * t) >> 8;
            int32_t t3 = (t2 * t) >> 8;
            int32_t lw[4];
            lw[0] = pfx_clamp_i32(((256 - 3 * t + 3 * t2 - t3) * 43) >> 8, 0, 256);
            lw[1] = pfx_clamp_i32(((1024 - 6 * t2 + 3 * t3) * 43) >> 8, 0, 256);
            lw[2] = pfx_clamp_i32(((256 + 3 * t + 3 * t2 - 3 * t3) * 43) >> 8, 0, 256);
            lw[3] = pfx_clamp_i32(256 - lw[0] - lw[1] - lw[2], 0, 256);
            uint32_t lgy[4];
            for (int k = 0; k < 4; ++k) {
                int32_t q = iy + k - 1;
                if (q < 0) q = 0;
                if (q >= (int32_t)PFX_LEAK_GH) q = (int32_t)PFX_LEAK_GH - 1;
                lgy[k] = (uint32_t)q;
                if (lg->row_nz[q]) leak_row_active = 1;
            }
            if (leak_row_active) pfx_leak_eval_row(s, lgy, lw, anc_ly, anc_cb, anc_cr);
        }

        uint32_t y2 = s->falloff ? pfx_axis2(row, h) : 0u;

        /* Stateless per-row multi-scale grain offsets (100% strip-height invariant) */
        uint32_t gh_fine = 0u, gh_med = 0u, gh_macro = 0u, gh_uv = 0u;
        if (s->grain) {
            uint32_t hf = pfx_hash32(s->seed ^ (row * UINT32_C(0x9e3779b1)));
            uint32_t hm = pfx_hash32(s->seed ^ ((row >> 1) * UINT32_C(0x85ebca6b)) ^ UINT32_C(0x13579bdf));
            uint32_t crow2 = s->grain_hi_res ? (row >> 2) : (row >> 1);
            uint32_t hc = pfx_hash32(s->seed ^ (crow2 * UINT32_C(0xc2b2ae35)) ^ UINT32_C(0x27d4eb2f));
            gh_fine  = hf & PFX_GRAIN_MASK;
            gh_med   = hm & PFX_GRAIN_MASK;
            gh_macro = hc & PFX_GRAIN_MASK;
            gh_uv    = (hm >> 16) & PFX_GRAIN_MASK;
        }

        int stamp_row = (s->stamp_on && row >= s->stamp_y0 && row < s->stamp_y1);

        /* Running cell position for diffusion (zero shifts per pixel pair) */
        uint32_t d_pos = 0u;
        for (uint32_t i = 0u; i < n; ++i) {
            uint32_t x = i << 1;
            if (frame_row || x < s->left || x >= s->right) {
                yp[x] = yp[x + 1u] = (uint8_t)s->paper;
                if (cp) cp[x] = cp[x + 1u] = 128u;
                d_pos += wx_step;
                continue;
            }

            int32_t a = yp[x], b = yp[x + 1u];
            int32_t cb = cp ? cp[x] : 128, cr = cp ? cp[x + 1u] : 128;
            uint32_t chroma_keep = 256u;

            /* 1. Optical Diffusion (bilinear from pre-blended diff_row[]) */
            if (s->mist) {
                uint32_t rx = d_pos > 128u ? d_pos - 128u : 0u;
                uint32_t gx0 = rx >> 8;
                if (gx0 >= gw) gx0 = gw - 1u;
                uint32_t wx = rx & 255u;
                uint32_t d0 = diff_row[gx0], d1 = diff_row[gx0 + 1u];
                uint32_t bloom_q8 = (d0 * (256u - wx) + d1 * wx + 128u) >> 8;
                uint32_t bloom = (bloom_q8 + 128u) >> 8;
                uint32_t wa = (bloom * s->mist_alpha + 128u) >> 8;
                if (wa > 255u) wa = 255u;
                if (wa) {
                    a += (int32_t)((wa * (uint32_t)(255 - a) + 128u) >> 8);
                    b += (int32_t)((wa * (uint32_t)(255 - b) + 128u) >> 8);
                    uint32_t desat = is_white ? (wa >> 1) : (is_hdf ? (wa >> 2) : (wa >> 3));
                    if (desat < chroma_keep) chroma_keep -= desat;
                }
                d_pos += wx_step;
            }

            /* 2. Random Light Leak (linear lerp between 16px B-spline anchors) */
            if (leak_row_active) {
                uint32_t seg = i >> 3;
                uint32_t f = i & 7u;
                uint32_t fi = 8u - f;
                int32_t ly_v = ((int32_t)anc_ly[seg] * (int32_t)fi + (int32_t)anc_ly[seg + 1u] * (int32_t)f + 4) >> 3;
                if (ly_v > 0) {
                    int32_t cb_v = ((int32_t)anc_cb[seg] * (int32_t)fi + (int32_t)anc_cb[seg + 1u] * (int32_t)f) >> 3;
                    int32_t cr_v = ((int32_t)anc_cr[seg] * (int32_t)fi + (int32_t)anc_cr[seg + 1u] * (int32_t)f) >> 3;
                    a += ((255 - a) * ly_v + 128) >> 8;
                    b += ((255 - b) * ly_v + 128) >> 8;
                    cb += cb_v;
                    cr += cr_v;
                }
            }

            /* 3. Optical Vignette */
            if (s->falloff) {
                uint32_t d = y2 + s->x2[i];
                uint32_t keep = 256u - ((d * d * s->falloff + 131072u) >> 18);
                a = (a * (int32_t)keep + 128) >> 8;
                b = (b * (int32_t)keep + 128) >> 8;
                chroma_keep = (chroma_keep * keep + 128u) >> 8;
            }

            if (cp && chroma_keep < 256u) {
                int32_t neutral = (int32_t)(256u - chroma_keep) * 128;
                cb = (cb * (int32_t)chroma_keep + neutral + 128) >> 8;
                cr = (cr * (int32_t)chroma_keep + neutral + 128) >> 8;
            }

            /* 4. Multi-Scale Silver-Salt Film Grain (zero division) */
            if (s->grain) {
                int32_t fine0 = s->grain_tile[(x + gh_fine) & PFX_GRAIN_MASK];
                int32_t fine1 = s->grain_tile[(x + 1u + gh_fine) & PFX_GRAIN_MASK];
                int32_t med   = s->grain_tile[(i + gh_med) & PFX_GRAIN_MASK];
                uint32_t mac_x = s->grain_hi_res ? (x >> 2) : (x >> 1);
                int32_t macro = s->grain_tile[(mac_x + gh_macro) & PFX_GRAIN_MASK];
                int32_t cm = (med + macro) * 2;
                int32_t n0 = ((fine0 + cm) * 51) >> 8;
                int32_t n1 = ((fine1 + cm) * 51) >> 8;
                int32_t ea = s->hd_luma[pfx_clamp_u8(a) >> 2];
                int32_t eb = s->hd_luma[pfx_clamp_u8(b) >> 2];
                a += (n0 * ea) >> 7;
                b += (n1 * eb) >> 7;
                if (cp && s->grain_do_uv) {
                    int32_t ym = (a + b) >> 1;
                    int32_t eu = s->hd_chroma[pfx_clamp_u8(ym) >> 2];
                    int32_t ncb = s->grain_tile[(i + gh_uv) & PFX_GRAIN_MASK];
                    int32_t ncr = s->grain_tile[(i + 173u + gh_uv) & PFX_GRAIN_MASK];
                    cb += (ncb * eu) >> 7;
                    cr += (ncr * eu) >> 7;
                }
            }

            /* 5. Quartz 7-Segment LED Date Stamp */
            if (stamp_row && x + 1u >= s->stamp_x0 && x < s->stamp_x1) {
                for (uint32_t k = 0u; k < 2u; ++k) {
                    uint32_t px = x + k;
                    if (px < s->stamp_x0 || px >= s->stamp_x1) continue;
                    uint32_t dx = px - s->stamp_x0, dy = row - s->stamp_y0;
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
                    }
                }
            }

            yp[x] = pfx_clamp_u8(a);
            yp[x + 1u] = pfx_clamp_u8(b);
            if (cp) {
                cp[x] = pfx_clamp_u8(cb);
                cp[x + 1u] = pfx_clamp_u8(cr);
            }
        }
    }
}
#endif
