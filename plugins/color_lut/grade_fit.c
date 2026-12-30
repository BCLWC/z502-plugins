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
#elif defined(__x86_64__) /* the tests on a computer, without the mathematics library */
    float r;
    __asm__("sqrtss %1, %0" : "=x"(r) : "x"(x));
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

/* c: after the curves, d: what the sectors make of its colour differences, and add to its brightness */
static void photo_of(const V3 c, const V3 d, V3 out) {
    const float above = c[0] * (1.0f / 255.0f) - LIGHT_LESS_FROM;
    const float share = above > 0.0f ? SECTOR_LIGHT * unit(1.0f - LIGHT_LESS * above) : SECTOR_LIGHT;
    const float y = c[0] + MIX_LIGHT[0] * c[1] + MIX_LIGHT[1] * c[2] + share * d[2];
    const float cb = MIX[0] * d[0] + MIX[1] * d[1], cr = MIX[2] * d[0] + MIX[3] * d[1];
    out[0] = unit((y + 1.402f * cr) * (1.0f / 255.0f));
    out[1] = unit((y - 0.344136f * cb - 0.714136f * cr) * (1.0f / 255.0f));
    out[2] = unit((y + 1.772f * cb) * (1.0f / 255.0f));
}

static void forward(const ColorLutGrade *g, const V3 in, V3 out) {
    V3 c;
    matrix_and_curves(g, in, c);
    /* from the middle of a sector to that of the next one goes over into the other */
    const float at = angle(c[2], c[1]) * (16.0f / 3.14159265f) + 31.5f;
    const uint32_t i = (uint32_t)at, a = place(i & 31u), b = place((i + 1u) & 31u);
    const float part = at - (float)i;
    V3 d;
    for (uint32_t k = 0; k < 3u; ++k) {
        const int16_t *u = g->chroma[2u * k], *v = g->chroma[2u * k + 1u];
        d[k] = (((float)u[a] + (float)(u[b] - u[a]) * part) * c[1] + ((float)v[a] + (float)(v[b] - v[a]) * part) * c[2]) * (1.0f / 256.0f);
    }
    photo_of(c, d, out);
}

/* The eye sees less of a difference between strong colours. How much of it counts, of the two that are not brightness */
static float counted(const V3 lab) { return 1.0f / (1.0f + 3.0f * root(lab[1] * lab[1] + lab[2] * lab[2])); }

static void score(GradeFit *f, const ColorLutGrade *g, uint32_t first, uint32_t end) {
    if (!first) f->sum = 0.0f;
    for (uint32_t i = first; i < end; ++i) {
        V3 c, lab;
        forward(g, f->test[i].in, c);
        oklab(c, lab);
        const float *const want = f->test[i].lab, part = counted(want);
        const float l = lab[0] - want[0], a = part * (lab[1] - want[1]), b = part * (lab[2] - want[2]);
        f->sum += f->test[i].w * root(l * l + a * a + b * b);
    }
}

/* ---- the hue sectors ----
 * A change of (Cb, Cr, Y) for each of the 32 borders, linear in between, so that there is no step from one sector to the
 * next. Least squares of the difference that is seen, in a few rounds because that is not linear; smooth around the circle. */
enum { ROUNDS = 3, ALIKE = 300 };                       /* ALIKE: how much neighbours are kept together */
static const uint8_t entry[3][3] = {{0, 1, 2}, {1, 3, 4}, {2, 4, 5}};     /* of a symmetric matrix */

