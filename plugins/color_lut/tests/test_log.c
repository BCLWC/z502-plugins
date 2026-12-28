/* The lines of the log. */
#include <stdio.h>
#if !__has_include("port_color_lut.h")
int main(void) { puts("skipped: SDK with port_color_lut.h required"); return 0; }
#else
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "../log.c"

static LutLog l;
static char out[1 << 20];
static uint32_t length;
/* all lines, in pieces of `size` */
static const char *all(uint32_t size) {
    char *piece = malloc(size);
    uint32_t n;
    length = 0;
    while ((n = lut_log_text(&l, piece, size))) {
        assert(n <= size && piece[n - 1] == '\n' && length + n < sizeof(out));
        memcpy(out + length, piece, n);
        length += n;
    }
    out[length] = 0;
    free(piece);
    assert(!l.count && !l.at && !l.lost);
    return out;
}
static ColorLutLogEntry entry(uint32_t ms, uint32_t path, uint32_t mode, uint32_t result, uint32_t buffer) {
    static uint32_t number;
    return (ColorLutLogEntry){.number = ++number, .start_ms = ms, .lut_us = mode == 1 ? 461250 : 0, .encode_us = 30049, .size = 5568 | 3712u << 16,
        .format = 1, .crc32 = mode ? 0xabcd1200u + mode : 0, .buffer = buffer, .graded = 7, .not_graded = 1, .path = (uint8_t)path, .mode = (uint8_t)mode, .result = (uint8_t)result};
}
#define TITLES "photo,start_ms,gap_ms,picture,mode,recipe,lut_ms,encode_ms,size,result,hw_done,hw_skipped,buffer\r\n"
static void put(ColorLutLogEntry e) { lut_log_put(&l, &e, 1, 0); }
static void expect(const char *want) {
    const char *got = all(LOG_LINE);
    if (strcmp(got, want)) { printf("got:\n%s\nexpected:\n%s\n", got, want); assert(0); }
}

