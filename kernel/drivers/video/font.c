#include "font.h"

const u8 *font_glyph(u32 ch, bool bold)
{
    unsigned lo = 0, hi = font_range_count, base = bold ? font_glyph_count : 0;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        const struct font_range *r = &font_ranges[mid];
        if (ch < r->first) hi = mid;
        else if (ch >= r->first + r->count) lo = mid + 1;
        else return font_glyphs[base + r->index + (ch - r->first)];
    }
    return font_glyphs[base];
}