static void collect_sectors(GradeFit *f, const ColorLutGrade *g, uint32_t first, uint32_t end) {
    if (!first) for (uint32_t i = 0; i < 32u; ++i) {
        for (uint32_t k = 0; k < 6u; ++k) f->own[i][k] = f->both[i][k] = 0.0f;
        for (uint32_t k = 0; k < 3u; ++k) f->pull[i][k] = 0.0f;
    }
    for (uint32_t n = first; n < end; ++n) {
        const float *const want = f->color[n].lab;
        V3 c, out, lab, by[3], off;
        matrix_and_curves(g, f->color[n].in, c);
        const float u = c[1], v = c[2];
        const uint32_t i = sector(u, v), j = (i + 1u) & 31u;
        const float a = (u * ray_sin(j) - v * ray_cos(j)) * (1.0f / RAY_DET), b = (v * ray_cos(i) - u * ray_sin(i)) * (1.0f / RAY_DET);
        V3 d = {u, v, 0.0f};
        for (uint32_t k = 0; k < 3u; ++k) d[k] += a * f->border[i][k] + b * f->border[j][k];
        photo_of(c, d, out);
        oklab(out, lab);
        for (uint32_t k = 0; k < 3u; ++k) {             /* what 2 more of each do */
            V3 more = {d[0], d[1], d[2]};
            more[k] += 2.0f;
            photo_of(c, more, out);
            oklab(out, by[k]);
            for (uint32_t m = 0; m < 3u; ++m) by[k][m] = (by[k][m] - lab[m]) * 0.5f;
        }
        const float part = counted(want) * counted(want);
        for (uint32_t m = 0; m < 3u; ++m) off[m] = want[m] - lab[m];
        /* a colour that cannot be reached must not pull all the others with it */
        const float far = root(off[0] * off[0] + part * (off[1] * off[1] + off[2] * off[2]));
        const float w = f->color[n].w * 10000.0f / (1.0f + 20.0f * far);
        for (uint32_t k = 0; k < 3u; ++k) {
            const float x = w * by[k][0], y = w * part * by[k][1], z = w * part * by[k][2];
            const float to = x * off[0] + y * off[1] + z * off[2];
            f->pull[i][k] += a * to;
            f->pull[j][k] += b * to;
            for (uint32_t m = k; m < 3u; ++m) {
                const float t = x * by[m][0] + y * by[m][1] + z * by[m][2];
                f->own[i][entry[k][m]] += a * a * t;
                f->own[j][entry[k][m]] += b * b * t;
                f->both[i][entry[k][m]] += a * b * t;
            }
        }
    }
}

