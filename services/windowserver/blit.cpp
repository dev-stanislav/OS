#include "blit.h"

#include <cstdlib>
#include <map>
#include <memory>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace ws {

Surface makeSurface(int w, int h, bool opaque)
{
    Surface s{};
    if (w <= 0 || h <= 0 || w > 32768 || h > 32768) return s;
    s.pixels = (uint32_t*)calloc((size_t)w * h, 4);
    if (!s.pixels) return s;
    s.width = w;
    s.height = h;
    s.stride = w;
    s.opaque = opaque;
    s.owned = true;
    return s;
}

void freeSurface(Surface& s)
{
    if (s.owned) free(s.pixels);
    s = Surface{};
}

bool copyOpaqueRow(uint32_t* dst, const uint32_t* src, int n)
{
    // Copy and check the alpha bytes in one pass. The compositor redraws
    // the entire damage region if any pixel needs a backdrop.
    int i = 0;
    unsigned mask = 0xffffffffu;
#if defined(__SSE2__)
    const auto full = _mm_set1_epi32(-1);
    auto common = full;
    for (; i + 4 <= n; i += 4) {
        auto pixels = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), pixels);
        common = _mm_and_si128(common, pixels);
    }
    if ((_mm_movemask_epi8(_mm_cmpeq_epi8(common, full)) & 0x8888) != 0x8888) return false;
#endif
    for (; i < n; i++) {
        uint32_t pixel = src[i];
        dst[i] = pixel;
        mask &= pixel;
    }
    return (mask >> 24) == 255;
}

void blendRow(uint32_t* d, const uint32_t* s, int n, const uint8_t* cov, unsigned alpha, bool opaque)
{
    if (!cov && alpha >= 255) {
        if (opaque) {
            for (int i = 0; i < n; i++) d[i] = s[i] | 0xff000000u;
            return;
        }
        for (int i = 0; i < n; i++) {
            uint32_t p = s[i];
            unsigned a = p >> 24;
            if (a == 255) d[i] = p;
            else if (a) d[i] = overPx(d[i], p);
        }
        return;
    }
    unsigned a256 = to256(alpha > 255 ? 255 : alpha);
    for (int i = 0; i < n; i++) {
        unsigned t = a256;
        if (cov) {
            if (!cov[i]) continue;
            t = to256(cov[i]) * a256 >> 8;
        }
        uint32_t p = opaque ? s[i] | 0xff000000u : s[i];
        if (t < 256) p = scalePx(p, t);
        d[i] = overPx(d[i], p);
    }
}

void fillRow(uint32_t* d, int n, uint32_t color, const uint8_t* cov, unsigned alpha)
{
    unsigned a256 = to256(alpha > 255 ? 255 : alpha);
    if (!cov) {
        uint32_t p = scalePx(color, a256);
        unsigned inv = 256 - to256(p >> 24);
        if (!inv) {
            for (int i = 0; i < n; i++) d[i] = p;
        } else {
            for (int i = 0; i < n; i++) d[i] = p + scalePx(d[i], inv);
        }
        return;
    }
    for (int i = 0; i < n; i++) {
        if (!cov[i]) continue;
        uint32_t p = scalePx(color, to256(cov[i]) * a256 >> 8);
        d[i] = overPx(d[i], p);
    }
}

// --- Rounded corners ---------------------------------------------------------------
// Coverage of the top-left corner block (r x r) of a circle-cornered rectangle.
static const std::vector<uint8_t>& cornerTable(int r)
{
    static std::map<int, std::vector<uint8_t>> tables;
    auto it = tables.find(r);
    if (it != tables.end()) return it->second;
    std::vector<uint8_t> t((size_t)r * r);
    for (int y = 0; y < r; y++)
        for (int x = 0; x < r; x++) {
            // 4x4 supersampling: exact enough and free of sqrt rounding surprises.
            int inside = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    double dx = r - (x + (sx + 0.5) / 4), dy = r - (y + (sy + 0.5) / 4);
                    inside += dx * dx + dy * dy <= (double)r * r;
                }
            t[(size_t)y * r + x] = (uint8_t)(inside * 255 / 16);
        }
    return tables.emplace(r, std::move(t)).first->second;
}

