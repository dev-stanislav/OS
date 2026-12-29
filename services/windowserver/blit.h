// Pixel loops of the compositor: premultiplied ARGB, 0xAARRGGBB.
//
// They live here and not in libgfx because their exact arithmetic is part of
// the damage contract: composing a region again must give the same bits as
// composing everything, so nothing here depends on where a span starts.
#pragma once

#include <gfx/gfx.h>

#include "util.h"

namespace ws {

using Surface = gfx_surface;
Surface makeSurface(int w, int h, bool opaque);         // zero filled; pixels null when out of memory
void freeSurface(Surface& s);
// On false dst may already be partially overwritten. Redraw the whole row.
bool copyOpaqueRow(uint32_t* dst, const uint32_t* src, int n);
inline uint32_t* rowOf(const Surface& s, int y) { return s.pixels + (size_t)y * s.stride; }

// p * a / 256 for a in 0..256, all four channels.
static inline uint32_t scalePx(uint32_t p, unsigned a)
{
    uint32_t rb = ((p & 0x00ff00ffu) * a >> 8) & 0x00ff00ffu;
    uint32_t ag = ((p >> 8) & 0x00ff00ffu) * a & 0xff00ff00u;
    return rb | ag;
}
static inline unsigned to256(unsigned a) { return a + (a >> 7); }      // 0..255 -> 0..256
static inline uint32_t overPx(uint32_t d, uint32_t s) { return s + scalePx(d, 256 - to256(s >> 24)); }
static inline uint32_t mixPx(uint32_t a, uint32_t b, unsigned t256)    // t = 0: a
{
    // Both products are added before the division, so equal colours stay equal.
    uint32_t rb = (((a & 0x00ff00ffu) * (256 - t256) + (b & 0x00ff00ffu) * t256) >> 8) & 0x00ff00ffu;
    uint32_t ag = (((a >> 8) & 0x00ff00ffu) * (256 - t256) + ((b >> 8) & 0x00ff00ffu) * t256) & 0xff00ff00u;
    return rb | ag;
}

static inline uint32_t premul(uint32_t argb)             // 0xAARRGGBB, straight -> premultiplied
{
    return (scalePx(argb | 0xff000000u, to256(argb >> 24)) & 0x00ffffffu) | (argb & 0xff000000u);
}

// d = s over d, with a constant opacity (0..255) and an optional coverage row.
// `opaque` sources have an undefined alpha byte that counts as 255.
void blendRow(uint32_t* d, const uint32_t* s, int n, const uint8_t* cov, unsigned alpha,
              bool opaque);
// d = colour over d (premultiplied colour).
void fillRow(uint32_t* d, int n, uint32_t color, const uint8_t* cov, unsigned alpha);

// Coverage of a rounded rectangle w x h with corner radius r at pixel (x, y),
// 0..255.  Exact enough for one-pixel antialiasing; 255 away from corners.
// `corners` selects the rounded ones: 1 top-left, 2 top-right, 4 bottom-left, 8 bottom-right.
uint8_t roundCoverage(int x, int y, int w, int h, int r, unsigned corners = 15);
// Fills cov[0..n) for the pixels x0..x0+n of row y.  Returns false when the
// whole span is fully covered (cov untouched).
bool roundCoverageRow(uint8_t* cov, int x0, int n, int y, int w, int h, int r, unsigned corners = 15);

// Source image for the scaled path; reads are clamped to its edges.
struct Image {
    const uint32_t* px = nullptr;
    int w = 0, h = 0, stride = 0;
    bool opaque = false;
};
// Draws the top-left `natural` pixels of `src` scaled into `to`, clipped to
// `clip`, rounded with `radius` (in destination pixels).
void drawScaled(Surface& dst, const Rect& clip, const Rect& to, const Image& src, int naturalW,
                int naturalH, unsigned alpha, int radius);

// --- Shadows -----------------------------------------------------------------
// A blurred rounded rectangle as a nine-patch: the corner blocks are drawn 1:1
// and the middle column and row are stretched.
struct ShadowTexture {
    int radius = 0, blur = 0;
    int margin = 0;             // how far the shadow reaches beyond the rectangle
    int tw = 0, th = 0;         // texture size
    int cx = 0, cy = 0;         // stretch column and row
    int forW = 0, forH = 0;     // exact size it was made for, 0 = any large size
    std::vector<uint8_t> alpha;
};
const ShadowTexture& shadowTexture(int w, int h, int radius, int blur);
// Draws the part inside `clip` of the shadow of `frame` (already offset by the
// caller), hollow inside `hole` rounded with `holeRadius`.
// `color` is opaque 0xRRGGBB; (ox, oy) is the screen position of dst's origin.
void drawShadow(Surface& dst, const Rect& clip, const Rect& frame, const ShadowTexture& t,
                uint32_t color, unsigned alpha, const Rect& hole, int holeRadius);
// One-pixel ring just outside a rounded rectangle.
void drawOutline(Surface& dst, const Rect& clip, const Rect& frame, int radius, unsigned corners,
                 uint32_t color, unsigned alpha);
// Enlarges `small` (sw x sh cells of `factor` pixels) bilinearly into dst at
// `at`, only inside `area` (dst coordinates).
void upscaleCells(Surface& dst, const Rect& at, const Rect& area, const uint32_t* small, int sw,
                  int sh, int factor);
// Shade the edge of an upscaled material. Shape is in dst coordinates before
// clipping. Read the underlying untinted cells, never other output pixels.
void glassRim(Surface& dst, const Rect& area, const Rect& shape, int radius,
              const Image& cells, int factor, int maxShift, int lens, bool dark);

// --- Blur --------------------------------------------------------------------
// Three box passes of radius r over `src` (w x h, edges replicated), written to
// `dst` only inside `area`.  The result for a pixel does not depend on `area`.
void blurBoxes(const uint32_t* src, uint32_t* dst, int w, int h, const Rect& area, int r);
void blurAlpha(std::vector<uint8_t>& a, int w, int h, int r);
// Box radius whose three passes approximate a Gaussian of this sigma.
int boxRadiusFor(float sigma);

}  // namespace ws
