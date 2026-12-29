/* .cube reader and table against the same calculation in floating point. No sample files: they are made here. */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../cube.c"

static char text[12 << 20];
static LutRaw a, b;
static uint8_t wire[LUT_MAX_NODES * 6];

/* a smooth, not symmetric look */
static void look(const double in[3], double out[3]) {
    out[0] = 0.05 + 0.9 * in[0] * in[0];
    out[1] = 0.8 * in[1] + 0.1 * in[2];
    out[2] = 1 - 0.7 * in[2] - 0.2 * in[0];
}
static size_t cube(int n) {
    char *o = text;
    o += snprintf(o, 200, "# made up\r\nTITLE \"x\"\r\nLUT_3D_SIZE %d\r\nDOMAIN_MIN 0 0 0\r\nDOMAIN_MAX 1.0 1.0 1e0\r\n\r\n", n);
    for (int i = 0; i < n * n * n; ++i) {
        const double in[3] = {i % n / (n - 1.0), i / n % n / (n - 1.0), i / n / n / (n - 1.0)};
        double out[3];
        look(in, out);
        o += snprintf(o, 200, i & 1 ? "%.7f %.7f %.7f\r\n" : "%.9e\t%.9e %.9e\n", out[0], out[1], out[2]);
    }
    return (size_t)(o - text);
}
static LutResult parse(LutRaw *raw, const char *data, size_t n, size_t piece) {
    LutParser p;
    assert(lut_parse_begin(&p, raw) == LUT_OK);
    for (size_t i = 0; i < n; i += piece) (void)lut_parse_feed(&p, data + i, n - i < piece ? n - i : piece);
    return lut_parse_end(&p);
}
static LutResult small(const char *data) {
    const LutResult r = parse(&b, data, strlen(data), 5);
    assert((r == LUT_OK) == (b.grid != 0));
    return r;
}
static uint32_t bake(const LutRecipe *q) {
    LutBake k;
    assert(lut_bake_begin(&k, q) == LUT_OK);
    const uint32_t n = k.grid * k.grid * k.grid;
    static uint8_t again[sizeof(wire)];
    lut_bake_nodes(&k, 0, n, wire);
    for (uint32_t i = 0; i < n; i += 106) lut_bake_nodes(&k, i, n - i < 106 ? n - i : 106, again + 6 * i);
    assert(!memcmp(wire, again, 6 * n));
    for (uint32_t i = 0; i < 6 * n; i += 2) assert((wire[i] | wire[i + 1] << 8) <= 16352);
    return k.grid;
}
static double value(uint32_t node, int k) { return (wire[6 * node + 2 * (uint32_t)k] | wire[6 * node + 2 * (uint32_t)k + 1] << 8) / 64.0; }
/* largest error of the table in 8 bit steps, against `strength` of the look */
static double compare(uint32_t g, double strength) {
    double worst = 0;
    for (uint32_t i = 0; i < g * g * g; ++i) {
        const double in[3] = {i % g / (g - 1.0), i / g % g / (g - 1.0), i / g / g / (g - 1.0)};
        double c[3], v[3];
        look(in, c);
        for (int k = 0; k < 3; ++k) c[k] = in[k] + strength * (c[k] - in[k]);
        v[0] = 0.299 * c[0] + 0.587 * c[1] + 0.114 * c[2];
        v[1] = (c[2] - v[0]) / 1.772 * 255 + 128;
        v[2] = (c[0] - v[0]) / 1.402 * 255 + 128;
        v[0] *= 255;
        for (int k = 0; k < 3; ++k) { const double d = fabs(v[k] - value(i, k)); if (d > worst) worst = d; }
    }
    return worst;
}

