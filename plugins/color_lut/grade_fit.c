/* After z52-fxcore by Wayne-u, see grade_fit.h; what the hardware does is measured, see hardware.h. No library: the square root is an instruction, the rest is approximated. */
#include "grade_fit.h"
#include "hardware.h"

typedef float V3[3];
static const float SRGB = 1.0f / 8192.0f;
/* sRGB to linear in 32 pieces, the table of the camera's own display curve */
static const uint16_t eotf[33] = {
    0, 20, 42, 74, 118, 172, 240, 322, 416, 526, 652, 792, 950, 1124, 1316, 1526,
    1754, 2000, 2266, 2550, 2854, 3180, 3526, 3892, 4280, 4690, 5122, 5576, 6052, 6552, 7076, 7622, 8192};
static const float skin[8][3] = {
    {0.451f, 0.322f, 0.267f}, {0.761f, 0.588f, 0.510f}, {0.839f, 0.659f, 0.525f}, {0.910f, 0.776f, 0.698f},
    {0.655f, 0.467f, 0.369f}, {0.569f, 0.396f, 0.329f}, {0.820f, 0.686f, 0.592f}, {0.365f, 0.251f, 0.204f}};
/* the borders of the hue sectors: cos(i * pi / 16); the sine is the same 8 places earlier */
static const float ray[32] = {
    1.0f, 0.980785f, 0.923880f, 0.831470f, 0.707107f, 0.555570f, 0.382683f, 0.195090f,
    0.0f, -0.195090f, -0.382683f, -0.555570f, -0.707107f, -0.831470f, -0.923880f, -0.980785f,
    -1.0f, -0.980785f, -0.923880f, -0.831470f, -0.707107f, -0.555570f, -0.382683f, -0.195090f,
    0.0f, 0.195090f, 0.382683f, 0.555570f, 0.707107f, 0.831470f, 0.923880f, 0.980785f};
#define RAY_DET 0.19509032f     /* sin(pi / 16) */
static float ray_cos(uint32_t i) { return ray[i & 31u]; }
static float ray_sin(uint32_t i) { return ray[(i - 8u) & 31u]; }

static float unit(float x) { return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x; }
static float size(float x) { return x < 0.0f ? -x : x; }
static int32_t nearest(float x) { return (int32_t)(x < 0.0f ? x - 0.5f : x + 0.5f); }
static int32_t limited(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

static float root(float x) {
    if (x <= 0.0f) return 0.0f;
#if defined(__aarch64__)
    float r;
    __asm__("fsqrt %s0, %s1" : "=w"(r) : "w"(x));
    return r;
#else
    return __builtin_sqrtf(x);
#endif
}

static float cube_root(float x) {
    if (x <= 1e-12f) return 0.0f;
    union { float f; uint32_t u; } v = {.f = x};
    v.u = v.u / 3u + 0x2a517d3cu;
    for (int i = 0; i < 3; ++i) v.f = (2.0f * v.f + x / (v.f * v.f)) * (1.0f / 3.0f);
    return v.f;
}

/* 0..2 pi, within 0.0005 */
static float angle(float y, float x) {
    const float ax = size(x), ay = size(y);
    if (ax < 1e-9f && ay < 1e-9f) return 0.0f;
    const float a = ax > ay ? ay / ax : ax / ay, s = a * a;
    float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
    if (ay > ax) r = 1.57079633f - r;
    if (x < 0.0f) r = 3.14159265f - r;
    return y < 0.0f ? 6.2831853f - r : r;
}
static uint32_t sector(float u, float v) { return (uint32_t)(angle(v, u) * (16.0f / 3.14159265f)) & 31u; }
/* where the hardware has the sector that is i-th around the circle */
static uint32_t place(uint32_t i) { return i < 8u ? 24u + i : i < 16u ? 31u - i : i < 24u ? i - 16u : 39u - i; }

static float linear(float v) {
    const float p = unit(v) * 32.0f;
    const uint32_t i = (uint32_t)p;
    if (i >= 32u) return 1.0f;
    return ((float)eotf[i] + (float)(eotf[i + 1u] - eotf[i]) * (p - (float)i)) * SRGB;
}

static void oklab(const V3 c, float lab[3]) {
    const float r = linear(c[0]), g = linear(c[1]), b = linear(c[2]);
    const float l = cube_root(0.41222147f * r + 0.53633254f * g + 0.05144599f * b);
    const float m = cube_root(0.21190350f * r + 0.68069955f * g + 0.10739696f * b);
    const float s = cube_root(0.08830246f * r + 0.28171884f * g + 0.62997870f * b);
    lab[0] = 0.21045426f * l + 0.79361779f * m - 0.00407205f * s;
    lab[1] = 1.97799850f * l - 2.42859221f * m + 0.45059371f * s;
    lab[2] = 0.02590404f * l + 0.78277177f * m - 0.80867577f * s;
}

/* Y 0..255, chroma around 0 */
static void to_ycc(const V3 c, V3 o) {
    o[0] = (0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2]) * 255.0f;
    o[1] = (-0.168736f * c[0] - 0.331264f * c[1] + 0.5f * c[2]) * 255.0f;
    o[2] = (0.5f * c[0] - 0.418688f * c[1] - 0.081312f * c[2]) * 255.0f;
}