static inline int fitRadius(int w, int h, int r)
{
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    return r < 0 ? 0 : r > 256 ? 256 : r;
}

uint8_t roundCoverage(int x, int y, int w, int h, int r, unsigned corners)
{
    if (x < 0 || y < 0 || x >= w || y >= h) return 0;
    r = fitRadius(w, h, r);
    if (!r || !corners) return 255;
    int cx = x < r ? x : x >= w - r ? w - 1 - x : -1;
    int cy = y < r ? y : y >= h - r ? h - 1 - y : -1;
    if (cx < 0 || cy < 0) return 255;
    unsigned bit = (y < r ? 1u : 4u) << (x < r ? 0 : 1);
    if (!(corners & bit)) return 255;
    return cornerTable(r)[(size_t)cy * r + cx];
}

bool roundCoverageRow(uint8_t* cov, int x0, int n, int y, int w, int h, int r, unsigned corners)
{
    r = fitRadius(w, h, r);
    if (y < 0 || y >= h) {
        memset(cov, 0, (size_t)n);
        return true;
    }
    int cy = y < r ? y : y >= h - r ? h - 1 - y : -1;
    bool leftRound = cy >= 0 && (corners & (y < r ? 1u : 4u));
    bool rightRound = cy >= 0 && (corners & (y < r ? 2u : 8u));
    bool outside = x0 < 0 || x0 + n > w;
    if (!outside && (!leftRound || x0 >= r) && (!rightRound || x0 + n <= w - r)) return false;
    const uint8_t* row = cy >= 0 ? &cornerTable(r)[(size_t)cy * r] : nullptr;
    for (int i = 0; i < n; i++) {
        int x = x0 + i;
        if (x < 0 || x >= w) cov[i] = 0;
        else if (leftRound && x < r) cov[i] = row[x];
        else if (rightRound && x >= w - r) cov[i] = row[w - 1 - x];
        else cov[i] = 255;
    }
    return true;
}

// --- Scaling ------------------------------------------------------------------------
struct FilterTap {
    int a, b;
    unsigned weight;

    uint32_t sample(const uint32_t* row) const { return mixPx(row[a], row[b], weight); }
};

static inline FilterTap tapAt(int64_t pos, int size)
{
    if (pos <= 0) return {0, 0, 0};
    if (pos >= ((int64_t)(size - 1) << 16)) return {size - 1, size - 1, 0};
    int i = (int)(pos >> 16);
    return {i, i + 1, (unsigned)(pos >> 8) & 255u};
}

struct FilterRows {
    const uint32_t* top;
    const uint32_t* bottom;
    unsigned weight;
    uint32_t sample(const FilterTap& x) const
    {
        return mixPx(x.sample(top), x.sample(bottom), weight);
    }
};

static inline FilterRows rowsAt(const Image& s, int64_t v)
{
    auto y = tapAt(v, s.h);
    return {s.px + (size_t)y.a * s.stride, s.px + (size_t)y.b * s.stride, y.weight};
}

static inline uint32_t sampleBilinear(const Image& s, int64_t u, int64_t v)
{
    uint32_t p = rowsAt(s, v).sample(tapAt(u, s.w));
    return s.opaque ? p | 0xff000000u : p;
}

static inline uint32_t average4(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    uint32_t rb = ((a & 0xff00ffu) + (b & 0xff00ffu) + (c & 0xff00ffu) + (d & 0xff00ffu) + 0x20002u) >> 2;
    uint32_t ag = (((a >> 8) & 0xff00ffu) + ((b >> 8) & 0xff00ffu) + ((c >> 8) & 0xff00ffu) +
                   ((d >> 8) & 0xff00ffu) + 0x20002u) >> 2;
    return (rb & 0xff00ffu) | ((ag & 0xff00ffu) << 8);
}