int main(void) {
    size_t n = cube(33);
    assert(parse(&a, text, n, n) == LUT_OK && a.grid == 33);
    for (size_t piece = 1; piece < 800; piece += 383) assert(parse(&b, text, n, piece) == LUT_OK && !memcmp(&a, &b, sizeof(a)));
    LutRecipe q = {.base = &a, .base_strength = 100};
    assert(bake(&q) == 33 && compare(33, 1) < 0.03);
    q.base_strength = 40;
    assert(bake(&q) == 33 && compare(33, 0.4) < 0.03);
    q = (LutRecipe){.style = &a, .style_strength = 100};
    assert(bake(&q) == 33 && compare(33, 1) < 0.03);

    /* the whole recipe weaker: the same as a weaker file when there is only one, and what comes before it is weaker too */
    for (uint32_t keep = 0; keep <= 100; keep += 25) {
        static uint8_t full[sizeof(wire)];
        q = (LutRecipe){.base = &a, .base_strength = 100, .keep = keep};
        assert(bake(&q) == 33 && compare(33, 1 - keep / 100.0) < 0.05);
        q = (LutRecipe){.base = &a, .base_strength = 70, .style = &a, .style_strength = 50, .wb_ab = 9, .shadow = -4, .saturation = 4, .chrome = 2};
        (void)bake(&q);
        memcpy(full, wire, sizeof(full));
        q.keep = keep;
        (void)bake(&q);
        for (uint32_t i = 0; i < LUT_MAX_NODES; ++i) {
            const double r = i % 33 / 32.0, g = i / 33 % 33 / 32.0, u = i / 1089 / 32.0, y = 0.299 * r + 0.587 * g + 0.114 * u;
            const double was[3] = {255 * y, (u - y) / 1.772 * 255 + 128, (r - y) / 1.402 * 255 + 128};
            for (uint32_t k = 0; k < 3; ++k) {
                const double all = (full[6 * i + 2 * k] | full[6 * i + 2 * k + 1] << 8) / 64.0;
                assert(fabs(value(i, (int)k) - (all + (was[k] - all) * keep / 100)) < 0.05);
            }
        }
    }
    q = (LutRecipe){.base = &a, .base_strength = 100, .keep = 101};
    LutBake refused;
    assert(lut_bake_begin(&refused, &q) == LUT_E_ARG);

    /* a small file is sent as it is, or put on 33 nodes when there is more to do; a big one is read as 33 */
    n = cube(9);
    assert(parse(&b, text, n, 768) == LUT_OK && b.grid == 9);
    q = (LutRecipe){.base = &b, .base_strength = 100};
    assert(bake(&q) == 9 && compare(9, 1) < 0.03);
    q.wb_ab = 1;
    assert(bake(&q) == 33);
    n = cube(65);
    assert(parse(&b, text, n, 768) == LUT_OK && b.grid == 33);
    q = (LutRecipe){.base = &b, .base_strength = 100};
    assert(bake(&q) == 33 && compare(33, 1) < 0.1);

    /* tones keep black and white, white balance keeps white and the brightness of grey, saturation keeps grey */
    q = (LutRecipe){.highlight = 4, .shadow = 4};
    assert(bake(&q) == 33 && value(0, 0) == 0 && value(LUT_MAX_NODES - 1, 0) == 255);
    for (uint32_t i = 1; i < 33; ++i) assert(value(i * 1123, 0) > value((i - 1) * 1123, 0));
    assert(value(8 * 1123, 0) < 63 && value(24 * 1123, 0) > 193);
    q = (LutRecipe){.highlight = -4, .shadow = -4};
    (void)bake(&q);
    for (uint32_t i = 1; i < 33; ++i) assert(value(i * 1123, 0) > value((i - 1) * 1123, 0));
    assert(value(8 * 1123, 0) > 65 && value(24 * 1123, 0) < 191);
    q = (LutRecipe){.wb_ab = 9, .wb_gm = -9};
    (void)bake(&q);
    assert(value(16 * 1123, 1) < 126 && value(16 * 1123, 2) > 131 && fabs(value(16 * 1123, 0) - 127.5) < 0.1);
    assert(value(LUT_MAX_NODES - 1, 0) == 255 && value(LUT_MAX_NODES - 1, 1) == 128 && value(LUT_MAX_NODES - 1, 2) == 128);
    q = (LutRecipe){.saturation = -4, .chrome = 2, .chrome_blue = 2};
    (void)bake(&q);
    for (uint32_t i = 0; i < 33; ++i) assert(fabs(value(i * 1123, 0) - i * 255 / 32.0) < 0.05 && value(i * 1123, 1) == 128);
    LutBake k;
    q.saturation = 5;
    assert(lut_bake_begin(&k, &q) == LUT_E_ARG);

    assert(small("LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1") == LUT_OK && b.grid == 2);
    assert(small("LUT_3D_SIZE 2\n0 0 0\n") == LUT_E_INCOMPLETE);
    assert(small("LUT_3D_SIZE 1\n") == LUT_E_UNSUPPORTED && small("LUT_3D_SIZE 66\n") == LUT_E_UNSUPPORTED);
    assert(small("LUT_1D_SIZE 2\n") == LUT_E_UNSUPPORTED && small("LUT_3D_SIZE 2\nDOMAIN_MAX 2 2 2\n") == LUT_E_UNSUPPORTED);
    assert(small("0 0 0\n") == LUT_E_SYNTAX && small("LUT_3D_SIZE 2\n0 0\n") == LUT_E_SYNTAX);
    assert(small("LUT_3D_SIZE 2\n0 0 zero\n") == LUT_E_SYNTAX && small("hello\n") == LUT_E_SYNTAX);
    assert(small("LUT_3D_SIZE 2\nLUT_3D_SIZE 2\n") == LUT_E_SYNTAX && small("") == LUT_E_INCOMPLETE);
    assert(small("LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n1 1 1\n") == LUT_E_SYNTAX);
    /* a line of blanks that is too long: the search for its first word ends with the line, whatever memory held before */
    static struct { LutParser p; char after[LUT_LINE_MAX]; } old;
    static char blanks[LUT_LINE_MAX];
    memset(&old, ' ', sizeof(old));
    old.after[0] = '#';
    memset(blanks, ' ', sizeof(blanks));
    assert(lut_parse_begin(&old.p, &b) == LUT_OK && lut_parse_feed(&old.p, blanks, sizeof(blanks)) == LUT_E_SYNTAX);

    /* damaged files */
    srand(1);
    n = cube(3);
    for (int i = 0; i < 30000; ++i) {
        static char bad[4096];
        memcpy(bad, text, n);
        for (int c = rand() % 4; c >= 0; --c) bad[(size_t)rand() % n] = (char)(rand() % 3 ? "\n-+.eE9 #"[rand() % 9] : rand());
        if (parse(&b, bad, n, 64) != LUT_OK) { assert(!b.grid); continue; }
        q = (LutRecipe){.base = &b, .base_strength = 100, .style = &b, .style_strength = 50, .saturation = 4, .chrome = 2};
        if (i % 64 == 0) (void)bake(&q);
    }
    return 0;
}
