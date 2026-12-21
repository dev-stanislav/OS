// Geometry, regions, easing curves and small helpers of the window server.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <luma/protocol.h>

namespace ws {

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    Rect() = default;
    Rect(int x, int y, int w, int h) : x(x), y(y), w(w), h(h) {}
    explicit Rect(const luma_rect& r) : x(r.x), y(r.y), w(r.w), h(r.h) {}
    bool empty() const { return w <= 0 || h <= 0; }
    int right() const { return x + w; }
    int bottom() const { return y + h; }
    bool contains(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    bool contains(const Rect& r) const
    {
        return r.x >= x && r.y >= y && r.right() <= right() && r.bottom() <= bottom();
    }
    bool intersects(const Rect& r) const
    {
        return !empty() && !r.empty() && r.x < right() && x < r.right() && r.y < bottom() &&
               y < r.bottom();
    }
    Rect intersect(const Rect& r) const
    {
        int x0 = x > r.x ? x : r.x, y0 = y > r.y ? y : r.y;
        int x1 = right() < r.right() ? right() : r.right();
        int y1 = bottom() < r.bottom() ? bottom() : r.bottom();
        return x1 > x0 && y1 > y0 ? Rect(x0, y0, x1 - x0, y1 - y0) : Rect();
    }
    Rect unite(const Rect& r) const             // bounding box
    {
        if (empty()) return r;
        if (r.empty()) return *this;
        int x0 = x < r.x ? x : r.x, y0 = y < r.y ? y : r.y;
        int x1 = right() > r.right() ? right() : r.right();
        int y1 = bottom() > r.bottom() ? bottom() : r.bottom();
        return Rect(x0, y0, x1 - x0, y1 - y0);
    }
    Rect inflate(int d) const { return Rect(x - d, y - d, w + 2 * d, h + 2 * d); }
    Rect moved(int dx, int dy) const { return Rect(x + dx, y + dy, w, h); }
    bool operator==(const Rect& r) const { return x == r.x && y == r.y && w == r.w && h == r.h; }
    bool operator!=(const Rect& r) const { return !(*this == r); }
    luma_rect luma() const { return luma_rect{x, y, w, h}; }
};

// A set of disjoint rectangles.  Exact: nothing is merged behind the caller's
// back, because occlusion needs under- and damage over-approximation.
class Region {
public:
    Region() = default;
    explicit Region(const Rect& r) { if (!r.empty()) rects_.push_back(r); }
    const std::vector<Rect>& rects() const { return rects_; }
    bool empty() const { return rects_.empty(); }
    void clear() { rects_.clear(); }
    void add(const Rect& r);
    void add(const Region& o) { for (const Rect& r : o.rects_) add(r); }
    void subtract(const Rect& r);
    void subtract(const Region& o) { for (const Rect& r : o.rects_) subtract(r); }
    void intersect(const Rect& r);
    Region intersected(const Region& o) const;
    bool intersects(const Rect& r) const;
    bool contains(const Rect& r) const;         // r is completely inside
    Rect bounds() const;
    long area() const;
    // Fewer, larger rectangles covering at least the same area (damage only).
    void simplify(size_t max);
private:
    std::vector<Rect> rects_;
};

// --- Time ------------------------------------------------------------------------
using Nanos = uint64_t;
constexpr Nanos kMs = 1000000ull;
Nanos monotonicNow();

// --- Curves (DESIGN.md "Motion") ----------------------------------------------
enum class Curve : uint8_t { Linear, Standard, Decelerate, Accelerate, Spring };
// Cubic Bezier through (0,0) (x1,y1) (x2,y2) (1,1), solved for x.
double cubicBezier(double x1, double y1, double x2, double y2, double x);
double ease(Curve c, double t);

struct RectF {
    float x = 0, y = 0, w = 0, h = 0;
    RectF() = default;
    RectF(float x, float y, float w, float h) : x(x), y(y), w(w), h(h) {}
    RectF(const Rect& r) : x((float)r.x), y((float)r.y), w((float)r.w), h((float)r.h) {}
    Rect round() const
    {
        int x0 = (int)lroundf(x), y0 = (int)lroundf(y);
        int x1 = (int)lroundf(x + w), y1 = (int)lroundf(y + h);
        return Rect(x0, y0, x1 > x0 ? x1 - x0 : 1, y1 > y0 ? y1 - y0 : 1);
    }
    RectF scaledAboutCentre(float s) const
    {
        return RectF(x + w * (1 - s) / 2, y + h * (1 - s) / 2, w * s, h * s);
    }
};
inline float mixf(float a, float b, float t) { return a + (b - a) * t; }
inline RectF mix(const RectF& a, const RectF& b, float t)
{
    return RectF(mixf(a.x, b.x, t), mixf(a.y, b.y, t), mixf(a.w, b.w, t), mixf(a.h, b.h, t));
}

template <class T> inline T clampv(T v, T lo, T hi) { return v < lo ? lo : v > hi ? hi : v; }

// Progress messages (the log); tests switch them off.  Errors always print.
extern bool quiet;
void info(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// Copies a fixed protocol string field safely: always terminated, valid UTF-8,
// no control characters.
std::string fieldString(const char* field, size_t size);
void setField(char* field, size_t size, const std::string& text);
bool utf8Ok(const char* text, size_t size);

}  // namespace ws