static float curve(const uint16_t t[65], float x) {
    const float p = unit(x) * 64.0f;
    const uint32_t i = (uint32_t)p;
    if (i >= 64u) return (float)t[64] * (1.0f / 4095.0f);
    return ((float)t[i] + ((float)t[i + 1u] - (float)t[i]) * (p - (float)i)) * (1.0f / 4095.0f);
}

static float curve_inverse(const uint16_t t[65], float y) {
    const float want = unit(y) * 4095.0f;
    if (want <= (float)t[0]) return 0.0f;
    if (want >= (float)t[64]) return 1.0f;
    uint32_t i = 0u;
    while (i < 63u && want > (float)t[i + 1u]) ++i;
    const float d = (float)t[i + 1u] - (float)t[i];
    return ((float)i + (d > 0.5f ? unit((want - (float)t[i]) / d) : 0.0f)) * (1.0f / 64.0f);
}

/* ---- what the hardware does ---- */
/* between the 65 numbers, and on in the same direction outside of 0..1 */
static float between(const float t[65], float x) {
    const float p = x * 64.0f;
    const uint32_t i = p <= 0.0f ? 0u : p >= 63.0f ? 63u : (uint32_t)p;
    return t[i] + (t[i + 1u] - t[i]) * (p - (float)i);
}
static float squared(float x) { return x < BLACK ? -(x - BLACK) * (x - BLACK) : (x - BLACK) * (x - BLACK); }
static float unsquared(float x) { return x < 0.0f ? BLACK - root(-x) : BLACK + root(x); }

/* the signals after the curves that give a colour of the photo, as long as the hue sectors change nothing */
static void signals(const V3 rgb, V3 o) {
    V3 c;
    to_ycc(rgb, c);
    const float u = (UNMIX[0] * c[1] + UNMIX[1] * c[2]) * (1.0f / 255.0f), v = (UNMIX[2] * c[1] + UNMIX[3] * c[2]) * (1.0f / 255.0f);
    const float light = unit(c[0] * (1.0f / 255.0f) - MIX_LIGHT[0] * u - MIX_LIGHT[1] * v);
    const float y = between(brightness_inverse, light), part = 1.0f / between(vividness, light);
    o[0] = y + 2.0f * (1.0f - WEIGHT_R) * v * part;
    o[2] = y + 2.0f * (1.0f - WEIGHT_B) * u * part;
    o[1] = (y - WEIGHT_R * o[0] - WEIGHT_B * o[2]) * (1.0f / WEIGHT_G);
}
/* the same before the matrix, in linear light: what the picture is without a grade */
static void source(float r, float g, float b, V3 in) {
    const V3 rgb = {r, g, b};
    V3 o;
    signals(rgb, o);
    for (uint32_t k = 0; k < 3u; ++k) in[k] = squared(o[k]);
}