void drawScaled(Surface& dst, const Rect& clip, const Rect& to, const Image& src, int naturalW,
                int naturalH, unsigned alpha, int radius)
{
    if (!src.px || src.w <= 0 || src.h <= 0 || naturalW <= 0 || naturalH <= 0 || to.empty()) return;
    Rect r = to.intersect(clip).intersect(Rect(0, 0, dst.width, dst.height));
    if (r.empty() || !alpha) return;
    int64_t stepU = ((int64_t)naturalW << 16) / to.w, stepV = ((int64_t)naturalH << 16) / to.h;
    // Below two thirds a single bilinear tap starts to skip source pixels.
    bool minify = stepU > 98304 || stepV > 98304;
    static std::vector<uint8_t> cov;
    static std::vector<uint32_t> line;
    static std::vector<FilterTap> columns;
    cov.resize((size_t)r.w);
    line.resize((size_t)r.w);
    // Every scanline uses the same source columns, even when clipped.
    columns.resize((size_t)r.w * (minify ? 2 : 1));
    int64_t u = (int64_t)(r.x - to.x) * stepU + stepU / 2 - 32768;
    for (int i = 0; i < r.w; ++i, u += stepU) {
        if (minify) {
            columns[2 * i] = tapAt(u - stepU / 4, src.w);
            columns[2 * i + 1] = tapAt(u + stepU / 4, src.w);
        } else
            columns[i] = tapAt(u, src.w);
    }
    for (int y = r.y; y < r.bottom(); y++) {
        int64_t v = (int64_t)(y - to.y) * stepV + stepV / 2 - 32768;
        if (minify) {
            auto top = rowsAt(src, v - stepV / 4), bottom = rowsAt(src, v + stepV / 4);
            for (int i = 0; i < r.w; ++i) {
                const auto& left = columns[2 * i];
                const auto& right = columns[2 * i + 1];
                line[i] = average4(top.sample(left), top.sample(right), bottom.sample(left), bottom.sample(right));
            }
        } else {
            auto rows = rowsAt(src, v);
            for (int i = 0; i < r.w; ++i) line[i] = rows.sample(columns[i]);
        }
        bool masked = radius > 0 &&
                      roundCoverageRow(cov.data(), r.x - to.x, r.w, y - to.y, to.w, to.h, radius);
        blendRow(rowOf(dst, y) + r.x, line.data(), r.w, masked ? cov.data() : nullptr, alpha, src.opaque);
    }
}

// --- Shadows ------------------------------------------------------------------------
int boxRadiusFor(float sigma)
{
    if (sigma <= 0) return 0;
    int r = (int)lround((sqrt(4.0 * sigma * sigma + 1) - 1) / 2);
    return r < 1 ? 1 : r;
}

void blurAlpha(std::vector<uint8_t>& a, int w, int h, int r)
{
    if (r <= 0 || w <= 0 || h <= 0) return;
    std::vector<uint8_t> tmp(a.size());
    int n = 2 * r + 1;
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < h; y++) {           // horizontal, zero outside
            const uint8_t* in = &a[(size_t)y * w];
            uint8_t* out = &tmp[(size_t)y * w];
            int sum = 0;
            for (int x = 0; x <= r && x < w; x++) sum += in[x];
            for (int x = 0; x < w; x++) {
                out[x] = (uint8_t)((sum + n / 2) / n);
                if (x + r + 1 < w) sum += in[x + r + 1];
                if (x - r >= 0) sum -= in[x - r];
            }
        }
        for (int x = 0; x < w; x++) {           // vertical
            int sum = 0;
            for (int y = 0; y <= r && y < h; y++) sum += tmp[(size_t)y * w + x];
            for (int y = 0; y < h; y++) {
                a[(size_t)y * w + x] = (uint8_t)((sum + n / 2) / n);
                if (y + r + 1 < h) sum += tmp[(size_t)(y + r + 1) * w + x];
                if (y - r >= 0) sum -= tmp[(size_t)(y - r) * w + x];
            }
        }
    }
}

