#include "cube.h"

#define ONE (1 << 20) /* 1.0 */
enum { SEEN_SIZE = 1u, SEEN_MIN = 2u, SEEN_MAX = 4u, SEEN_RANGE = 8u, SEEN_TITLE = 16u };

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }
static int is_digit(char c) { return c >= '0' && c <= '9'; }
static const char *skip(const char *s) { while (is_space(*s)) ++s; return s; }
static int at_end(const char *s) { s = skip(s); return *s == 0 || *s == '#'; }

static int keyword(const char **s, const char *word) {
    const char *p = *s;
    while (*word) if (*p++ != *word++) return 0;
    if (*p && !is_space(*p)) return 0;
    *s = p;
    return 1;
}

/* Decimal, exponent allowed, to Q20; limited to +-1024. */
static int number(const char **s, int64_t *out) {
    const char *p = skip(*s);
    int neg = 0, digits = 0, scale = 0, exp = 0;
    uint64_t m = 0;
    if (*p == '+' || *p == '-') neg = *p++ == '-';
    for (; is_digit(*p); ++p, ++digits) { if (m < 100000000000ull) m = m * 10u + (uint64_t)(*p - '0'); else ++scale; }
    if (*p == '.') for (++p; is_digit(*p); ++p, ++digits) if (m < 100000000000ull) { m = m * 10u + (uint64_t)(*p - '0'); --scale; }
    if (!digits) return 0;
    if (*p == 'e' || *p == 'E') {
        int en = 0;
        ++p;
        if (*p == '+' || *p == '-') en = *p++ == '-';
        if (!is_digit(*p)) return 0;
        for (; is_digit(*p); ++p) if (exp < 1000) exp = exp * 10 + (*p - '0');
        scale += en ? -exp : exp;
    }
    if (*p && !is_space(*p) && *p != '#') return 0;
    /* m < 10^12 < 2^40: fits after the shift */
    m <<= 20;
    while (scale < 0 && m) { m = scale == -1 ? (m + 5u) / 10u : m / 10u; ++scale; }
    while (scale > 0 && m && m < (1ull << 30)) { m *= 10u; --scale; }
    if (m > (1ull << 30)) m = 1ull << 30;
    *out = neg ? -(int64_t)m : (int64_t)m;
    *s = p;
    return 1;
}

static int numbers(const char *s, int64_t *v, int count) {
    for (int i = 0; i < count; ++i) if (!number(&s, v + i)) return 0;
    return at_end(s);
}

static int64_t clamp64(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : v > hi ? hi : v; }
static int64_t round_shift(int64_t v, unsigned n) { return (v + ((int64_t)1 << (n - 1u))) >> n; }

LutResult lut_parse_begin(LutParser *p, LutRaw *raw) {
    if (!p || !raw) return LUT_E_ARG;
    raw->grid = 0;
    p->raw = raw;
    p->file_grid = p->rows = p->total = p->line_no = p->line_len = p->seen = p->comment = 0;
    return p->result = LUT_OK;
}

/* 34..65 nodes become 33 while reading, trilinear: new nodes lie at multiples of (n-1)/32, so all weights are
 * multiples of 1/32. */
static void splat(LutRaw *raw, uint32_t n, const uint32_t at[3], const uint32_t v[3]) {
    uint32_t to[3][2], w[3][2], count[3];
    for (int k = 0; k < 3; ++k) {
        count[k] = 0;
        for (uint32_t j = at[k] ? 32u * (at[k] - 1u) / (n - 1u) + 1u : 0; j <= 32u && j * (n - 1u) < 32u * (at[k] + 1u) && count[k] < 2u; ++j) {
            uint32_t a = j * (n - 1u), b = 32u * at[k];
            to[k][count[k]] = j;
            w[k][count[k]++] = 32u - (a > b ? a - b : b - a);
        }
    }
    for (uint32_t b = 0; b < count[2]; ++b) for (uint32_t g = 0; g < count[1]; ++g) for (uint32_t r = 0; r < count[0]; ++r) {
        uint16_t *o = raw->node[to[0][r] + 33u * (to[1][g] + 33u * to[2][b])];
        for (int k = 0; k < 3; ++k) {
            uint32_t sum = o[k] + ((v[k] * (w[0][r] * w[1][g] * w[2][b]) + 16384u) >> 15);
            o[k] = (uint16_t)(sum > 65535u ? 65535u : sum);
        }
    }
}