/* as far as the hue sectors: brightness of the photo and the colour differences, 0..255 */
static void matrix_and_curves(const ColorLutGrade *g, const V3 in, V3 ycc) {
    V3 o;
    for (uint32_t k = 0; k < 3u; ++k) {
        const int16_t *m = g->matrix + 3u * k;
        o[k] = curve(g->curve[k], unsquared(((float)m[0] * in[0] + (float)m[1] * in[1] + (float)m[2] * in[2]) * (1.0f / 1024.0f)));
    }
    const float y = WEIGHT_R * o[0] + WEIGHT_G * o[1] + WEIGHT_B * o[2], light = between(brightness, y);
    const float vivid = 255.0f * between(vividness, unit(light));
    ycc[0] = 255.0f * light;
    ycc[1] = vivid * (o[2] - y) * (0.5f / (1.0f - WEIGHT_B));
    ycc[2] = vivid * (o[0] - y) * (0.5f / (1.0f - WEIGHT_R));
}

static void forward(const ColorLutGrade *g, const V3 in, V3 out) {
    V3 c;
    matrix_and_curves(g, in, c);
    /* from the middle of a sector to that of the next one goes over into the other */
    const float at = angle(c[2], c[1]) * (16.0f / 3.14159265f) + 31.5f;
    const uint32_t i = (uint32_t)at, a = place(i & 31u), b = place((i + 1u) & 31u);
    const float part = at - (float)i;
    float d[3];
    for (uint32_t k = 0; k < 3u; ++k) {
        const int16_t *u = g->chroma[2u * k], *v = g->chroma[2u * k + 1u];
        d[k] = (((float)u[a] + (float)(u[b] - u[a]) * part) * c[1] + ((float)v[a] + (float)(v[b] - v[a]) * part) * c[2]) * (1.0f / 256.0f);
    }
    const float u = c[1] + SECTOR_PART * (d[0] - c[1]), v = c[2] + SECTOR_PART * (d[1] - c[2]);
    const float y = c[0] + MIX_LIGHT[0] * c[1] + MIX_LIGHT[1] * c[2] + SECTOR_LIGHT * d[2];
    const float cb = MIX[0] * u + MIX[1] * v, cr = MIX[2] * u + MIX[3] * v;
    out[0] = unit((y + 1.402f * cr) * (1.0f / 255.0f));
    out[1] = unit((y - 0.344136f * cb - 0.714136f * cr) * (1.0f / 255.0f));
    out[2] = unit((y + 1.772f * cb) * (1.0f / 255.0f));
}

static void score(GradeFit *f, const ColorLutGrade *g, uint32_t first, uint32_t end) {
    if (!first) f->sum = 0.0f;
    for (uint32_t i = first; i < end; ++i) {
        V3 c, lab;
        forward(g, f->test[i].in, c);
        oklab(c, lab);
        float d = 0.0f;
        for (uint32_t k = 0; k < 3u; ++k) d += (lab[k] - f->test[i].lab[k]) * (lab[k] - f->test[i].lab[k]);
        f->sum += f->test[i].w * root(d);
    }
}

/* ---- the hue sectors ----
 * A change of (Cb, Cr, Y) for each of the 32 borders, linear in between, so that there is no step from one sector to the
 * next. Least squares, smooth around the circle. */
