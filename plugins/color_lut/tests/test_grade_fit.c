/* How near the settings of the hardware come to a recipe, and that they always are settings the camera accepts. */
#include <stdio.h>
#if !__has_include("port_color_lut.h")
int main(void) { puts("skipped: SDK with port_color_lut.h required"); return 0; }
#else
#include <assert.h>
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
        for (int k = 0; k < 3; ++k) assert(g->matrix[r + k] >= -4096 && g->matrix[r + k] <= 4096);
    }
    for (int k = 0; k < 3; ++k) for (int i = 0; i < 65; ++i) assert(g->curve[k][i] <= 4095);
    for (int k = 0; k < 6; ++k) for (int i = 0; i < 32; ++i) assert(abs(g->chroma[k][i]) <= (k < 4 ? 1024 : 512));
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
        forward(&fit_.best, r, g, b, got);
        oklab(want, a);
        oklab(got, c);
        sum += root((a[0] - c[0]) * (a[0] - c[0]) + (a[1] - c[1]) * (a[1] - c[1]) + (a[2] - c[2]) * (a[2] - c[2]));
    }
    return sum / 7.29;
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

int main(void) {
    static const double limit[9] = {0.3, 1.6, 6, 1e9, 1e9, 1e9, 1e9, 1e9, 1e9};  /* 2: the hardware mixes linear light, a cube does not */
    for (int kind = 0; kind < 9; ++kind) {
        cube_of(kind);
        const double d = fit((LutRecipe){.base = &raw});
        printf("cube %d: %.2f\n", kind, d);
        assert(d < limit[kind] && !(fit_.best.flags & COLOR_LUT_GRADE_MONO) == (kind < 2 || kind > 4));
    }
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