static LutResult data_line(LutParser *p, const char *s) {
    int64_t c[3];
    uint32_t n = p->file_grid, i = p->rows, v[3];
    if (!n || !numbers(s, c, 3) || i >= p->total) return LUT_E_SYNTAX;
    ++p->rows;
    for (int k = 0; k < 3; ++k) v[k] = (uint32_t)round_shift(clamp64(c[k], 0, ONE) * 65535, 20);
    if (n > LUT_MAX_GRID) splat(p->raw, n, (const uint32_t[3]){i % n, i / n % n, i / n / n}, v);
    else for (int k = 0; k < 3; ++k) p->raw->node[i][k] = (uint16_t)v[k];
    return LUT_OK;
}

static LutResult parse_line(LutParser *p) {
    const char *s = p->line;
    int64_t v[3];
    uint32_t bit = 0;
    if (++p->line_no == 1 && (uint8_t)s[0] == 0xef && (uint8_t)s[1] == 0xbb && (uint8_t)s[2] == 0xbf) s += 3;
    s = skip(s);
    if (at_end(s)) return LUT_OK;
    if (is_digit(*s) || *s == '-' || *s == '+' || *s == '.') return data_line(p, s);
    if (p->rows) return LUT_E_SYNTAX; /* no keyword after the data */
    if (keyword(&s, "TITLE")) {
        bit = SEEN_TITLE;
    }
    else if (keyword(&s, "LUT_3D_SIZE")) {
        bit = SEEN_SIZE;
        if (!numbers(s, v, 1) || (v[0] & (ONE - 1))) return LUT_E_SYNTAX;
        v[0] >>= 20;
        if (v[0] < 2 || v[0] > 65) return LUT_E_UNSUPPORTED;
        p->file_grid = (uint32_t)v[0];
        p->total = p->file_grid * p->file_grid * p->file_grid;
        if (p->file_grid > LUT_MAX_GRID) for (int i = 0; i < LUT_MAX_NODES; ++i) for (int k = 0; k < 3; ++k) p->raw->node[i][k] = 0;
    } else if (keyword(&s, "DOMAIN_MIN")) {
        bit = SEEN_MIN;
        if (!numbers(s, v, 3)) return LUT_E_SYNTAX;
        if (v[0] || v[1] || v[2]) return LUT_E_UNSUPPORTED;
    } else if (keyword(&s, "DOMAIN_MAX")) {
        bit = SEEN_MAX;
        if (!numbers(s, v, 3)) return LUT_E_SYNTAX;
        if (v[0] != ONE || v[1] != ONE || v[2] != ONE) return LUT_E_UNSUPPORTED;
    } else if (keyword(&s, "LUT_3D_INPUT_RANGE")) {
        bit = SEEN_RANGE;
        if (!numbers(s, v, 2)) return LUT_E_SYNTAX;
        if (v[0] || v[1] != ONE) return LUT_E_UNSUPPORTED;
    } else return keyword(&s, "LUT_1D_SIZE") || keyword(&s, "LUT_1D_INPUT_RANGE") ? LUT_E_UNSUPPORTED : LUT_E_SYNTAX;
    if (p->seen & bit) return LUT_E_SYNTAX;
    p->seen |= bit;
    return LUT_OK;
}

LutResult lut_parse_feed(LutParser *p, const void *data, size_t size) {
    const char *d = data;
    if (!p || (!d && size)) return LUT_E_ARG;
    if (!p->raw) return LUT_E_STATE;
    for (size_t i = 0; i < size && p->result == LUT_OK; ++i) {
        if (d[i] == '\n') {
            p->line[p->line_len] = 0;
            p->result = parse_line(p);
            p->line_len = p->comment = 0;
        } else if (d[i] == 0) p->result = LUT_E_SYNTAX;
        else if (p->comment) continue;
        else if (p->line_len < LUT_LINE_MAX - 1u) p->line[p->line_len++] = d[i];
        else { /* a long comment or title may be cut, data may not */
            p->line[p->line_len] = 0;
            const char *s = skip(p->line);
            if (*s == '#' || keyword(&s, "TITLE")) p->comment = 1;
            else p->result = LUT_E_SYNTAX;
        }
    }
    return p->result;
}