static void collect_chroma(GradeFit *f, const ColorLutGrade *g, uint32_t first, uint32_t end) {
    float *const diag = f->diag, *const edge = f->edge, (*const rhs)[32] = f->rhs;
    if (!first) for (uint32_t i = 0; i < 32u; ++i) { diag[i] = 80.0f; edge[i] = rhs[0][i] = rhs[1][i] = rhs[2][i] = 0.0f; }
    for (uint32_t n = first; n < end; ++n) {
        V3 c;
        matrix_and_curves(g, f->color[n].in, c);
        const float u = c[1], v = c[2];
        const uint32_t i = sector(u, v), j = (i + 1u) & 31u;
        const float a = (u * ray_sin(j) - v * ray_cos(j)) * (1.0f / RAY_DET), b = (v * ray_cos(i) - u * ray_sin(i)) * (1.0f / RAY_DET);
        const float w = f->color[n].w * 64.0f / (24.0f + root(u * u + v * v));
        diag[i] += w * a * a;
        diag[j] += w * b * b;
        edge[i] += w * a * b;
        /* only a part of what the sectors say has an effect */
        const float off[3] = {(f->color[n].u - u) * (1.0f / SECTOR_PART), (f->color[n].v - v) * (1.0f / SECTOR_PART),
                              (f->color[n].y - c[0] - MIX_LIGHT[0] * u - MIX_LIGHT[1] * v) * (1.0f / SECTOR_LIGHT)};
        for (uint32_t k = 0; k < 3u; ++k) { rhs[k][i] += w * a * off[k]; rhs[k][j] += w * b * off[k]; }
    }
}
static void fit_chroma(const GradeFit *f, ColorLutGrade *g) {
    const float *const diag = f->diag, *const edge = f->edge, (*const rhs)[32] = f->rhs;
    for (uint32_t k = 0; k < 3u; ++k) {
        float at[32];
        for (uint32_t i = 0; i < 32u; ++i) at[i] = 0.0f;
        for (uint32_t round = 0; round < 12u; ++round)
            for (uint32_t i = 0; i < 32u; ++i) {
                const uint32_t before = (i - 1u) & 31u, after = (i + 1u) & 31u;
                const float smooth = 4.0f * (at[before] + at[after]) - at[(i - 2u) & 31u] - at[(i + 2u) & 31u];
                at[i] = (rhs[k][i] - edge[before] * at[before] - edge[i] * at[after] + 180.0f * smooth) / (diag[i] + 1080.0f);
            }
        const int32_t top = 511;      /* the registers have 10 signed bits */
        for (uint32_t i = 0; i < 32u; ++i) {
            const uint32_t j = (i + 1u) & 31u;
            const float du = (at[i] * ray_sin(j) - at[j] * ray_sin(i)) * (1.0f / RAY_DET) + (k == 0u ? 1.0f : 0.0f);
            const float dv = (at[j] * ray_cos(i) - at[i] * ray_cos(j)) * (1.0f / RAY_DET) + (k == 1u ? 1.0f : 0.0f);
            g->chroma[2u * k][place(i)] = (int16_t)limited(nearest(256.0f * du), -top, top);
            g->chroma[2u * k + 1u][place(i)] = (int16_t)limited(nearest(256.0f * dv), -top, top);
        }
    }
}

/* The places of a curve that greys of the photo use; the others go on in parallel, the hardware does not see much of them */
enum { GREY_FIRST = 2, GREY_LAST = 54 };
static void all_of_curve(ColorLutGrade *g) {
    for (uint32_t k = 0; k < 3u; ++k)
        for (uint32_t i = 0; i < FIT_GREYS; ++i) {
            const uint32_t from = i < GREY_FIRST ? GREY_FIRST : GREY_LAST;
            if (i >= GREY_FIRST && i <= GREY_LAST) continue;
            g->curve[k][i] = (uint16_t)limited(g->curve[k][from] + 64 * ((int32_t)i - (int32_t)from), 0, 4095);
        }
}

/* the sectors have moved grey a little: the curves bring it back */
static void fit_grey(const GradeFit *f, ColorLutGrade *g) {
    for (uint32_t i = GREY_FIRST; i <= GREY_LAST; ++i) {
        const float x = squared((float)i * (1.0f / 64.0f));
        const V3 in = {x, x, x};
        V3 c, is, want;
        forward(g, in, c);
        signals(c, is);
        signals(f->grey[i], want);
        for (uint32_t k = 0; k < 3u; ++k)
            g->curve[k][i] = (uint16_t)limited(g->curve[k][i] + nearest(0.65f * (want[k] - is[k]) * 4095.0f), 0, 4095);
    }
    all_of_curve(g);
}

/* ---- begin ---- */
static void target(const LutBake *b, float r, float g, float bl, V3 out) {
    const int32_t in[3] = {nearest(r * 1048576.0f), nearest(g * 1048576.0f), nearest(bl * 1048576.0f)};
    int32_t c[3];
    lut_bake_color(b, in, c);
    for (uint32_t k = 0; k < 3u; ++k) out[k] = (float)c[k] * (1.0f / 1048576.0f);
}

