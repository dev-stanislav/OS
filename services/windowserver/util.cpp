#include "util.h"

#include <stdarg.h>
#include <stdio.h>
#include <time.h>

#include <base/system.h>

namespace ws {

// Appends the parts of `r` outside `cut` to `out`.
static void splitOutside(const Rect& r, const Rect& cut, std::vector<Rect>& out)
{
    Rect i = r.intersect(cut);
    if (i.empty()) {
        out.push_back(r);
        return;
    }
    if (i.y > r.y) out.push_back(Rect(r.x, r.y, r.w, i.y - r.y));
    if (i.bottom() < r.bottom()) out.push_back(Rect(r.x, i.bottom(), r.w, r.bottom() - i.bottom()));
    if (i.x > r.x) out.push_back(Rect(r.x, i.y, i.x - r.x, i.h));
    if (i.right() < r.right()) out.push_back(Rect(i.right(), i.y, r.right() - i.right(), i.h));
}

void Region::add(const Rect& r)
{
    if (r.empty()) return;
    // Only the uncovered parts are new, so the set stays disjoint.
    std::vector<Rect> pieces{r}, next;
    for (const Rect& have : rects_) {
        if (have.contains(r)) return;
        next.clear();
        for (const Rect& p : pieces) splitOutside(p, have, next);
        pieces.swap(next);
        if (pieces.empty()) return;
    }
    rects_.insert(rects_.end(), pieces.begin(), pieces.end());
}

void Region::subtract(const Rect& r)
{
    if (r.empty() || rects_.empty()) return;
    std::vector<Rect> out;
    out.reserve(rects_.size() + 3);
    for (const Rect& have : rects_) splitOutside(have, r, out);
    rects_.swap(out);
}

void Region::intersect(const Rect& r)
{
    size_t n = 0;
    for (const Rect& have : rects_) {
        Rect i = have.intersect(r);
        if (!i.empty()) rects_[n++] = i;
    }
    rects_.resize(n);
}

Region Region::intersected(const Region& o) const
{
    Region out;
    for (const Rect& a : rects_)
        for (const Rect& b : o.rects_) {
            Rect i = a.intersect(b);
            if (!i.empty()) out.rects_.push_back(i);    // disjoint x disjoint stays disjoint
        }
    return out;
}

bool Region::intersects(const Rect& r) const
{
    for (const Rect& have : rects_)
        if (have.intersects(r)) return true;
    return false;
}

bool Region::contains(const Rect& r) const
{
    if (r.empty()) return true;
    std::vector<Rect> pieces{r}, next;
    for (const Rect& have : rects_) {
        next.clear();
        for (const Rect& p : pieces) splitOutside(p, have, next);
        pieces.swap(next);
        if (pieces.empty()) return true;
    }
    return false;
}

Rect Region::bounds() const
{
    Rect b;
    for (const Rect& r : rects_) b = b.unite(r);
    return b;
}

long Region::area() const
{
    long a = 0;
    for (const Rect& r : rects_) a += (long)r.w * r.h;
    return a;
}

void Region::simplify(size_t max)
{
    if (rects_.size() <= max) return;
    Rect b = bounds();
    rects_.clear();
    rects_.push_back(b);
}

bool quiet = false;

void info(const char* fmt, ...)
{
    if (quiet) return;
    char text[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    base::logInfo("%s", text);
}

Nanos monotonicNow()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (Nanos)ts.tv_sec * 1000000000ull + (Nanos)ts.tv_nsec;
}

double cubicBezier(double x1, double y1, double x2, double y2, double x)
{
    if (x <= 0) return 0;
    if (x >= 1) return 1;
    auto bez = [](double a, double b, double t) {
        double u = 1 - t;
        return 3 * u * u * t * a + 3 * u * t * t * b + t * t * t;
    };
    double lo = 0, hi = 1, t = x;
    for (int i = 0; i < 24; i++) {              // bisection: monotonic in x
        double v = bez(x1, x2, t);
        if (fabs(v - x) < 1e-5) break;
        if (v < x) lo = t; else hi = t;
        t = (lo + hi) / 2;
    }
    return bez(y1, y2, t);
}

double ease(Curve c, double t)
{
    if (t <= 0) return 0;
    if (t >= 1) return 1;
    switch (c) {
    case Curve::Linear: return t;
    case Curve::Standard: return cubicBezier(0.2, 0.0, 0.0, 1.0, t);
    case Curve::Decelerate: return cubicBezier(0.0, 0.0, 0.0, 1.0, t);
    case Curve::Accelerate: return cubicBezier(0.3, 0.0, 1.0, 1.0, t);
    case Curve::Spring: {
        // Critically damped start with a small overshoot (damping 0.78).
        const double z = 0.78, w = 9.5;
        double wd = w * sqrt(1 - z * z);
        return 1 - exp(-z * w * t) * (cos(wd * t) + z * w / wd * sin(wd * t));
    }
    }
    return t;
}

bool utf8Ok(const char* text, size_t size)
{
    const unsigned char* p = (const unsigned char*)text;
    for (size_t i = 0; i < size;) {
        unsigned c = p[i];
        size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (!n || i + n > size) return false;
        uint32_t cp = n == 1 ? c : c & (0xff >> (n + 1));
        for (size_t k = 1; k < n; k++) {
            if ((p[i + k] & 0xc0) != 0x80) return false;
            cp = cp << 6 | (p[i + k] & 0x3f);
        }
        static const uint32_t least[5] = {0, 0, 0x80, 0x800, 0x10000};
        if (cp < least[n] || cp > 0x10ffff || (cp >= 0xd800 && cp < 0xe000)) return false;
        i += n;
    }
    return true;
}

std::string fieldString(const char* field, size_t size)
{
    size_t n = strnlen(field, size);
    if (n == size && n) n--;                    // unterminated: drop the last byte
    while (n && !utf8Ok(field, n)) n--;         // cut a broken tail
    std::string out(field, n);
    for (char& c : out)
        if ((unsigned char)c < 0x20 || c == 0x7f) c = ' ';
    return out;
}

void setField(char* field, size_t size, const std::string& text)
{
    size_t n = text.size() < size - 1 ? text.size() : size - 1;
    while (n && !utf8Ok(text.data(), n)) n--;
    memset(field, 0, size);
    memcpy(field, text.data(), n);
}

}  // namespace ws
