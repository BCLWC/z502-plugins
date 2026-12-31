/* How near the settings of the hardware come to a recipe, and that they always are settings the camera accepts. */
#include <stdio.h>
#if !__has_include("port_color_lut.h")
int main(void) { puts("skipped: SDK with port_color_lut.h required"); return 0; }
#else
#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#define same same_in_cube
#include "../cube.c"
#undef same
#include "../grade_fit.c"

static LutRaw raw;
static LutBake bake;
static GradeFit fit_;

static void acceptable(const ColorLutGrade *g) {
    assert((g->flags & 1u) && !(g->flags & ~3u) && !g->reserved0 && !g->reserved1);
    for (int r = 0; r < 9; r += 3) {
        assert(g->matrix[r] + g->matrix[r + 1] + g->matrix[r + 2] == 1024);
        for (int k = 0; k < 3; ++k) assert(abs(g->matrix[r + k]) <= 4095);
    }
    for (int k = 0; k < 3; ++k) for (int i = 0; i < 65; ++i) assert(g->curve[k][i] <= 4095);
    for (int k = 0; k < 6; ++k) for (int i = 0; i < 32; ++i) assert(abs(g->chroma[k][i]) <= 511);
}
/* mean distance in OKLab times 100 over an even grid */
static double fit(LutRecipe q) {
    if (!q.base_strength) q.base_strength = 100;
    assert(lut_bake_begin(&bake, &q) == LUT_OK);
    int steps = 0;
    grade_fit_begin(&fit_, &bake);
    do assert(++steps < 800); while (!grade_fit_step(&fit_));
    acceptable(&fit_.best);
    double sum = 0;
    for (int i = 0; i < 729; ++i) {
        const float r = (float)(i / 81) / 8, g = (float)(i / 9 % 9) / 8, b = (float)(i % 9) / 8;
        V3 want, got, a, c;
        target(&bake, r, g, b, want);
        V3 in;
        source(r, g, b, in);
        forward(&fit_.best, in, got);
        oklab(want, a);
        oklab(got, c);
        sum += root((a[0] - c[0]) * (a[0] - c[0]) + (a[1] - c[1]) * (a[1] - c[1]) + (a[2] - c[2]) * (a[2] - c[2]));
    }
    return sum / 7.29;
}
/* the same for colours as they are in photos, not strong, and for skin: of the result of the last fit() */
static double natural(void) {
    double sum = 0;
    for (int i = 0; i < 248; ++i) {
        V3 in, want, got, x, a, c;
        if (i < 240) color_at(0.15f + 0.14f * (float)(i / 48), (float)(i % 48) * (2.0f / 3.0f), 0.35f, in);
        else for (int k = 0; k < 3; ++k) in[k] = skin[i - 240][k];
        for (int k = 0; k < 3; ++k) assert(in[k] >= 0.0f && in[k] <= 1.0f);
        target(&bake, in[0], in[1], in[2], want);
        source(in[0], in[1], in[2], x);
        forward(&fit_.best, x, got);
        oklab(want, a);
        oklab(got, c);
        sum += root((a[0] - c[0]) * (a[0] - c[0]) + (a[1] - c[1]) * (a[1] - c[1]) + (a[2] - c[2]) * (a[2] - c[2]));
    }
    return sum / 2.48;
}
/* bright skies of the last fit(): their blue is beyond what the photo holds, the recipe sees it at the end */
static double skies(void) {
    double sum = 0;
    for (uint32_t i = 0; i < 8; ++i) {
        V3 in, got, a, c;
        sky_color(&bake, i, in, a);
        forward(&fit_.best, in, got);
        oklab(got, c);
        sum += root((a[0] - c[0]) * (a[0] - c[0]) + (a[1] - c[1]) * (a[1] - c[1]) + (a[2] - c[2]) * (a[2] - c[2]));
    }
    return sum / 0.08;
}
/* a film as they are: each hue turned and darkened by its own, strong colours held back */
static double film(void) {
    raw.grid = 33;
    for (int i = 0; i < 33 * 33 * 33; ++i) {
        const double c[3] = {i % 33 / 32.0, i / 33 % 33 / 32.0, i / 1089 / 32.0}, y = 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2];
        const double u = 0.564 * (c[2] - y), v = 0.713 * (c[0] - y), m = root(u * u + v * v);
        /* cosine and sine of the hue h, of 2h and of 3h. Not from libm: the tests are linked without it. */
        const double c1 = m > 0 ? u / m : 1, s1 = m > 0 ? v / m : 0, c2 = c1 * c1 - s1 * s1, s2 = 2 * s1 * c1, c3 = 4 * c1 * c1 * c1 - 3 * c1;
        const double t = 0.25 * (s2 * 0.8253356149 + c2 * 0.5646424734) + 0.12 * c3, q = t * t;    /* h + t: sin(2h + 0.6) / 4 + 0.12 cos 3h */
        const double ct = 1 - q / 2 * (1 - q / 12 * (1 - q / 30 * (1 - q / 56))), st = t * (1 - q / 6 * (1 - q / 20 * (1 - q / 42)));
        const double n = 1.35 * m / (1 + 0.9 * m) * (1 + 0.2 * (c2 * 0.5403023059 + s2 * 0.8414709848));    /* cos(2h - 1) */
        const double z = y - 0.35 * m * (1 + s1 * 0.8775825619 + c1 * 0.4794255386);                        /* sin(h + 0.5) */
        const double a = n * (c1 * ct - s1 * st), b = n * (s1 * ct + c1 * st);
        const double o[3] = {z + 1.402 * b, z - 0.344136 * a - 0.714136 * b, z + 1.772 * a};
        for (int k = 0; k < 3; ++k) raw.node[i][k] = (uint16_t)(fmin(1, fmax(0, o[k])) * 65535 + 0.5);
    }
    printf("film: %.2f\n", fit((LutRecipe){.base = &raw}));
    return natural();
}
static void cube_of(int kind) {
    uint32_t seed = 7;
    raw.grid = 17;
    for (int i = 0; i < 17 * 17 * 17; ++i) {
        double c[3] = {i % 17 / 16.0, i / 17 % 17 / 16.0, i / 289 / 16.0}, o[3];
        const double y = 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2];
        for (int k = 0; k < 3; ++k) {
            seed = seed * 1103515245u + 12345u;
            switch (kind) {
            case 0: o[k] = c[k]; break;
            case 1: o[k] = y + 0.7 * (c[k] - y); o[k] = 0.05 + 0.9 * o[k] * o[k] * (3 - 2 * o[k]); break;  /* faded film */
            case 2: o[k] = y * (k == 2 ? 0.85 : 1); break;                      /* toned black and white */
            case 3: o[k] = 0; break;
            case 4: o[k] = 1; break;
            case 5: o[k] = 1 - c[k]; break;                                     /* nothing the hardware could do */
            case 6: o[k] = c[(k + 1) % 3]; break;
            case 7: o[k] = (seed >> 16) / 65535.0; break;
            default: o[k] = c[k] > 0.5; break;
            }
            raw.node[i][k] = (uint16_t)(o[k] * 65535 + 0.5);
        }
    }
}