LutResult lut_parse_end(LutParser *p) {
    if (!p) return LUT_E_ARG;
    if (!p->raw) return LUT_E_STATE;
    if (p->result == LUT_OK && p->line_len) {
        p->line[p->line_len] = 0;
        p->result = parse_line(p);
    }
    if (p->result == LUT_OK && (!p->total || p->rows != p->total)) p->result = LUT_E_INCOMPLETE;
    if (p->result == LUT_OK) p->raw->grid = p->file_grid > LUT_MAX_GRID ? LUT_MAX_GRID : p->file_grid;
    p->raw = 0;
    return p->result;
}

/* ---- recipe, RGB in Q20 ---- */
static int64_t mul(int64_t a, int64_t b) { return round_shift(a * b, 20); }
static int64_t smooth(int64_t v, int64_t lo, int64_t hi) {
    int64_t t = clamp64((v - lo) * ONE / (hi - lo), 0, ONE);
    return mul(mul(t, t), 3 * ONE - 2 * t);
}
static int64_t luma(const int64_t c[3]) { return round_shift(19595 * c[0] + 38470 * c[1] + 7471 * c[2], 16); }
static int64_t max3(const int64_t c[3]) { int64_t m = c[0] > c[1] ? c[0] : c[1]; return m > c[2] ? m : c[2]; }
static int64_t min3(const int64_t c[3]) { int64_t m = c[0] < c[1] ? c[0] : c[1]; return m < c[2] ? m : c[2]; }
static void clamp3(int64_t c[3]) { for (int k = 0; k < 3; ++k) c[k] = clamp64(c[k], 0, ONE); }

/* tetrahedral interpolation, then mixed by strength */
static void mix_lut(const LutRaw *t, uint32_t strength, int64_t c[3]) {
    int g = (int)t->grid, at = 0, hi = 0, mid = 1, lo = 2, tmp;
    const int stride[3] = {1, g, g * g};
    int64_t w[3];
    for (int k = 0; k < 3; ++k) {
        int64_t pos = c[k] * (g - 1);
        int cell = (int)(pos >> 20);
        if (cell > g - 2) cell = g - 2;
        w[k] = pos - (int64_t)cell * ONE;
        at += cell * stride[k];
    }
    if (w[hi] < w[mid]) { tmp = hi; hi = mid; mid = tmp; }
    if (w[mid] < w[lo]) { tmp = mid; mid = lo; lo = tmp; }
    if (w[hi] < w[mid]) { tmp = hi; hi = mid; mid = tmp; }
    const uint16_t *a = t->node[at], *b = t->node[at + stride[hi]], *d = t->node[at + stride[hi] + stride[mid]], *e = t->node[at + g * g + g + 1];
    for (int k = 0; k < 3; ++k) {
        int64_t v = (a[k] * (ONE - w[hi]) + b[k] * (w[hi] - w[mid]) + d[k] * (w[mid] - w[lo]) + e[k] * w[lo] + 32767) / 65535;
        c[k] = (c[k] * (100 - (int64_t)strength) + v * (int64_t)strength + 50) / 100;
    }
}

/* A gain on gamma encoded values is a white balance gain in linear light. Fades out near white, which stays white. */
static void white_balance(const int64_t gain[3], int64_t c[3]) {
    int64_t fade = ONE - smooth(min3(c), ONE / 4 * 3, ONE);
    for (int k = 0; k < 3; ++k) c[k] += mul(mul(c[k], gain[k]), fade);
    clamp3(c);
}

/* 0, 0.5 and 1 stay; 0.1 for each step keeps it monotonic within +-4. */
static void tone(int64_t highlight, int64_t shadow, int64_t c[3]) {
    for (int k = 0; k < 3; ++k) {
        int dark = c[k] < ONE / 2;
        int64_t t = 2 * (dark ? c[k] : ONE - c[k]), bump = mul(t, mul(ONE - t, ONE - t));
        c[k] += (dark ? -shadow : highlight) * bump / 10;
    }
}

static void saturate(int64_t level, int64_t c[3]) {
    int64_t y = luma(c), gain = level * ONE / 10;
    if (level > 0) gain = mul(gain, ONE - (max3(c) - min3(c))); /* less for vivid colours */
    for (int k = 0; k < 3; ++k) c[k] += mul(c[k] - y, gain);
    clamp3(c);
}

static void color_chrome(int64_t all, int64_t blue, int64_t c[3]) {
    int64_t range = max3(c) - min3(c), rest = c[0] > c[1] ? c[0] : c[1];
    if (range < ONE / 4) return;
    int64_t is_blue = c[2] > rest ? smooth((c[2] - rest) * ONE / range, 0, ONE / 3) : 0;
    int64_t level = all * (ONE - is_blue) + blue * is_blue; /* 0..2 */
    int64_t keep = ONE - mul(level / 10, smooth(range, ONE / 4, ONE / 4 * 3));
    for (int k = 0; k < 3; ++k) c[k] = mul(c[k], keep);
}