static int monochrome(const LutBake *b) {
    static const float vivid[6][3] = {{0.85f, 0.15f, 0.15f}, {0.15f, 0.85f, 0.15f}, {0.15f, 0.15f, 0.85f},
                                      {0.85f, 0.85f, 0.15f}, {0.15f, 0.85f, 0.85f}, {0.85f, 0.15f, 0.85f}};
    for (uint32_t i = 0; i < 6u; ++i) {
        V3 c, o, grey, n;
        target(b, vivid[i][0], vivid[i][1], vivid[i][2], c);
        to_ycc(c, o);
        const float y = o[0] * (1.0f / 255.0f);
        target(b, y, y, y, grey);
        to_ycc(grey, n);
        if (size(o[1] - n[1]) > 5.0f || size(o[2] - n[2]) > 5.0f) return 0;
    }
    return 1;
}

/* a x = b, the result into b */
static int solve(float a[3][3], float b[3]) {
    for (uint32_t i = 0; i < 3u; ++i) {
        uint32_t p = i;
        for (uint32_t r = i + 1u; r < 3u; ++r) if (size(a[r][i]) > size(a[p][i])) p = r;
        if (size(a[p][i]) < 1e-10f) return 0;
        for (uint32_t k = 0; k < 3u; ++k) { const float t = a[i][k]; a[i][k] = a[p][k]; a[p][k] = t; }
        const float t = b[i]; b[i] = b[p]; b[p] = t;
        for (uint32_t r = 0; r < 3u; ++r) {
            if (r == i) continue;
            const float m = a[r][i] / a[i][i];
            for (uint32_t k = i; k < 3u; ++k) a[r][k] -= m * a[i][k];
            b[r] -= m * b[i];
        }
    }
    for (uint32_t i = 0; i < 3u; ++i) b[i] /= a[i][i];
    return 1;
}

static void first_matrix(const LutBake *b, ColorLutGrade *g) {
    float ata[3][3] = {{0.0f}}, atb[3][3] = {{0.0f}};
    for (uint32_t i = 0; i < 3u; ++i) ata[i][i] = atb[i][i] = 0.1f;
    for (uint32_t n = 0; n < 133u; ++n) {
        const V3 even = {(float)(n / 25u) * 0.25f, (float)(n / 5u % 5u) * 0.25f, (float)(n % 5u) * 0.25f};
        const float *in = n < 125u ? even : skin[n - 125u], w = n < 125u ? 1.0f : 2.5f;
        V3 c, o, x, y;
        target(b, in[0], in[1], in[2], c);
        const float level = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
        if (level <= 0.03f || level >= 0.97f) continue;
        source(in[0], in[1], in[2], x);
        signals(c, o);
        for (uint32_t k = 0; k < 3u; ++k) y[k] = squared(curve_inverse(g->curve[k], o[k]));
        for (uint32_t i = 0; i < 3u; ++i)
            for (uint32_t k = 0; k < 3u; ++k) { ata[i][k] += w * x[i] * x[k]; atb[k][i] += w * x[i] * y[k]; }
    }
    for (uint32_t r = 0; r < 3u; ++r) {
        float a[3][3];
        for (uint32_t i = 0; i < 9u; ++i) a[i / 3u][i % 3u] = ata[i / 3u][i % 3u];
        if (!solve(a, atb[r])) continue;
        int32_t q[3], sum = 0;
        for (uint32_t k = 0; k < 3u; ++k) {     /* small enough that all that follows stays within the limits */
            const float v = atb[r][k] * 1024.0f;
            q[k] = v > -2048.0f && v < 2048.0f ? nearest(v) : v > 0.0f ? 2048 : -2048;
            sum += q[k];
        }
        q[r] += 1024 - sum;
        if (q[r] < -3072 || q[r] > 3072) continue;
        for (uint32_t k = 0; k < 3u; ++k) g->matrix[3u * r + k] = (int16_t)q[k];
    }
}

static void add_test(GradeFit *f, uint32_t i, const LutBake *b, float r, float g, float bl, float w) {
    V3 c;
    target(b, r, g, bl, c);
    source(r, g, bl, f->test[i].in);
    f->test[i].w = w;
    oklab(c, f->test[i].lab);
}
static void add_color(GradeFit *f, uint32_t i, const LutBake *b, float r, float g, float bl, float w) {
    V3 c, o;
    target(b, r, g, bl, c);
    to_ycc(c, o);
    source(r, g, bl, f->color[i].in);
    f->color[i].w = w;
    f->color[i].y = o[0];
    f->color[i].u = UNMIX[0] * o[1] + UNMIX[1] * o[2];
    f->color[i].v = UNMIX[2] * o[1] + UNMIX[3] * o[2];
}