const ShadowTexture& shadowTexture(int w, int h, int radius, int blur)
{
    static std::vector<std::unique_ptr<ShadowTexture>> cache;
    int box = boxRadiusFor(blur / 2.0f);        // CSS convention: sigma = blur / 2
    int margin = 3 * box + 1;
    radius = fitRadius(w, h, radius);
    int full = 2 * (radius + margin) + 1;       // beyond this the edges are one-dimensional
    int rw = w < full ? w : full, rh = h < full ? h : full;
    for (size_t i = 0; i < cache.size(); i++) {
        ShadowTexture& t = *cache[i];
        if (t.radius == radius && t.blur == blur && t.tw == rw + 2 * margin && t.th == rh + 2 * margin &&
            t.forW == (w < full ? w : 0) && t.forH == (h < full ? h : 0)) {
            if (i) std::swap(cache[i], cache[i - 1]);   // drift towards the front
            return i ? *cache[i - 1] : t;
        }
    }
    auto t = std::make_unique<ShadowTexture>();
    t->radius = radius;
    t->blur = blur;
    t->margin = margin;
    t->tw = rw + 2 * margin;
    t->th = rh + 2 * margin;
    t->cx = t->tw / 2;
    t->cy = t->th / 2;
    t->forW = w < full ? w : 0;
    t->forH = h < full ? h : 0;
    t->alpha.assign((size_t)t->tw * t->th, 0);
    for (int y = 0; y < rh; y++)
        for (int x = 0; x < rw; x++)
            t->alpha[(size_t)(y + margin) * t->tw + x + margin] = roundCoverage(x, y, rw, rh, radius);
    blurAlpha(t->alpha, t->tw, t->th, box);
    if (cache.size() >= 24) cache.pop_back();
    cache.push_back(std::move(t));
    return *cache.back();
}

void drawShadow(Surface& dst, const Rect& clip, const Rect& frame, const ShadowTexture& t,
                uint32_t color, unsigned alpha, const Rect& hole, int holeRadius)
{
    Rect bounds = frame.inflate(t.margin);
    Rect r = bounds.intersect(clip).intersect(Rect(0, 0, dst.width, dst.height));
    if (r.empty() || !alpha) return;
    static std::vector<uint8_t> cov;
    cov.resize((size_t)r.w);
    int tailX = t.tw - t.cx - 1, tailY = t.th - t.cy - 1;
    int hr = fitRadius(hole.w, hole.h, holeRadius);
    for (int y = r.y; y < r.bottom(); y++) {
        int dy = y - bounds.y;
        int ty = dy < t.cy ? dy : dy >= bounds.h - tailY ? t.th - (bounds.h - dy) : t.cy;
        const uint8_t* trow = &t.alpha[(size_t)ty * t.tw];
        // Inside the window only the antialiased corner pixels let it through.
        bool inHole = y >= hole.y && y < hole.bottom();
        bool cornerRow = inHole && (y < hole.y + hr || y >= hole.bottom() - hr);
        int skip0 = inHole ? hole.x + (cornerRow ? hr : 0) : 0;
        int skip1 = inHole ? hole.right() - (cornerRow ? hr : 0) : 0;
        auto span = [&](int x0, int x1) {
            if (x0 >= x1) return;
            for (int x = x0; x < x1; x++) {
                int dx = x - bounds.x;
                int tx = dx < t.cx ? dx : dx >= bounds.w - tailX ? t.tw - (bounds.w - dx) : t.cx;
                unsigned c = trow[tx];
                if (inHole && x >= hole.x && x < hole.right())
                    c = c * (255u - roundCoverage(x - hole.x, y - hole.y, hole.w, hole.h, hr)) / 255u;
                cov[(size_t)(x - x0)] = (uint8_t)c;
            }
            fillRow(rowOf(dst, y) + x0, x1 - x0, color | 0xff000000u, cov.data(), alpha);
        };
        if (inHole && skip0 < skip1) {
            span(r.x, std::min(skip0, r.right()));
            span(std::max(skip1, r.x), r.right());
        } else
            span(r.x, r.right());
    }
}