/* Photos of the camera: one setting each, a colour of the photo without a grade, and what came out. 2026-12-29 */
enum { ALL_UP = 1, ALL_DOWN = 2, GREEN_UP = 5, G_FROM_B = 8, LESS = 10, TURNED = 11, SECTORS = 12, LIGHT_CB = 13 };
static const uint8_t measured[][7] = {
    {1, 92, 38, 120, 113, 59, 141},
    {1, 193, 88, 117, 208, 108, 135},
    {1, 199, 139, 55, 213, 156, 74},
    {1, 83, 201, 63, 101, 215, 82},
    {1, 53, 107, 93, 74, 128, 114},
    {1, 33, 52, 124, 52, 72, 147},
    {2, 203, 162, 238, 188, 147, 225},
    {2, 193, 88, 117, 174, 65, 95},
    {2, 202, 202, 120, 188, 190, 106},
    {2, 83, 201, 63, 63, 186, 43},
    {2, 125, 203, 153, 108, 190, 137},
    {2, 33, 52, 124, 16, 35, 100},
    {5, 179, 165, 240, 162, 191, 222},
    {5, 193, 88, 117, 182, 118, 102},
    {5, 202, 202, 120, 182, 220, 105},
    {5, 128, 196, 110, 113, 214, 96},
    {5, 53, 107, 93, 41, 136, 76},
    {5, 33, 52, 124, 24, 85, 107},
    {8, 179, 165, 240, 166, 181, 230},
    {8, 193, 88, 117, 192, 90, 115},
    {8, 199, 139, 55, 203, 125, 65},
    {8, 86, 103, 46, 88, 90, 50},
    {8, 53, 107, 93, 52, 106, 93},
    {8, 33, 52, 124, 26, 72, 114},
    {10, 179, 165, 240, 179, 169, 226},
    {10, 193, 88, 117, 174, 96, 117},
    {10, 199, 139, 55, 185, 142, 74},
    {10, 86, 103, 46, 87, 100, 56},
    {10, 53, 107, 93, 61, 103, 92},
    {10, 36, 68, 121, 42, 66, 106},
    {11, 179, 165, 240, 189, 162, 237},
    {11, 193, 88, 117, 188, 93, 95},
    {11, 202, 202, 120, 189, 209, 122},
    {11, 83, 201, 63, 72, 204, 85},
    {11, 53, 107, 93, 54, 105, 102},
    {11, 36, 68, 121, 45, 63, 126},
    {12, 49, 22, 128, 49, 21, 138},
    {12, 193, 88, 117, 192, 88, 117},
    {12, 199, 139, 55, 198, 140, 55},
    {12, 86, 103, 46, 87, 99, 58},
    {12, 53, 107, 93, 55, 105, 93},
    {12, 36, 68, 121, 27, 72, 138},
    {13, 92, 38, 120, 97, 44, 125},
    {13, 193, 88, 117, 192, 88, 115},
    {13, 202, 202, 120, 197, 197, 114},
    {13, 86, 103, 46, 80, 98, 41},
    {13, 53, 107, 93, 52, 107, 93},
    {13, 33, 52, 124, 39, 59, 132},
};
static void setting(uint32_t i, ColorLutGrade *g) {
    *g = (ColorLutGrade){.matrix = {1024, 0, 0, 0, 1024, 0, 0, 0, 1024}, .flags = COLOR_LUT_GRADE_VALID};
    for (int k = 0; k < 3; ++k)
        for (int n = 0; n < 65; ++n) {
            const int v = (n == 64 ? 4095 : 64 * n) + (i == ALL_UP || (i == GREEN_UP && k == 1) ? 164 : i == ALL_DOWN ? -164 : 0);
            g->curve[k][n] = (uint16_t)(v < 0 ? 0 : v > 4095 ? 4095 : v);
        }
    if (i == G_FROM_B) { g->matrix[4] = 768; g->matrix[5] = 256; }
    for (int n = 0; n < 32; ++n) {
        g->chroma[0][n] = g->chroma[3][n] = i == LESS ? 154 : i == TURNED ? 241 : i == SECTORS && n < 12 ? (n < 8 ? 128 : 384) : 256;
        if (i == TURNED) { g->chroma[1][n] = -88; g->chroma[2][n] = 88; }
        if (i == LIGHT_CB) g->chroma[4][n] = 64;
    }
}
static void as_measured(void) {
    double sum = 0, changed = 0, most = 0;
    const int rows = (int)(sizeof(measured) / sizeof(*measured));
    for (int i = 0; i < rows; ++i) {
        const uint8_t *m = measured[i];
        ColorLutGrade g;
        V3 in, out;
        setting(m[0], &g);
        for (int k = 0; k < 6; ++k)             /* then in one of the two sets alone, the other was the camera's */
            for (int n = 0; n < 32; ++n) {
                const float same = k == 0 || k == 3 ? 256.0f : 0.0f;
                g.chroma[k][n] = (int16_t)nearest(same + 0.5724f * ((float)g.chroma[k][n] - same));
            }
        source((float)m[1] / 255.0f, (float)m[2] / 255.0f, (float)m[3] / 255.0f, in);
        forward(&g, in, out);
        for (int k = 0; k < 3; ++k) {
            const double d = size(255.0f * out[k] - (float)m[4 + k]);
            sum += d / 3 / rows;
            changed += (double)abs(m[4 + k] - m[1 + k]) / 3 / rows;
            if (d > most) most = d;
        }
    }
    printf("photos of the camera: %.1f levels off, %.0f at most; the settings changed them by %.1f\n", sum, most, changed);
    assert(sum < 2.5 && most < 16 && changed > 6);
    uint32_t seen = 0;
    for (uint32_t i = 0; i < 32; ++i) seen |= 1u << place(i);
    assert(seen == UINT32_MAX);
    /* nothing changes with a grade that says so */
    ColorLutGrade g;
    setting(0, &g);
    for (int i = 0; i < 729; ++i) {
        const V3 c = {(float)(i / 81) / 8, (float)(i / 9 % 9) / 8, (float)(i % 9) / 8};
        V3 in, out;
        source(c[0], c[1], c[2], in);
        forward(&g, in, out);
        for (int k = 0; k < 3; ++k) assert(size(out[k] - c[k]) < 0.02f);
    }
}

