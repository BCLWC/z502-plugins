/* The recipe as settings for the colour hardware of the camera: ColorLutGrade of port_color_lut.h.
 * The method and most of the arithmetic are those of z52-fxcore by Wayne-u (https://github.com/Wayne-u/z52-fxcore,
 * runtime/codecs/z52_cube_fit*.c), used with permission. */
#ifndef GRADE_FIT_H
#define GRADE_FIT_H
#include <stdint.h>
#include "cube.h"
#include "port_color_lut.h"

enum { FIT_GREYS = 65, FIT_COLORS = 232, FIT_TESTS = 144 };
typedef struct {
    ColorLutGrade best, trial, start;   /* start: the matrix before it is improved, and the curves of grey */
    float loss;
    const LutBake *from;
    uint32_t prepared, seed, at, moved, part, way;  /* what comes next */
    uint32_t mono_phase;                            /* 0: color/toned mono, 1: matrix search, 2..3: ZeroChroma+dY, 4: done */
    int16_t mono_matrix[9];                         /* best matrix from mono search before ZeroChroma+dY trials */
    float sum;                                      /* of the trial, as far as it is */
    float own[32][6], both[32][6], pull[32][3], border[32][3];     /* for its hue sectors */
    float grey[FIT_GREYS][3];
    struct { float in[3], w, lab[3]; } color[FIT_COLORS];
    struct { float in[3], w, lab[3]; } test[FIT_TESTS];
} GradeFit;

/* Floating point, in a file of its own: call these only when the camera allows it (FX_SDK_SIMD). */
void grade_fit_begin(GradeFit *f, const LutBake *b);     /* b stays as it is until the end */
int grade_fit_step(GradeFit *f);        /* a small part of the work, some hundred calls; 1: f->best is the result */
#endif
