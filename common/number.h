#ifndef Z502_NUMBER_H
#define Z502_NUMBER_H
#include "plugin.h"

/* Leave room for the trailing NUL in a menu option. */
static inline size_t number(Label label, size_t at, uint32_t value) {
    uint16_t digits[10];
    size_t n = 0;
    do {
        digits[n++] = (uint16_t)('0' + value % 10u);
        value /= 10u;
    } while (value);
    while (n && at + 1u < FX_Z63_MENU2_OPTION_UTF16) label[at++] = digits[--n];
    label[at] = 0;
    return at;
}
#endif