/* Hue-selective neutral B&W LUTs: compare ZeroChroma+dY against the MONO matrix-only path on the same LUT. */
static double bw_filter(int kind) {
    raw.grid = 33;
    for (int i = 0; i < 33 * 33 * 33; ++i) {
        const double c[3] = {i % 33 / 32.0, i / 33 % 33 / 32.0, i / 1089 / 32.0};
        const double y = 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2];
        const double u = 0.564 * (c[2] - y), v = 0.713 * (c[0] - y), m = root(u * u + v * v);
        double out_y;
        if (kind == 0) {
            /* High-contrast red-filter B&W (Tri-X style: brighten reds/oranges, darken blues/cyans) */
            const double w = 0.62 * c[0] + 0.30 * c[1] + 0.08 * c[2];
            const double boosted = w + 0.18 * (v - 0.85 * u);
            const double cl = fmin(1.0, fmax(0.0, boosted));
            out_y = cl * cl * (3.0 - 2.0 * cl);
        } else {
            /* Non-linear hue-selective B&W: impossible for a 3x3 matrix alone (depends on cos(2h)) */
            const double c1 = m > 0.0 ? u / m : 1.0, s1 = m > 0.0 ? v / m : 0.0;
            const double c2 = c1 * c1 - s1 * s1;
            const double cl = fmin(1.0, fmax(0.0, y + 0.45 * m * c2));
            out_y = 0.03 + 0.94 * cl;
        }
        const uint16_t q = (uint16_t)(out_y * 65535.0 + 0.5);
        raw.node[i][0] = raw.node[i][1] = raw.node[i][2] = q;
    }
    const double d_grid = fit((LutRecipe){.base = &raw});
    const double d_nat = natural();
    assert(!(fit_.best.flags & COLOR_LUT_GRADE_MONO));
    int nonzero_dy = 0;
    for (int i = 0; i < 32; ++i) {
        for (int k = 0; k < 4; ++k) assert(fit_.best.chroma[k][i] == 0);
        if (fit_.best.chroma[4][i] || fit_.best.chroma[5][i]) nonzero_dy = 1;
    }
    assert(nonzero_dy);
    for (int i = 0; i < 64; ++i) {
        V3 in, x, got;
        color_at(0.2f + 0.15f * (float)(i / 16), (float)(i % 16) * 2.0f, 0.7f, in);
        source(in[0], in[1], in[2], x);
        forward(&fit_.best, x, got);
        assert(size(got[0] - got[1]) < 1e-5f && size(got[1] - got[2]) < 1e-5f);
    }
    printf("bw_filter %d: grid %.2f, natural %.2f (ZeroChroma+dY)\n", kind, d_grid, d_nat);
    return d_nat;
}