void grade_fit_begin(GradeFit *f, const LutBake *b) {
    f->from = b;
    f->prepared = f->at = f->moved = f->part = f->way = 0u;
    f->seed = 0x26011337u;
}

/* what the steps need to know of the recipe, a part for each call */
enum { PREPARE_TESTS = 32, PREPARE_COLORS = 72, FIRST = 128 / PREPARE_TESTS + 1, PREPARED = FIRST + 216 / PREPARE_COLORS + 1 };
static void prepare_part(GradeFit *f) {
    const LutBake *const b = f->from;
    ColorLutGrade *const g = &f->start;
    const uint32_t at = f->prepared++;
    if (!at) {
        *g = (ColorLutGrade){.matrix = {1024, 0, 0, 0, 1024, 0, 0, 0, 1024}, .flags = COLOR_LUT_GRADE_VALID};
        for (uint32_t i = 0; i < 32u; ++i) g->chroma[0][i] = g->chroma[3][i] = 256;
        for (uint32_t i = 0; i < FIT_GREYS; ++i) {
            const float t = unit(between(brightness, (float)i * (1.0f / 64.0f)));
            V3 o;
            target(b, t, t, t, f->grey[i]);
            signals(f->grey[i], o);
            for (uint32_t k = 0; k < 3u; ++k) g->curve[k][i] = (uint16_t)limited(nearest(o[k] * 4095.0f), 0, 4095);
        }
        all_of_curve(g);
        for (uint32_t i = 0; i < 8u; ++i) add_test(f, 128u + i, b, skin[i][0], skin[i][1], skin[i][2], 4.0f);
    } else if (at < FIRST) {
        for (uint32_t i = (at - 1u) * PREPARE_TESTS; i < at * PREPARE_TESTS; ++i) {
            V3 c;
            for (uint32_t k = 0; k < 3u; ++k) { f->seed = f->seed * 1664525u + 1013904223u; c[k] = (float)(f->seed >> 16) * (1.0f / 65535.0f); }
            add_test(f, i, b, c[0], c[1], c[2], 1.0f);
        }
    } else if (at == FIRST) {
        if (monochrome(b)) {
            g->flags |= COLOR_LUT_GRADE_MONO;
            for (uint32_t i = 0; i < 9u; ++i) g->matrix[i] = i % 3u == 0u ? 306 : i % 3u == 1u ? 601 : 117;
            f->prepared = PREPARED;
        } else {
            first_matrix(b, g);
            for (uint32_t i = 0; i < 8u; ++i) add_color(f, 216u + i, b, skin[i][0], skin[i][1], skin[i][2], 3.5f);
        }
        f->best = *g;
        f->loss = 1e30f;
    } else {
        for (uint32_t i = (at - FIRST - 1u) * PREPARE_COLORS; i < (at - FIRST) * PREPARE_COLORS; ++i)
            add_color(f, i, b, ((float)(i / 36u) + 0.48f) * (1.0f / 6.0f), ((float)(i / 6u % 6u) + 0.48f) * (1.0f / 6.0f),
                      ((float)(i % 6u) + 0.48f) * (1.0f / 6.0f), 1.0f);
    }
}

/* ---- step ---- */
enum { COLOR_PARTS = 4, GREY_PARTS = 6, TEST_PARTS = 2, GREY = 1 + COLOR_PARTS, TEST = GREY + GREY_PARTS, DONE = TEST + TEST_PARTS };