static void fit_sectors(GradeFit *f, ColorLutGrade *g) {
    float (*const at)[3] = f->border;
    V3 to[32];
    /* from here on for the numbers themselves, not for how much they change */
    for (uint32_t i = 0; i < 32u; ++i)
        for (uint32_t k = 0; k < 3u; ++k) {
            const uint32_t before = (i - 1u) & 31u, after = (i + 1u) & 31u;
            to[i][k] = f->pull[i][k];
            for (uint32_t m = 0; m < 3u; ++m) {
                const uint32_t e = entry[k][m];
                to[i][k] += f->own[i][e] * at[i][m] + f->both[before][e] * at[before][m] + f->both[i][e] * at[after][m];
            }
        }
    for (uint32_t round = 0; round < 40u; ++round)
        for (uint32_t i = 0; i < 32u; ++i) {
            const uint32_t before = (i - 1u) & 31u, after = (i + 1u) & 31u;
            for (uint32_t k = 0; k < 3u; ++k) {
                float x = to[i][k] + (float)ALIKE * (4.0f * (at[before][k] + at[after][k]) - at[(i - 2u) & 31u][k] - at[(i + 2u) & 31u][k]);
                for (uint32_t m = 0; m < 3u; ++m) {
                    const uint32_t e = entry[k][m];
                    x -= f->both[before][e] * at[before][m] + f->both[i][e] * at[after][m] + (m == k ? 0.0f : f->own[i][e] * at[i][m]);
                }
                at[i][k] = x / (f->own[i][entry[k][k]] + 6.0f * (float)ALIKE + 0.5f);
            }
        }
    const int32_t top = 511;      /* the registers have 10 signed bits */
    for (uint32_t k = 0; k < 3u; ++k)
        for (uint32_t i = 0; i < 32u; ++i) {
            const uint32_t j = (i + 1u) & 31u;
            const float du = (at[i][k] * ray_sin(j) - at[j][k] * ray_sin(i)) * (1.0f / RAY_DET) + (k == 0u ? 1.0f : 0.0f);
            const float dv = (at[j][k] * ray_cos(i) - at[i][k] * ray_cos(j)) * (1.0f / RAY_DET) + (k == 1u ? 1.0f : 0.0f);
            g->chroma[2u * k][place(i)] = (int16_t)limited(nearest(256.0f * du), -top, top);
            g->chroma[2u * k + 1u][place(i)] = (int16_t)limited(nearest(256.0f * dv), -top, top);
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

/* Luminance-only 32-sector solver for neutral B&W (ZeroChroma + dY): keeps chroma rows zeroed and leaves flags MONO-clear
 * so the camera applies all 32 hue-sector luminance weights without dropping tinting on toned B&W LUTs. */
static void collect_sectors_mono(GradeFit *f, const ColorLutGrade *g, uint32_t first, uint32_t end) {
    if (!first) for (uint32_t i = 0; i < 32u; ++i) {
        f->own[i][5] = f->both[i][5] = 0.0f;
        f->pull[i][2] = 0.0f;
    }
    for (uint32_t n = first; n < end; ++n) {
        const float want_l = f->color[n].lab[0];
        V3 c, out, lab, more_out, more_lab;
        matrix_and_curves(g, f->color[n].in, c);
        const float u = c[1], v = c[2];
        const uint32_t i = sector(u, v), j = (i + 1u) & 31u;
        const float a = (u * ray_sin(j) - v * ray_cos(j)) * (1.0f / RAY_DET), b = (v * ray_cos(i) - u * ray_sin(i)) * (1.0f / RAY_DET);
        V3 d = {0.0f, 0.0f, a * f->border[i][2] + b * f->border[j][2]};
        photo_of(c, d, out);
        oklab(out, lab);
        V3 more = {0.0f, 0.0f, d[2] + 2.0f};
        photo_of(c, more, more_out);
        oklab(more_out, more_lab);
        const float dl = (more_lab[0] - lab[0]) * 0.5f;
        const float off = want_l - lab[0];
        const float w = f->color[n].w * 10000.0f / (1.0f + 20.0f * size(off));
        const float x = w * dl;
        const float to = x * off;
        const float t = x * dl;
        f->pull[i][2] += a * to;
        f->pull[j][2] += b * to;
        f->own[i][5] += a * a * t;
        f->own[j][5] += b * b * t;
        f->both[i][5] += a * b * t;
    }
}

static void fit_sectors_mono(GradeFit *f, ColorLutGrade *g) {
    float (*const at)[3] = f->border;
    float to[32];
    for (uint32_t i = 0; i < 32u; ++i) {
        const uint32_t before = (i - 1u) & 31u, after = (i + 1u) & 31u;
        to[i] = f->pull[i][2] + f->own[i][5] * at[i][2] + f->both[before][5] * at[before][2] + f->both[i][5] * at[after][2];
    }
    for (uint32_t round = 0; round < 40u; ++round)
        for (uint32_t i = 0; i < 32u; ++i) {
            const uint32_t before = (i - 1u) & 31u, after = (i + 1u) & 31u;
            const float x = to[i] + (float)ALIKE * (4.0f * (at[before][2] + at[after][2]) - at[(i - 2u) & 31u][2] - at[(i + 2u) & 31u][2])
                          - f->both[before][5] * at[before][2] - f->both[i][5] * at[after][2];
            at[i][2] = x / (f->own[i][5] + 6.0f * (float)ALIKE + 0.5f);
        }
    const int32_t top = 511;
    for (uint32_t k = 0; k < 4u; ++k)
        for (uint32_t i = 0; i < 32u; ++i) g->chroma[k][i] = 0;
    for (uint32_t i = 0; i < 32u; ++i) {
        const uint32_t j = (i + 1u) & 31u;
        const float du = (at[i][2] * ray_sin(j) - at[j][2] * ray_sin(i)) * (1.0f / RAY_DET);
        const float dv = (at[j][2] * ray_cos(i) - at[i][2] * ray_cos(j)) * (1.0f / RAY_DET);
        g->chroma[4][place(i)] = (int16_t)limited(nearest(256.0f * du), -top, top);
        g->chroma[5][place(i)] = (int16_t)limited(nearest(256.0f * dv), -top, top);
    }
}

static int neutral_grey(const GradeFit *f) {
    for (uint32_t i = GREY_FIRST; i <= GREY_LAST; ++i) {
        V3 o;
        to_ycc(f->grey[i], o);
        if (size(o[1]) > 1.5f || size(o[2]) > 1.5f) return 0;
    }
    return 1;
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

/* A colour of this brightness and hue (0..32, as the sectors), `strength` of the strongest there is. Evenly spread over
 * red, green and blue most would be stronger than nearly all that is in a photo. */
static void color_at(float light, float hue, float strength, V3 c) {
    const uint32_t i = (uint32_t)hue;
    const float part = hue - (float)i, x = ray_cos(i) + (ray_cos(i + 1u) - ray_cos(i)) * part, y = ray_sin(i) + (ray_sin(i + 1u) - ray_sin(i)) * part;
    const V3 d = {1.402f * y, -0.344136f * x - 0.714136f * y, 1.772f * x};
    float most = 1.0f;
    for (uint32_t k = 0; k < 3u; ++k) {
        if (size(d[k]) < 0.0001f) continue;
        const float room = ((d[k] > 0.0f ? 0.98f : 0.02f) - light) / d[k];
        if (room < most) most = room;
    }
    for (uint32_t k = 0; k < 3u; ++k) c[k] = light + most * strength * d[k];
}

static void add_test(GradeFit *f, uint32_t i, const LutBake *b, const V3 in, float w) {
    V3 c;
    target(b, in[0], in[1], in[2], c);
    source(in[0], in[1], in[2], f->test[i].in);
    f->test[i].w = w;
    oklab(c, f->test[i].lab);
}
static void add_color(GradeFit *f, uint32_t i, const LutBake *b, const V3 in, float w) {
    V3 c;
    target(b, in[0], in[1], in[2], c);
    source(in[0], in[1], in[2], f->color[i].in);
    f->color[i].w = w;
    oklab(c, f->color[i].lab);
}

/* Bright skies. Their blue is more than a photo can hold: the hardware still has it, the recipe is for what is in the
 * photo, where it is 1. Seen in photos of a screen at two exposures: up to 0.2 more, the camera holds back the rest. */
static const float sky[8][3] = {{0.54f, 0.77f, 1.03f}, {0.42f, 0.71f, 1.07f}, {0.65f, 0.83f, 1.02f}, {0.32f, 0.63f, 1.10f},
                                {0.36f, 0.80f, 1.06f}, {0.48f, 0.64f, 1.10f}, {0.75f, 0.88f, 1.01f}, {0.68f, 0.75f, 1.05f}};
static void sky_color(const LutBake *b, uint32_t i, V3 in, float lab[3]) {
    V3 c;
    target(b, sky[i][0], sky[i][1], 1.0f, c);
    source(sky[i][0], sky[i][1], sky[i][2], in);
    oklab(c, lab);
}

void grade_fit_begin(GradeFit *f, const LutBake *b) {
    f->from = b;
    f->prepared = f->at = f->moved = f->part = f->way = f->mono_phase = 0u;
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
        for (uint32_t i = 0; i < 8u; ++i) {
            add_test(f, 128u + i, b, skin[i], 4.0f);
            sky_color(b, i, f->test[136u + i].in, f->test[136u + i].lab);
            f->test[136u + i].w = 1.0f;
        }
    } else if (at < FIRST) {
        for (uint32_t i = (at - 1u) * PREPARE_TESTS; i < at * PREPARE_TESTS; ++i) {
            V3 c;
            for (uint32_t k = 0; k < 3u; ++k) { f->seed = f->seed * 1664525u + 1013904223u; c[k] = (float)(f->seed >> 16) * (1.0f / 65535.0f); }
            V3 in;
            color_at(0.1f + 0.8f * c[0], 31.99f * c[1], c[2], in);
            add_test(f, i, b, in, 1.0f);
        }
    } else if (at == FIRST) {
        if (monochrome(b)) {
            g->flags |= COLOR_LUT_GRADE_MONO;
            for (uint32_t i = 0; i < 9u; ++i) g->matrix[i] = i % 3u == 0u ? 306 : i % 3u == 1u ? 601 : 117;
            if (neutral_grey(f)) {
                f->mono_phase = 1u;
                for (uint32_t i = 0; i < 8u; ++i) {
                    add_color(f, 216u + i, b, skin[i], 3.5f);
                    sky_color(b, i, f->color[224u + i].in, f->color[224u + i].lab);
                    f->color[224u + i].w = 2.0f;
                }
            } else {
                f->prepared = PREPARED;
            }
        } else {
            first_matrix(b, g);
            for (uint32_t i = 0; i < 8u; ++i) {
                add_color(f, 216u + i, b, skin[i], 3.5f);
                sky_color(b, i, f->color[224u + i].in, f->color[224u + i].lab);
                f->color[224u + i].w = 2.0f;
            }
        }
        f->best = *g;
        f->loss = 1e30f;
    } else {
        static const float strength[3] = {0.25f, 0.55f, 0.9f}, weight[3] = {2.5f, 1.0f, 0.5f};
        for (uint32_t i = (at - FIRST - 1u) * PREPARE_COLORS; i < (at - FIRST) * PREPARE_COLORS; ++i) {   /* 4 x 18 hues x 3 */
            V3 in;
            color_at(0.2f * (float)(i / 54u + 1u), (float)(i / 3u % 18u) * (32.0f / 18.0f) + (i % 3u == 1u ? 0.89f : 0.0f), strength[i % 3u], in);
            add_color(f, i, b, in, weight[i % 3u]);
        }
    }
}

/* ---- step ---- */
enum { COLOR_PARTS = ROUNDS, GREY_PARTS = 6, TEST_PARTS = 2, GREY = 1 + COLOR_PARTS, TEST = GREY + GREY_PARTS, DONE = TEST + TEST_PARTS };

/* f->trial has a matrix: complete it and see how good it is, a part for each call. 1: that was the last */
static void try_it(GradeFit *f) { f->part = f->mono_phase >= 2u ? 1u : (f->start.flags & COLOR_LUT_GRADE_MONO ? TEST : 1u); }
static int next_part(GradeFit *f) {
    const uint32_t at = f->part++;
    if (at < GREY) {
        if (at == 1u) for (uint32_t i = 0; i < 3u * 65u; ++i) f->trial.curve[i / 65u][i % 65u] = f->start.curve[i / 65u][i % 65u];
        if (at == 1u) for (uint32_t i = 0; i < 3u * 32u; ++i) f->border[i / 3u][i % 3u] = 0.0f;
        const uint32_t part = (at - 1u) % (COLOR_PARTS / ROUNDS), colors = FIT_COLORS * ROUNDS / COLOR_PARTS;
        if (f->mono_phase >= 2u) {
            collect_sectors_mono(f, &f->trial, part * colors, (part + 1u) * colors);
            if ((part + 1u) * colors == FIT_COLORS) fit_sectors_mono(f, &f->trial);
            if (at == COLOR_PARTS) f->part = TEST;
        } else {
            collect_sectors(f, &f->trial, part * colors, (part + 1u) * colors);
            if ((part + 1u) * colors == FIT_COLORS) fit_sectors(f, &f->trial);
        }
    }
    else if (at < TEST) fit_grey(f, &f->trial);
    else score(f, &f->trial, (at - TEST) * (FIT_TESTS / TEST_PARTS), (at - TEST + 1u) * (FIT_TESTS / TEST_PARTS));
    return at + 1u == DONE;
}
_Static_assert(COLOR_PARTS % ROUNDS == 0 && FIT_COLORS % (COLOR_PARTS / ROUNDS) == 0 && FIT_TESTS % TEST_PARTS == 0, "all of them");

static int next_mono_deltay(GradeFit *f) {
    if (f->mono_phase == 3u) { f->mono_phase = 4u; return 1; }
    if (f->mono_phase == 1u) {
        for (uint32_t i = 0; i < 9u; ++i) f->mono_matrix[i] = f->best.matrix[i];
        f->mono_phase = 2u;
        f->trial = (ColorLutGrade){.matrix = {1024, 0, 0, 0, 1024, 0, 0, 0, 1024}, .flags = COLOR_LUT_GRADE_VALID};
    } else {
        f->mono_phase = 3u;
        f->trial = (ColorLutGrade){.flags = COLOR_LUT_GRADE_VALID};
        for (uint32_t r = 0; r < 3u; ++r) {
            int16_t *m = f->trial.matrix + 3u * r;
            int32_t sum = 0;
            for (uint32_t k = 0; k < 3u; ++k) {
                const int32_t id = k == r ? 1024 : 0;
                m[k] = (int16_t)limited(nearest(0.5f * (float)(id + f->mono_matrix[3u * r + k])), -4095, 4095);
                sum += m[k];
            }
            m[r] = (int16_t)limited((int32_t)m[r] + 1024 - sum, -4095, 4095);
        }
    }
    try_it(f);
    return 0;
}

/* black and white: only how much of red, green and blue. One way, and the other if that is no better */
static int next_mono(GradeFit *f) {
    static const uint8_t pair[3][2] = {{0, 1}, {1, 2}, {0, 2}};
    if (f->mono_phase >= 2u) return next_mono_deltay(f);
    if (!f->at) {
        f->at = 1u;
        f->way = 2u;
        f->trial = f->best;
        try_it(f);
        return 0;
    }
    if (f->way == 2u) {
        const uint32_t n = ++f->at - 2u;
        if (n == 36u) return f->mono_phase ? next_mono_deltay(f) : 1;     /* 128, 128, 64, 64 .. 4, 4 */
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
    const float need = f->mono_phase >= 2u ? 1e-4f : 1e-5f;
    if (!(f->sum < f->loss - need)) return 0;
    f->loss = f->sum;
    f->best = f->trial;
    if (f->mono_phase >= 2u) return 0;
    if (mono) { f->moved = 1u; f->way = 2u; }
    else if (f->at > 3u && !(f->at & 1u)) ++f->at;      /* the other direction is worse */
    return 0;
}