int main(void) {
    as_measured();
    static const double limit[9] = {0.1, 1.3, 2, 1e9, 1e9, 1e9, 1.3, 1e9, 1e9};
    for (int kind = 0; kind < 9; ++kind) {
        cube_of(kind);
        const double d = fit((LutRecipe){.base = &raw});
        printf("cube %d: %.2f, colours as in photos %.2f\n", kind, d, natural());
        assert(d < limit[kind] && !(fit_.best.flags & COLOR_LUT_GRADE_MONO) == (kind < 2 || kind > 4));
    }
    const double as_film = film();
    printf("film: colours as in photos %.2f\n", as_film);
    const double as_sky = skies();
    printf("film: bright skies %.2f\n", as_sky);
    assert(as_sky < 2.2);                      /* 2.73 without them in the fit */
    assert(as_film < 0.8);                      /* 1.53 before 0.10.0 */
    const double bw_red = bw_filter(0);
    const double bw_nl = bw_filter(1);
    assert(bw_red < 1.0 && bw_nl < 0.3);     /* MONO-only: natural 3.04 (grid 8.00) and 2.30 (grid 6.66) */
    /* the other parts of a recipe, alone and all at their ends */
    cube_of(1);
    assert(fit((LutRecipe){.wb_ab = 5, .shadow = 2}) < 1.2);
    assert(fit((LutRecipe){.saturation = 3, .highlight = -2}) < 1.6);
    for (int i = 0; i < 128; ++i)
        (void)fit((LutRecipe){.base = i & 1 ? &raw : 0, .wb_ab = i & 2 ? 9 : -9, .wb_gm = i & 4 ? 9 : -9, .highlight = i & 8 ? 4 : -4,
                              .shadow = i & 16 ? 4 : -4, .saturation = i & 32 ? 4 : -4, .chrome = i & 64 ? 2 : 0, .chrome_blue = 2});
    /* the same again gives the same: nothing is left of the one before */
    const ColorLutGrade g = fit_.best;
    cube_of(5);
    (void)fit((LutRecipe){.base = &raw});
    cube_of(1);
    (void)fit((LutRecipe){.base = &raw, .wb_ab = 9, .wb_gm = 9, .highlight = 4, .shadow = 4, .saturation = 4, .chrome = 2, .chrome_blue = 2});
    assert(!memcmp(&g, &fit_.best, sizeof(g)));
    return 0;
}
#endif
