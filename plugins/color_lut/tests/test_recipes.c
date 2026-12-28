/* RECIPES.TXT: what is accepted, what is refused and at which line. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../recipes.c"

static Recipes r;
static int parse(const char *text, size_t piece) {
    const size_t n = strlen(text);
    recipes_begin(&r);
    for (size_t i = 0; i < n; i += piece) if (!recipes_feed(&r, text + i, n - i < piece ? n - i : piece)) return 0;
    return recipes_end(&r);
}
static void refuse(const char *text, uint32_t line) {
    for (size_t piece = 1; piece < 90; piece += 44) {
        if (!parse(text, piece) && r.wrong == line) continue;
        printf("%s: line %u, expected %u\n", text, r.wrong, line);
        assert(0);
    }
}

int main(void) {
    static const char good[] =
        "\xef\xbb\xbf# mine\r\n"
        "chroma = crcb\r\n\r\n"
        "[ Classic Chrome ]\r\n"
        "base = CLASSIC.CUB\r\n  base_strength=80 \r\n"
        "style = my film-2.cube\n"
        "highlight = -1\nshadow = -3\nsaturation = +2\nwb_ab = 9\nwb_gm = -9\nchrome = 2\nchrome_blue = 1\n"
        "[\xe5\xaf\x8c\xe5\xa3\xab \xf0\x9f\x8e\x9e]\n"
        "shadow = 1";
    for (size_t piece = 1; piece < sizeof(good); ++piece) {
        assert(parse(good, piece) && r.count == 2 && r.swap_chroma);
        const Recipe *q = r.item;
        for (int i = 0; i < 15; ++i) assert(q->name[i] == (uint8_t)"Classic Chrome"[i]);
        assert(!strcmp(q->file[0], "CLASSIC.CUB") && !strcmp(q->file[1], "my film-2.cube"));
        assert(q->strength[0] == 80 && q->strength[1] == 100 && q->highlight == -1 && q->shadow == -3);
        assert(q->saturation == 2 && q->wb_ab == 9 && q->wb_gm == -9 && q->chrome == 2 && q->chrome_blue == 1);
        assert(q[1].name[0] == 0x5bcc && q[1].name[1] == 0x58eb && q[1].name[2] == ' ' && q[1].name[3] == '?' && !q[1].name[4]);
        assert(!q[1].file[0][0] && !q[1].file[1][0] && q[1].shadow == 1 && !q[1].highlight);
    }
    assert(parse("[a]\nshadow=1", 9) && !r.swap_chroma);
    assert(parse("chroma=cbcr\n[A name that is longer than the menu]\nshadow=1", 9) && !r.item[0].name[21] && r.item[0].name[20]);

    refuse("", 1);
    refuse("# nothing\n", 1);
    refuse("[a]\n", 1);                     /* does nothing */
    refuse("[a]\n[b]\nshadow=1\n", 2);
    refuse("[a]\nshadow=0\n", 2);
    refuse("[a]\nbase=x.cube\nbase_strength=0\n", 3);
    refuse("[a]\nshadow=1\nstyle_strength=50\n", 3);    /* strength of no file */
    refuse("shadow=1\n[a]\n", 1);
    assert(parse("live_view = on\n[a]\nshadow=1", 9) && r.live_view == 2u);
    assert(parse("live_view=off\n[a]\nshadow=1", 9) && r.live_view == 1u && parse("[a]\nshadow=1", 9) && !r.live_view);
    refuse("live_view=yes\n", 1);
    assert(parse("mode = fast\n[a]\nshadow=1", 9) && r.mode == 2u && parse("mode=exact\n[a]\nshadow=1", 9) && r.mode == 1u);
    assert(parse("[a]\nshadow=1", 9) && !r.mode);
    refuse("mode=best\n", 1);
    refuse("[a]\nlive_view=on\n", 2);
    refuse("chroma=yes\n", 1);
    refuse("[a\nshadow=1", 1);
    refuse("[]\nshadow=1", 1);
    refuse("[a] b\nshadow=1", 1);
    refuse("[a]\nshadow=1\nshadow=1\n", 3);
    refuse("[a]\nshadow\n", 2);
    refuse("[a]\nshade=1\n", 2);
    refuse("[a]\nshadow=5\n", 2);
    refuse("[a]\nshadow=-5\n", 2);
    refuse("[a]\nshadow=1.5\n", 2);
    refuse("[a]\nshadow=\n", 2);
    refuse("[a]\nshadow=-\n", 2);
    refuse("[a]\nshadow=99999999999999999999\n", 2);
    refuse("[a]\nchrome=3\n", 2);
    refuse("[a]\nbase=\n", 2);
    refuse("[a]\nbase=../x.cube\n", 2);
    refuse("[a]\nbase=sub/x.cube\n", 2);
    refuse("[a]\nbase=sub\\x.cube\n", 2);
    refuse("[a]\nbase=\xe5\xaf\x8c.cube\n", 2);
    refuse("[\xff]\nshadow=1", 1);
    refuse("[\xe5\xaf]\nshadow=1", 1);
    refuse("[\xc0\x80]\nshadow=1", 1);

    char text[9000] = "[a]\nbase=";
    memset(text + strlen(text), 'x', RECIPE_FILE - 1);
    assert(parse(text, 7) && strlen(r.item[0].file[0]) == RECIPE_FILE - 1);
    strcat(text, "x");
    refuse(text, 2);
    memset(text, '#', RECIPE_LINE);
    text[RECIPE_LINE] = 0;
    refuse(text, 1);
    text[0] = 0;
    for (int i = 0; i < RECIPE_MAX; ++i) strcat(text, "[a]\nshadow=1\n");
    assert(parse(text, 100) && r.count == RECIPE_MAX);
    strcat(text, "[a]\nshadow=1\n");
    refuse(text, RECIPE_MAX * 2 + 1);
    recipes_begin(&r);
    assert(!recipes_feed(&r, "[a]\0\n", 5) && r.wrong == 1);

    /* damaged files: never out of bounds, and what is accepted is in range */
    srand(1);
    for (int i = 0; i < 100000; ++i) {
        char bad[sizeof(good)];
        memcpy(bad, good, sizeof(bad));
        for (int k = rand() % 6; k >= 0; --k) bad[(size_t)rand() % (sizeof(bad) - 1)] = (char)(rand() % 3 ? "\n[]=#-19 a"[rand() % 10] : rand());
        recipes_begin(&r);
        (void)recipes_feed(&r, bad, sizeof(bad) - 1);
        if (!recipes_end(&r)) { assert(r.wrong); continue; }
        for (uint32_t n = 0; n < r.count; ++n) {
            const Recipe *q = r.item + n;
            assert(complete(q) && q->strength[0] >= 0 && q->strength[0] <= 100 && abs(q->shadow) <= 4 && abs(q->wb_ab) <= 9);
            assert(!q->name[RECIPE_NAME - 1] && memchr(q->file[0], 0, RECIPE_FILE) && memchr(q->file[1], 0, RECIPE_FILE));
        }
    }
    return 0;
}