int main(void) {
    static const uint16_t velvia[RECIPE_NAME] = u"Velvia, \"50\"", film[RECIPE_NAME] = {0x80f6, 0x7247, 0xd83d, 0xde00, 0xd83d, 0xe9, 0};
    uint16_t longest[RECIPE_NAME];
    assert(!lut_log_text(&l, out, LOG_LINE));
    lut_log_begin(&l);
    lut_log_name(&l, 0xabcd1201u, velvia);
    lut_log_name(&l, 0xabcd1202u, film);
    put(entry(1000, COLOR_LUT_PATH_MAIN, 0, COLOR_LUT_RESULT_PLAIN, 0x80000000u));
    put(entry(1031, COLOR_LUT_PATH_PREVIEW, 0, COLOR_LUT_RESULT_PLAIN, 0x90000000u));
    put(entry(1090, COLOR_LUT_PATH_MAIN, 1, COLOR_LUT_SKIP_NONE, 0x80000000u));             /* the buffer of 90 ms ago: another photo */
    put(entry(1584, COLOR_LUT_PATH_MAIN, 1, COLOR_LUT_RESULT_REPEATED, 0x80000000u));
    put(entry(2100, COLOR_LUT_PATH_MAIN_ALT, 2, COLOR_LUT_RESULT_PLAIN, 0x80000010u));
    put(entry(2133, COLOR_LUT_PATH_MAIN_ALT, 2, COLOR_LUT_RESULT_PLAIN, 0x80000010u));      /* at once, the same buffer: the file was too large */
    put(entry(2134, COLOR_LUT_PATH_MAIN_ALT, 2, COLOR_LUT_RESULT_PLAIN, 0x80000020u));      /* another buffer */
    expect(TITLES
        "1,1000,,main,off,,0.0,30.0,5568x3712,none,7,1,80000000\r\n"
        ",1031,,preview,off,,0.0,30.0,5568x3712,none,7,1,90000000\r\n"
        "2,1090,90,main,exact,\"Velvia, \"\"50\"\"\",461.2,30.0,5568x3712,done,7,1,80000000\r\n"
        "2,1584,again,main,exact,\"Velvia, \"\"50\"\"\",461.2,30.0,5568x3712,had it already,7,1,80000000\r\n"
        "3,2100,1010,main2,fast,\"\xe8\x83\xb6\xe7\x89\x87\xf0\x9f\x98\x80\xef\xbf\xbd\xc3\xa9\",0.0,30.0,5568x3712,by hardware,7,1,80000010\r\n"
        "3,2133,again,main2,fast,\"\xe8\x83\xb6\xe7\x89\x87\xf0\x9f\x98\x80\xef\xbf\xbd\xc3\xa9\",0.0,30.0,5568x3712,by hardware,7,1,80000010\r\n"
        "4,2134,34,main2,fast,\"\xe8\x83\xb6\xe7\x89\x87\xf0\x9f\x98\x80\xef\xbf\xbd\xc3\xa9\",0.0,30.0,5568x3712,by hardware,7,1,80000020\r\n");
    /* the numbers go on in the next piece, and a lost entry is no secret */
    put(entry(3000, COLOR_LUT_PATH_MAIN, 1, COLOR_LUT_SKIP_LOCKED, 1));
    ColorLutLogEntry odd = entry(3001, 99, 99, 99, 1);
    lut_log_put(&l, &odd, 1, 12);
    expect("5,3000,866,main,exact,\"Velvia, \"\"50\"\"\",461.2,30.0,5568x3712,skipped: locked,7,1,00000001\r\n"
           ",3001,,?,?,abcd1263,0.0,30.0,5568x3712,?,7,1,00000001\r\n,,,lost 12\r\n");
    /* the first photo of a series is never "again" */
    lut_log_begin(&l);
    put(entry(5, COLOR_LUT_PATH_MAIN, 1, COLOR_LUT_RESULT_REPEATED, 0));
    assert(strstr(all(700), "\r\n1,5,,main,exact,"));

    /* names: the same one twice, more than fit, and the widest line */
    for (uint32_t i = 0; i < 40; ++i) lut_log_name(&l, i, velvia);
    lut_log_name(&l, 39, film);
    assert(l.names == 42);
    put(entry(1, 0, 1, 0, 0));
    assert(strstr(all(700), ",exact,abcd1201,"));            /* forgotten: the number then */
    for (uint32_t i = 0; i < RECIPE_NAME; ++i) longest[i] = i + 1 < RECIPE_NAME ? 0xffff : 0;
    lut_log_name(&l, 0xffffffffu, longest);
    ColorLutLogEntry e;
    memset(&e, 0xff, sizeof(e));
    e.path = COLOR_LUT_PATH_MAIN;
    e.mode = 1;
    e.result = COLOR_LUT_SKIP_UNREADABLE;
    l.photo = l.main_ms = 0xfffffff0u;
    put(e);
    (void)all(LOG_LINE);
    assert(length > 150 && length < LOG_LINE && strstr(out, ",4294967.2,4294967.2,65535x65535,"));

    /* more than there is room for: the first ones stay, the rest is counted */
    lut_log_begin(&l);
    for (uint32_t i = 0; i < LOG_ROWS + 5; ++i) put(entry(i * 100, COLOR_LUT_PATH_MAIN, 0, COLOR_LUT_RESULT_PLAIN, i));
    assert(l.count == LOG_ROWS && l.lost == 5);
    uint32_t lines = 0;
    (void)all(688);
    for (uint32_t i = 0; i < length; ++i) lines += out[i] == '\n';
    assert(lines == LOG_ROWS + 2 && strstr(out, "\r\n2048,204700,100,main,") && !strcmp(out + length - 11, ",,,lost 5\r\n"));
    put(entry(1, 0, 0, 0, 0));
    assert(l.count == 1);
    lut_log_drop(&l);
    assert(!lut_log_text(&l, out, LOG_LINE));
    puts("log ok");
    return 0;
}
#endif