static int outside(int32_t v, int32_t limit) { return v < -limit || v > limit; }

/* full range BT.601, factors in Q16, 255 * 64 = 16320 */
static int64_t q6(int64_t v) { return round_shift(round_shift(v, 8) * 16320, 28); }
static uint8_t *put(uint8_t *o, int64_t v) {
    *o++ = (uint8_t)v;
    *o++ = (uint8_t)(v >> 8);
    return o;
}

LutResult lut_bake_begin(LutBake *b, const LutRecipe *q) {
    if (!q || !b || q->base_strength > 100u || q->style_strength > 100u || q->chrome > 2u || q->chrome_blue > 2u || q->keep > 100u) return LUT_E_ARG;
    if (outside(q->wb_ab, 9) || outside(q->wb_gm, 9) || outside(q->highlight, 4) || outside(q->shadow, 4) || outside(q->saturation, 4)) return LUT_E_ARG;
    if ((q->base && (q->base->grid < 2u || q->base->grid > LUT_MAX_GRID)) || (q->style && (q->style->grid < 2u || q->style->grid > LUT_MAX_GRID))) return LUT_E_ARG;
    const LutRaw *base = q->base_strength ? q->base : 0, *style = q->style_strength ? q->style : 0;
    const int extra = q->wb_ab || q->wb_gm || q->highlight || q->shadow || q->saturation || q->chrome || q->chrome_blue;
    b->recipe = *q;
    b->recipe.base = base;
    b->recipe.style = style;
    /* A single file keeps its own grid, which is exactly that file. Everything else gets 33 nodes. */
    b->grid = !extra && !style && base ? base->grid : !extra && !base && style ? style->grid : LUT_MAX_GRID;
    const int32_t gain[3] = {q->wb_ab * 12 - q->wb_gm * 6, q->wb_gm * 12, -q->wb_ab * 12 - q->wb_gm * 6}; /* 1.2 % a step */
    for (int k = 0; k < 3; ++k) b->gain[k] = (int64_t)gain[k] * ONE / 1000;
    const int64_t grey = luma(b->gain);
    for (int k = 0; k < 3; ++k) b->gain[k] -= grey;
    return LUT_OK;
}

static void color(const LutBake *b, int64_t c[3]) {
    const LutRecipe *q = &b->recipe;
    const int64_t was[3] = {c[0], c[1], c[2]};
    if (q->wb_ab || q->wb_gm) white_balance(b->gain, c);
    if (q->highlight || q->shadow) tone(q->highlight, q->shadow, c);
    if (q->base) mix_lut(q->base, q->base_strength, c);
    if (q->style) mix_lut(q->style, q->style_strength, c);
    if (q->saturation) saturate(q->saturation, c);
    if (q->chrome || q->chrome_blue) color_chrome(q->chrome, q->chrome_blue, c);
    if (!q->keep) return;
    clamp3(c);
    for (int k = 0; k < 3; ++k) c[k] = (c[k] * (100 - (int64_t)q->keep) + was[k] * (int64_t)q->keep + 50) / 100;
}

void lut_bake_color(const LutBake *b, const int32_t in[3], int32_t out[3]) {
    int64_t c[3] = {in[0], in[1], in[2]};
    clamp3(c);
    color(b, c);
    clamp3(c);
    for (int k = 0; k < 3; ++k) out[k] = (int32_t)c[k];
}

void lut_bake_nodes(const LutBake *b, uint32_t first, uint32_t count, uint8_t *out) {
    const uint32_t g = b->grid;
    for (uint32_t i = first; i < first + count; ++i) {
        const uint32_t at[3] = {i % g, i / g % g, i / g / g};
        int64_t c[3];
        for (int k = 0; k < 3; ++k) c[k] = ((int64_t)at[k] * ONE + (g - 1u) / 2u) / (g - 1u);
        color(b, c);
        out = put(out, q6(19595 * c[0] + 38470 * c[1] + 7471 * c[2]));
        out = put(out, 8192 + q6(-11058 * c[0] - 21710 * c[1] + 32768 * c[2]));
        out = put(out, 8192 + q6(32768 * c[0] - 27439 * c[1] - 5329 * c[2]));
    }
}
