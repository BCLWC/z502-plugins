#include "log.h"

void lut_log_drop(LutLog *l) { l->count = l->at = l->lost = 0; }

void lut_log_begin(LutLog *l) {
    lut_log_drop(l);
    l->photo = l->main_ms = l->main_end = l->main_buffer = 0;
    l->head = 1u;
}

void lut_log_name(LutLog *l, uint32_t crc32, const uint16_t name[RECIPE_NAME]) {
    uint32_t i = 0;
    while (i < LOG_NAMES && (i >= l->names || l->name[i].crc32 != crc32)) ++i;
    if (i == LOG_NAMES) i = l->names++ % LOG_NAMES;
    l->name[i].crc32 = crc32;
    for (uint32_t k = 0; k < RECIPE_NAME; ++k) l->name[i].name[k] = name[k];
}

void lut_log_put(LutLog *l, const ColorLutLogEntry *e, uint32_t count, uint32_t lost) {
    l->lost += lost;
    for (; count; --count, ++e) {
        if (l->count < LOG_ROWS) l->row[l->count++] = *e;
        else ++l->lost;
    }
}

/* ---- one line ---- */
typedef struct { char *at; } Out;
static void put_text(Out *o, const char *s) { while (*s) *o->at++ = *s++; }

static void put_number(Out *o, uint32_t v) {
    char digits[11];
    uint32_t n = 10u;
    digits[n] = 0;
    do digits[--n] = (char)('0' + v % 10u); while (v /= 10u);
    put_text(o, digits + n);
}

/* milliseconds with one place */
static void put_time(Out *o, uint32_t us) {
    const uint32_t tenth = us / 100u;
    put_number(o, tenth / 10u);
    *o->at++ = '.';
    *o->at++ = (char)('0' + tenth % 10u);
}

static void put_hex(Out *o, uint32_t v) {
    for (int i = 28; i >= 0; i -= 4) *o->at++ = "0123456789abcdef"[v >> i & 15u];
}

static void put_char(Out *o, uint32_t c) {
    if (c < 0x80u) { *o->at++ = (char)c; return; }
    if (c < 0x800u) *o->at++ = (char)(0xc0u | c >> 6);
    else {
        if (c < 0x10000u) *o->at++ = (char)(0xe0u | c >> 12);
        else { *o->at++ = (char)(0xf0u | c >> 18); *o->at++ = (char)(0x80u | (c >> 12 & 63u)); }
        *o->at++ = (char)(0x80u | (c >> 6 & 63u));
    }
    *o->at++ = (char)(0x80u | (c & 63u));
}

static void put_name(Out *o, const LutLog *l, uint32_t crc32) {
    for (uint32_t i = 0; i < LOG_NAMES && i < l->names; ++i) {
        const uint16_t *n = l->name[i].name;
        if (l->name[i].crc32 != crc32) continue;
        *o->at++ = '"';
        for (uint32_t k = 0; k < RECIPE_NAME && n[k]; ++k) {
            uint32_t c = n[k];
            if (c >= 0xd800u && c < 0xdc00u && k + 1u < RECIPE_NAME && n[k + 1u] >= 0xdc00u && n[k + 1u] < 0xe000u)
                c = 0x10000u + ((c - 0xd800u) << 10) + (n[++k] - 0xdc00u);
            else if (c >= 0xd800u && c < 0xe000u) c = 0xfffdu;
            if (c == '"') *o->at++ = '"';
            put_char(o, c);
        }
        *o->at++ = '"';
        return;
    }
    put_hex(o, crc32);
}

static void put_line(LutLog *l, Out *o, const ColorLutLogEntry *e) {
    static const char *const picture[] = {"?", "main", "preview", "medium", "small", "main2"};
    static const char *const mode[] = {"off", "exact", "fast"};
    static const char *const skip[] = {"done", "skipped: unreadable", "skipped: format", "skipped: size", "skipped: memory", "skipped: locked"};
    const uint32_t end = e->start_ms + (e->lut_us + e->encode_us) / 1000u;
    if (e->path == COLOR_LUT_PATH_MAIN || e->path == COLOR_LUT_PATH_MAIN_ALT) {
        /* The camera encodes a picture again when the file got too large, at once and from the same buffer. */
        const uint32_t again = l->photo && (e->result == COLOR_LUT_RESULT_REPEATED ||
                                            (e->buffer == l->main_buffer && e->start_ms - l->main_end < LOG_AGAIN_MS));
        const uint32_t gap = e->start_ms - l->main_ms;
        if (!again) { ++l->photo; l->main_ms = e->start_ms; }
        put_number(o, l->photo);
        put_text(o, ",");
        put_number(o, e->start_ms);
        put_text(o, ",");
        if (again) put_text(o, "again");
        else if (l->photo > 1u) put_number(o, gap);
        l->main_end = end;
        l->main_buffer = e->buffer;
    } else {
        put_text(o, ",");
        put_number(o, e->start_ms);
        put_text(o, ",");
    }
    put_text(o, ",");
    put_text(o, e->path < sizeof(picture) / sizeof(*picture) ? picture[e->path] : "?");
    put_text(o, ",");
    put_text(o, e->mode < sizeof(mode) / sizeof(*mode) ? mode[e->mode] : "?");
    put_text(o, ",");
    if (e->mode != COLOR_LUT_MODE_OFF) put_name(o, l, e->crc32);
    put_text(o, ",");
    put_time(o, e->lut_us);
    put_text(o, ",");
    put_time(o, e->encode_us);
    put_text(o, ",");
    put_number(o, e->size & 0xffffu);
    put_text(o, "x");
    put_number(o, e->size >> 16);
    put_text(o, ",");
    if (e->result == COLOR_LUT_RESULT_REPEATED) put_text(o, "had it already");
    else if (e->result == COLOR_LUT_RESULT_PLAIN) put_text(o, e->mode == COLOR_LUT_MODE_GRADE ? "by hardware" : "none");
    else put_text(o, e->result < sizeof(skip) / sizeof(*skip) ? skip[e->result] : "?");
    put_text(o, ",");
    put_number(o, e->graded);
    put_text(o, ",");
    put_number(o, e->not_graded);
    put_text(o, ",");
    put_hex(o, e->buffer);
    put_text(o, "\r\n");
}

uint32_t lut_log_text(LutLog *l, char *out, uint32_t size) {
    Out o = {out};
    while (size - (uint32_t)(o.at - out) >= LOG_LINE) {
        if (l->head) {
            put_text(&o, "photo,start_ms,gap_ms,picture,mode,recipe,lut_ms,encode_ms,size,result,hw_done,hw_skipped,buffer\r\n");
            l->head = 0;
        } else if (l->at < l->count) put_line(l, &o, &l->row[l->at++]);
        else if (l->lost) {
            put_text(&o, ",,,lost ");
            put_number(&o, l->lost);
            put_text(&o, "\r\n");
            l->lost = 0;
        } else break;
    }
    if (o.at == out) lut_log_drop(l);
    return (uint32_t)(o.at - out);
}