void drawOutline(Surface& dst, const Rect& clip, const Rect& frame, int radius, unsigned corners,
                 uint32_t color, unsigned alpha)
{
    Rect outer = frame.inflate(1);
    Rect r = outer.intersect(clip).intersect(Rect(0, 0, dst.width, dst.height));
    if (r.empty() || !alpha) return;
    int ir = fitRadius(frame.w, frame.h, radius), orad = ir ? ir + 1 : 0;
    auto ring = [&](int x, int y) -> unsigned {
        unsigned o = roundCoverage(x - outer.x, y - outer.y, outer.w, outer.h, orad, corners);
        unsigned i = roundCoverage(x - frame.x, y - frame.y, frame.w, frame.h, ir, corners);
        return o > i ? o - i : 0;
    };
    for (int y = r.y; y < r.bottom(); y++) {
        uint32_t* row = rowOf(dst, y);
        bool band = y < outer.y + orad + 1 || y >= outer.bottom() - orad - 1;
        auto put = [&](int x) {
            uint8_t c = (uint8_t)ring(x, y);
            if (c) fillRow(row + x, 1, color | 0xff000000u, &c, alpha);
        };
        if (band) {
            for (int x = r.x; x < r.right(); x++) put(x);
        } else {                        // straight sides: one pixel each
            if (outer.x >= r.x && outer.x < r.right()) put(outer.x);
            if (outer.right() - 1 >= r.x && outer.right() - 1 < r.right()) put(outer.right() - 1);
        }
    }
}

void upscaleCells(Surface& dst, const Rect& at, const Rect& area, const uint32_t* small, int sw,
                  int sh, int factor)
{
    Rect r = area.intersect(at).intersect(Rect(0, 0, dst.width, dst.height));
    if (r.empty() || sw <= 0 || sh <= 0 || factor <= 0) return;
    int64_t step = 65536 / factor, first = step / 2 - 32768;    // cell centres map to themselves
    // Each pair of source rows contributes to several output rows. Keep
    // two horizontally filtered lines, keyed by source row for this call.
    static std::vector<FilterTap> columns;
    static std::vector<uint32_t> lines;
    columns.resize((size_t)r.w);
    lines.resize((size_t)r.w * 2);
    int64_t u = (int64_t)(r.x - at.x) * step + first;
    for (int i = 0; i < r.w; ++i, u += step) columns[i] = tapAt(u, sw);
    int cached[2] = {-1, -1};
    auto filtered = [&](int sy) {
        int slot = sy & 1;
        auto* line = lines.data() + slot * r.w;
        if (cached[slot] != sy) {
            const auto* src = small + (size_t)sy * sw;
            for (int i = 0; i < r.w; ++i) line[i] = columns[i].sample(src) | 0xff000000u;
            cached[slot] = sy;
        }
        return line;
    };
    for (int y = r.y; y < r.bottom(); y++) {
        uint32_t* d = rowOf(dst, y) + r.x;
        auto v = tapAt((int64_t)(y - at.y) * step + first, sh);
        const auto* top = filtered(v.a);
        const auto* bottom = filtered(v.b);
        for (int i = 0; i < r.w; ++i) d[i] = mixPx(top[i], bottom[i], v.weight);
    }
}