/* f->trial has a matrix: complete it and see how good it is, a part for each call. 1: that was the last */
static void try_it(GradeFit *f) { f->part = f->start.flags & COLOR_LUT_GRADE_MONO ? TEST : 1u; }
static int next_part(GradeFit *f) {
    const uint32_t at = f->part++;
    if (at < GREY) {
        if (at == 1u) for (uint32_t i = 0; i < 3u * 65u; ++i) f->trial.curve[i / 65u][i % 65u] = f->start.curve[i / 65u][i % 65u];
        collect_chroma(f, &f->trial, (at - 1u) * (FIT_COLORS / COLOR_PARTS), at * (FIT_COLORS / COLOR_PARTS));
        if (at + 1u == GREY) fit_chroma(f, &f->trial);
    }
    else if (at < TEST) fit_grey(f, &f->trial);
    else score(f, &f->trial, (at - TEST) * (FIT_TESTS / TEST_PARTS), (at - TEST + 1u) * (FIT_TESTS / TEST_PARTS));
    return at + 1u == DONE;
}
_Static_assert(FIT_COLORS % COLOR_PARTS == 0 && FIT_TESTS % TEST_PARTS == 0, "all of them");

/* black and white: only how much of red, green and blue. One way, and the other if that is no better */
static int next_mono(GradeFit *f) {
    static const uint8_t pair[3][2] = {{0, 1}, {1, 2}, {0, 2}};
    if (!f->at) {
        f->at = 1u;
        f->way = 2u;
        f->trial = f->best;
        try_it(f);
        return 0;
    }
    if (f->way == 2u) {
        const uint32_t n = ++f->at - 2u;
        if (n == 36u) return 1;                         /* 128, 128, 64, 64 .. 4, 4 */
        if (n % 3u == 0u) {                             /* a size once more only if it was of use */
            if ((n / 3u & 1u) && !f->moved) { f->at += 2u; return 0; }
            f->moved = 0u;
        }
        f->way = 0u;
    }
    const uint32_t n = f->at - 2u, a = pair[n % 3u][0], b = pair[n % 3u][1];
    const int32_t by = 128 >> n / 6u, way = f->way++ ? -by : by;
    const int32_t x = f->best.matrix[a] + way, y = f->best.matrix[b] - way;
    if (x < 0 || y < 0) return 0;
    f->trial = f->best;
    for (uint32_t r = 0; r < 9u; r += 3u) { f->trial.matrix[r + a] = (int16_t)x; f->trial.matrix[r + b] = (int16_t)y; }
    try_it(f);
    return 0;
}

static int next_color(GradeFit *f) {
    static const uint8_t off[6] = {1, 2, 3, 5, 6, 7};
    static const int16_t by[3] = {32, 12, 4};
    const uint32_t at = f->at++;
    if (at < 3u) {                                      /* all of the first matrix, none, half */
        f->trial = f->start;
        for (uint32_t r = 0; r < 3u; ++r) {
            int16_t *m = f->trial.matrix + 3u * r;
            for (uint32_t k = 0; k < 3u && at; ++k) m[k] = (int16_t)(at == 1u ? 0 : nearest((float)m[k] * 0.5f));
            m[r] = (int16_t)(m[r] + 1024 - (m[0] + m[1] + m[2]));
        }
        try_it(f);
        return 0;
    }
    if (at == 3u + 3u * 6u * 2u) return 1;
    const uint32_t i = off[(at - 3u) / 2u % 6u], d = i / 3u * 4u;
    const int32_t way = (at - 3u) % 2u ? -by[(at - 3u) / 12u] : by[(at - 3u) / 12u];
    const int32_t x = f->best.matrix[i] + way, y = f->best.matrix[d] - way;
    if (x < -2048 || x > 2048 || y < -3072 || y > 3072) return 0;
    f->trial = f->best;
    f->trial.matrix[i] = (int16_t)x;
    f->trial.matrix[d] = (int16_t)y;
    try_it(f);
    return 0;
}

int grade_fit_step(GradeFit *f) {
    if (f->prepared < PREPARED) { prepare_part(f); return 0; }
    const int mono = (f->start.flags & COLOR_LUT_GRADE_MONO) != 0;
    if (!f->part) return mono ? next_mono(f) : next_color(f);
    if (!next_part(f)) return 0;
    f->part = 0u;
    if (!(f->sum < f->loss - 1e-5f)) return 0;
    f->loss = f->sum;
    f->best = f->trial;
    if (mono) { f->moved = 1u; f->way = 2u; }
    else if (f->at > 3u && !(f->at & 1u)) ++f->at;      /* the other direction is worse */
    return 0;
}
