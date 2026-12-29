/* Reads .cube text and turns a recipe into the table of camera.color.lut. Integers only, no memory of its own. */
#ifndef COLOR_LUT_CUBE_H
#define COLOR_LUT_CUBE_H
#include <stddef.h>
#include <stdint.h>

enum { LUT_MAX_GRID = 33, LUT_MAX_NODES = LUT_MAX_GRID * LUT_MAX_GRID * LUT_MAX_GRID, LUT_LINE_MAX = 256 };
typedef enum {
    LUT_OK = 0,
    LUT_E_ARG,
    LUT_E_SYNTAX,
    LUT_E_UNSUPPORTED, /* 1D, more than 65 nodes, input range other than 0..1 */
    LUT_E_INCOMPLETE,  /* data lines are missing */
    LUT_E_STATE
} LutResult;

typedef struct {
    uint16_t node[LUT_MAX_NODES][3]; /* RGB, 65535 = 1.0, red index fastest */
    uint32_t grid;                   /* 2..33, 0: not ready. Files with 34..65 nodes become 33 */
} LutRaw;

/* The file may come in pieces of any size. line_no is the line of the error. */
typedef struct {
    LutRaw *raw;
    uint32_t file_grid, rows, total, line_no, line_len;
    uint32_t seen, comment;
    LutResult result;
    char line[LUT_LINE_MAX];
} LutParser;
LutResult lut_parse_begin(LutParser *p, LutRaw *raw);
LutResult lut_parse_feed(LutParser *p, const void *data, size_t size);
LutResult lut_parse_end(LutParser *p); /* raw is valid after LUT_OK */

/* All zero: no change. Order: white balance, highlight and shadow, base, style, saturation, chrome. Tones come before
 * the files, because detail that a file turns black cannot be brought back. Approximations, not a maker's algorithm. */
typedef struct {
    const LutRaw *base, *style;             /* or 0 */
    uint32_t base_strength, style_strength; /* 0..100 */
    int32_t wb_ab, wb_gm;                   /* -9..9, positive: amber, green */
    int32_t highlight, shadow;              /* -4..4, positive: brighter highlights, deeper shadows */
    int32_t saturation;                     /* -4..4 */
    uint32_t chrome, chrome_blue;           /* 0..2, darkens vivid colours; the second one only blue */
    uint32_t keep;                          /* 0..100: this much of the picture as it was, after all the others */
} LutRecipe;
typedef struct { LutRecipe recipe; int64_t gain[3]; uint32_t grid; } LutBake;
LutResult lut_bake_begin(LutBake *b, const LutRecipe *recipe);
/* One colour, red, green and blue as 0..1 << 20. */
void lut_bake_color(const LutBake *b, const int32_t in[3], int32_t out[3]);
/* `count` nodes of grid^3, 6 bytes each, see port_color_lut.h */
void lut_bake_nodes(const LutBake *b, uint32_t first, uint32_t count, uint8_t *out);
#endif
