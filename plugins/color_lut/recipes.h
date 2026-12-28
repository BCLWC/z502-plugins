/* RECIPES.TXT: UTF-8, a [name] line starts a recipe, `key = value` lines follow, # starts a comment line. */
#ifndef COLOR_LUT_RECIPES_H
#define COLOR_LUT_RECIPES_H
#include <stddef.h>
#include <stdint.h>

enum { RECIPE_MAX = 32, RECIPE_NAME = 22, RECIPE_FILE = 59, RECIPE_LINE = 256 };
typedef struct {
    uint16_t name[RECIPE_NAME];     /* UTF-16, ends with 0 */
    char file[2][RECIPE_FILE];      /* base and style, empty: none */
    uint32_t keys;                  /* seen */
    int32_t strength[2];
    int32_t wb_ab, wb_gm, highlight, shadow, saturation, chrome, chrome_blue;
} Recipe;
typedef struct {
    Recipe item[RECIPE_MAX];
    uint32_t count, swap_chroma;
    uint32_t live_view;                 /* 0: not said, 1: off, 2: on */
    uint32_t mode;                      /* 0: not said, 1: exact, 2: fast */
    uint32_t line_no, line_len, wrong;  /* wrong: number of the first bad line, 0: none */
    char line[RECIPE_LINE];
} Recipes;

void recipes_begin(Recipes *r);
int recipes_feed(Recipes *r, const void *data, size_t size);    /* 0: see `wrong` */
int recipes_end(Recipes *r);
#endif
