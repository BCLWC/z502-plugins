/* The log as text: rows wait here while the camera is taking photos, then become lines of a CSV file. */
#ifndef COLOR_LUT_LOG_H
#define COLOR_LUT_LOG_H
#include <stdint.h>
#include "port_color_lut.h"
#include "recipes.h"

enum { LOG_ROWS = 2048, LOG_NAMES = 16, LOG_AGAIN_MS = 10, LOG_LINE = 256 };
typedef struct {
    ColorLutLogEntry row[LOG_ROWS];
    uint32_t count, at;                 /* rows, and how many of them are lines already */
    uint32_t lost;                      /* entries that are not here, not written yet */
    uint32_t head;                      /* the line with the titles comes next */
    uint32_t photo, main_ms, main_end, main_buffer;     /* the last whole photo */
    struct { uint32_t crc32; uint16_t name[RECIPE_NAME]; } name[LOG_NAMES];
    uint32_t names;
} LutLog;

void lut_log_begin(LutLog *l);          /* a new series: photos count from 1 again */
void lut_log_name(LutLog *l, uint32_t crc32, const uint16_t name[RECIPE_NAME]);     /* what the camera knows as crc32 */
void lut_log_put(LutLog *l, const ColorLutLogEntry *e, uint32_t count, uint32_t lost);
/* The next whole lines, at most `size` bytes, which is at least LOG_LINE. 0: that was all, and there is room again. */
uint32_t lut_log_text(LutLog *l, char *out, uint32_t size);
void lut_log_drop(LutLog *l);           /* forget what waits */
#endif
