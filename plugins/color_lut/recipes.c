#include "recipes.h"

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }

static int same(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

/* cuts the spaces off both ends */
static char *trim(char *s) {
    char *end;
    while (is_space(*s)) ++s;
    for (end = s; *end; ++end) {}
    while (end > s && is_space(end[-1])) --end;
    *end = 0;
    return s;
}

static int integer(const char *s, int32_t lo, int32_t hi, int32_t *out) {
    const int negative = *s == '-';
    int32_t v = 0;
    if (*s == '-' || *s == '+') ++s;
    if (!*s) return 0;
    for (; *s; ++s) {
        if (*s < '0' || *s > '9' || v > 999) return 0;
        v = v * 10 + (*s - '0');
    }
    if (negative) v = -v;
    if (v < lo || v > hi) return 0;
    *out = v;
    return 1;
}

/* A name in the folder of RECIPES.TXT. How the camera encodes other characters is not known. */
static int file_name(const char *s, char *out) {
    uint32_t n = 0;
    if (!*s || *s == '.') return 0;
    for (; *s; ++s) {
        if (*s < 32 || *s > 126 || n + 1u >= RECIPE_FILE) return 0;
        for (const char *bad = "\\/:*?\"<>|"; *bad; ++bad) if (*s == *bad) return 0;
        out[n++] = *s;
    }
    out[n] = 0;
    return 1;
}

/* UTF-8 to UTF-16. Too long: cut. Outside the first 65536 characters: a question mark. */
static int utf16(const char *text, uint16_t *out) {
    const uint8_t *s = (const uint8_t *)text;
    uint32_t n = 0;
    if (!*s) return 0;
    while (*s) {
        const uint32_t more = *s < 0x80u ? 0u : *s >> 5 == 6u ? 1u : *s >> 4 == 14u ? 2u : *s >> 3 == 30u ? 3u : 9u;
        uint32_t c = more ? *s & (0x3fu >> more) : *s;
        if (more == 9u) return 0;
        ++s;
        for (uint32_t i = 0; i < more; ++i, ++s) {
            if (*s >> 6 != 2u) return 0;
            c = c << 6 | (*s & 0x3fu);
        }
        if (c < 32u) return 0;
        if (c > 0xffffu || (c >= 0xd800u && c < 0xe000u)) c = '?';
        if (n + 1u < RECIPE_NAME) out[n++] = (uint16_t)c;
    }
    out[n] = 0;
    return 1;
}

static int setting(Recipe *q, const char *key, const char *value) {
    static const char names[][16] = {"base", "style", "base_strength", "style_strength", "wb_ab", "wb_gm", "highlight",
                                     "shadow", "saturation", "chrome", "chrome_blue"};
    int32_t *const at[] = {0, 0, &q->strength[0], &q->strength[1], &q->wb_ab, &q->wb_gm, &q->highlight,
                           &q->shadow, &q->saturation, &q->chrome, &q->chrome_blue};
    static const int8_t lo[] = {0, 0, 0, 0, -9, -9, -4, -4, -4, 0, 0}, hi[] = {0, 0, 100, 100, 9, 9, 4, 4, 4, 2, 2};
    for (uint32_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        if (!same(key, names[i])) continue;
        if (q->keys >> i & 1u) return 0;
        q->keys |= 1u << i;
        return i < 2u ? file_name(value, q->file[i]) : integer(value, lo[i], hi[i], at[i]);
    }
    return 0;
}

/* a strength needs its file, and there has to be something to do */
static int complete(const Recipe *q) {
    for (uint32_t i = 0; i < 2u; ++i) if (!q->file[i][0] && (q->keys >> (2u + i) & 1u)) return 0;
    return (q->file[0][0] && q->strength[0]) || (q->file[1][0] && q->strength[1]) || q->wb_ab || q->wb_gm ||
           q->highlight || q->shadow || q->saturation || q->chrome || q->chrome_blue;
}

static int line(Recipes *r) {
    char *s = r->line, *value;
    r->line[r->line_len] = 0;
    r->line_len = 0;
    if (++r->line_no == 1u && (uint8_t)s[0] == 0xefu && (uint8_t)s[1] == 0xbbu && (uint8_t)s[2] == 0xbfu) s += 3;
    s = trim(s);
    if (!*s || *s == '#') return 1;
    if (*s == '[') {
        char *end = s + 1;
        if (r->count && !complete(&r->item[r->count - 1u])) return 0;
        while (*end && *end != ']') ++end;
        if (!*end || end[1] || r->count == RECIPE_MAX) return 0;
        *end = 0;
        Recipe *q = &r->item[r->count];
        for (size_t i = 0; i < sizeof(*q); ++i) ((uint8_t *)q)[i] = 0;
        q->strength[0] = q->strength[1] = 100;
        if (!utf16(trim(s + 1), q->name)) return 0;
        ++r->count;
        return 1;
    }
    for (value = s; *value && *value != '='; ++value) {}
    if (!*value) return 0;
    *value++ = 0;
    s = trim(s);
    value = trim(value);
    if (r->count) return setting(&r->item[r->count - 1u], s, value);
    if (same(s, "live_view")) {
        r->live_view = same(value, "on") ? 2u : 1u;
        return r->live_view == 2u || same(value, "off");
    }
    if (same(s, "mode")) {
        r->mode = same(value, "fast") ? 2u : 1u;
        return r->mode == 2u || same(value, "exact");
    }
    if (!same(s, "chroma")) return 0;
    r->swap_chroma = same(value, "crcb") ? 1u : 0u;
    return r->swap_chroma || same(value, "cbcr");
}

void recipes_begin(Recipes *r) {
    r->count = r->swap_chroma = r->live_view = r->mode = r->line_no = r->line_len = r->wrong = 0;
}

int recipes_feed(Recipes *r, const void *data, size_t size) {
    const char *d = data;
    for (size_t i = 0; i < size && !r->wrong; ++i) {
        if (d[i] == '\n') { if (!line(r)) r->wrong = r->line_no; }
        else if (!d[i] || r->line_len + 1u >= RECIPE_LINE) r->wrong = r->line_no + 1u;
        else r->line[r->line_len++] = d[i];
    }
    return !r->wrong;
}

int recipes_end(Recipes *r) {
    if (!r->wrong && r->line_len && !line(r)) r->wrong = r->line_no;
    if (!r->wrong && (!r->count || !complete(&r->item[r->count - 1u]))) r->wrong = r->line_no ? r->line_no : 1u;
    return !r->wrong;
}
