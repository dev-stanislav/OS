/* Antialiased console font: regular and bold, 4 bits of coverage per pixel. */
#pragma once

#include <kernel/types.h>

#define FONT_WIDTH 9
#define FONT_HEIGHT 18
#define FONT_GLYPH_BYTES ((FONT_WIDTH * FONT_HEIGHT + 1) / 2)

struct font_range {
    u32 first;
    u16 count, index;
};
extern const struct font_range font_ranges[];
extern const unsigned font_range_count;
extern const unsigned font_glyph_count;          /* per weight */
extern const u8 font_glyphs[][FONT_GLYPH_BYTES]; /* regular, then bold */

/* Coverage rows without padding, low nibble first; never NULL. */
const u8 *font_glyph(u32 ch, bool bold);