// Keep the middle frosted and legible. Around the rounded lip a ray bends
// towards the interior and picks up a sharper image of the scene underneath.
// This pass runs when the backdrop cache changes, never on an icon repaint.
void glassRim(Surface& dst, const Rect& area, const Rect& shape, int radius,
              const Image& cells, int factor, int maxShift, int lens, bool dark)
{
    Rect clip = area.intersect(shape).intersect(Rect(0, 0, dst.width, dst.height));
    int r = fitRadius(shape.w, shape.h, radius);
    if (clip.empty() || r < 3 || !cells.px || cells.w < 1 || cells.h < 1 || factor <= 0) return;

    // Pixel-centre distances in sixteenths, inward normals in Q8. For the
    // four straight edges both quantities are constant along the edge.
    int bevel = clampv(r / 2, 2, 11);
    int bend = clampv(bevel * 2, 0, maxShift);
    int ramp = 4096 / bevel;
    int step = 65536 / factor, first = step / 2 - 32768;
    int outer = r * 16 + 12, inner = (r - bevel) * 16;
    for (int y = clip.y; y < clip.bottom(); y++) {
        uint32_t* row = rowOf(dst, y);
        int top = y - shape.y, bottom = shape.bottom() - 1 - y;
        int sy = top <= bottom ? 1 : -1;
        int dy = top <= bottom ? top : bottom;
        int limit = dy < bevel ? clip.right() : shape.x + (dy < r ? r : bevel);
        int resume = shape.right() - (dy < r ? r : bevel);
        for (int x = clip.x; x < clip.right(); x++) {
            // Skip entire spans of the interior without visiting their pixels.
            if (x >= limit && x < resume) {
                if (resume >= clip.right()) break;
                x = resume;
            }
            int left = x - shape.x, right = shape.right() - 1 - x;
            int sx = left <= right ? 1 : -1;
            int dx = left <= right ? left : right;
            int dist, nx, ny;
            if (dx >= r) {
                dist = dy * 16 + 8;
                nx = 0;
                ny = sy * 256;
            } else if (dy >= r) {
                dist = dx * 16 + 8;
                nx = sx * 256;
                ny = 0;
            } else {
                int a = (r - dx) * 16 - 8, b = (r - dy) * 16 - 8;
                int sq = a * a + b * b;
                if (sq < inner * inner || sq > outer * outer) continue;
                // Only rounded corners need a square root. Starting at r,
                // three integer Newton steps suffice over this narrow band.
                int length = r * 16;
                for (int i = 0; i < 3; i++) length = (length + sq / length) / 2;
                dist = clampv(r * 16 - length, 0, bevel * 16);
                nx = sx * a * 256 / length;
                ny = sy * b * 256 / length;
            }
            int slope = ((bevel * 16 - dist) * ramp) >> 8;
            int curve = (slope * slope) >> 8;
            int shift = (curve * bend * step) >> 8;
            int64_t u = (int64_t)x * step + first + (nx * shift >> 8);
            int64_t v = (int64_t)y * step + first + (ny * shift >> 8);
            uint32_t ray = sampleBilinear(cells, u, v);
            uint32_t color = mixPx(row[x], ray, (unsigned)(slope * lens * 3) >> 10);

            // A cool key light from the upper left and a weaker reflected
            // highlight opposite it. The sharp glint falls away into a soft
            // inner shadow rather than a uniform white stroke.
            int light = (nx * 124 + ny * 224) >> 8;
            int reflection = light < 0 ? -light * 3 / 5 : light;
            int rim = clampv(26 - dist, 0, 16);
            int shade = (curve * (48 - light / 12) * lens) >> 16;
            int gloss = ((rim * (40 + reflection / 2) >> 4) + (curve * (14 + light / 16) >> 8));
            gloss = clampv((gloss * lens) >> (dark ? 9 : 8), 0, 256);
            row[x] = mixPx(mixPx(color, 0xff102039u, (unsigned)shade), 0xfffaffffu, (unsigned)gloss);
        }
    }
}

