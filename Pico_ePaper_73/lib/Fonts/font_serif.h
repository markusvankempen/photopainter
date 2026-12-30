#ifndef FONT_SERIF_H_
#define FONT_SERIF_H_

#include <stdint.h>

typedef struct {
    int height;
    int count;
    const uint8_t *widths;
    const uint32_t *offsets;
    const uint8_t *bits;
} SerifFont;

extern const SerifFont Serif22;
extern const SerifFont Serif32;
extern const SerifFont Serif42;
extern const SerifFont Serif54;

#endif