// --- Blur ---------------------------------------------------------------------------
namespace {
struct Plane {
    std::vector<uint32_t> own;
    const uint32_t* p = nullptr;
    Rect r;
    int stride = 0;
    uint32_t at(int x, int y) const { return p[(size_t)(y - r.y) * stride + (x - r.x)]; }
};

// One box blur (horizontal then vertical) of radius r: `out` over `area`, from
// `in`, which covers area inflated by r (clipped to the image).
void boxPass(const Plane& in, Plane& out, const Rect& area, int w, int h, int r)
{
    int n = 2 * r + 1, half = n / 2;
    int rowsY0 = area.y - r > in.r.y ? area.y - r : in.r.y;
    int rowsY1 = area.bottom() + r < in.r.bottom() ? area.bottom() + r : in.r.bottom();
    Rect rows(area.x, rowsY0, area.w, rowsY1 - rowsY0);     // input rows the output needs
    std::vector<uint32_t> tmp((size_t)rows.w * rows.h);
    auto cl = [](int v, int hi) { return v < 0 ? 0 : v > hi ? hi : v; };
    for (int y = rows.y; y < rows.bottom(); y++) {
        uint32_t s[4] = {0, 0, 0, 0};
        auto add = [&](int x, int sign) {
            uint32_t p = in.at(cl(x, w - 1), y);
            for (int c = 0; c < 4; c++) s[c] += (uint32_t)sign * ((p >> (8 * c)) & 0xff);
        };
        for (int i = -r; i <= r; i++) add(area.x + i, 1);
        uint32_t* o = &tmp[(size_t)(y - rows.y) * rows.w];
        for (int x = area.x; x < area.right(); x++) {
            *o++ = (s[0] + half) / n | (s[1] + half) / n << 8 | (s[2] + half) / n << 16 |
                   (s[3] + half) / n << 24;
            if (x + 1 == area.right()) break;   // the next column is outside the input
            add(x + r + 1, 1);
            add(x - r, -1);
        }
    }
    out.own.assign((size_t)area.w * area.h, 0);
    out.p = out.own.data();
    out.r = area;
    out.stride = area.w;
    for (int x = area.x; x < area.right(); x++) {
        uint32_t s[4] = {0, 0, 0, 0};
        auto add = [&](int y, int sign) {
            uint32_t p = tmp[(size_t)(cl(y, h - 1) - rows.y) * rows.w + (x - area.x)];
            for (int c = 0; c < 4; c++) s[c] += (uint32_t)sign * ((p >> (8 * c)) & 0xff);
        };
        for (int i = -r; i <= r; i++) add(area.y + i, 1);
        for (int y = area.y; y < area.bottom(); y++) {
            out.own[(size_t)(y - area.y) * area.w + (x - area.x)] =
                (s[0] + half) / n | (s[1] + half) / n << 8 | (s[2] + half) / n << 16 |
                (s[3] + half) / n << 24;
            if (y + 1 == area.bottom()) break;
            add(y + r + 1, 1);
            add(y - r, -1);
        }
    }
}
}  // namespace

void blurBoxes(const uint32_t* src, uint32_t* dst, int w, int h, const Rect& area, int r)
{
    Rect image(0, 0, w, h);
    Rect a3 = area.intersect(image);
    if (a3.empty()) return;
    if (r <= 0) {
        for (int y = a3.y; y < a3.bottom(); y++)
            memcpy(dst + (size_t)y * w + a3.x, src + (size_t)y * w + a3.x, (size_t)a3.w * 4);
        return;
    }
    Rect a2 = a3.inflate(r).intersect(image), a1 = a2.inflate(r).intersect(image);
    Plane p0, p1, p2, p3;
    p0.p = src;
    p0.r = image;
    p0.stride = w;
    boxPass(p0, p1, a1, w, h, r);
    boxPass(p1, p2, a2, w, h, r);
    boxPass(p2, p3, a3, w, h, r);
    for (int y = a3.y; y < a3.bottom(); y++)
        memcpy(dst + (size_t)y * w + a3.x, &p3.own[(size_t)(y - a3.y) * a3.w], (size_t)a3.w * 4);
}

}  // namespace ws
