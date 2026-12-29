#include "raster.h"
#include <cmath>

namespace wincompat
{
namespace
{
constexpr unsigned Black = 0x42, White = 0xff0062, Invert = 0x550009, SrcAnd = 0x8800c6,
                   SrcPaint = 0xee0086, SrcInvert = 0x660046, NotSrcCopy = 0x330008,
                   MergePaint = 0xbb0226, PatInvert = 0x5a0049, SrcErase = 0x440328;

void charge(Process& p, int w, int h)
{
    if (w > 0 && h > 0) p.apiCost += unsigned(w * h) / 64;
}

int distance(int x) { return x < 0 ? -x : x; }

void line(Pixels out, const Drawing& d)
{
    if (!d.color) return;
    int x = d.x, y = d.y, dx = distance(d.x2 - x), dy = -distance(d.y2 - y);
    int sx = x < d.x2 ? 1 : -1, sy = y < d.y2 ? 1 : -1, err = dx + dy;
    int a = d.thickness / 2, b = d.thickness - a;
    while (x != d.x2 || y != d.y2) {
        for (int row = y - a; row < y + b; ++row) out.fill(x - a, row, x + b, d.color);
        int twice = err * 2;
        if (twice >= dy) { err += dy; x += sx; }
        if (twice <= dx) { err += dx; y += sy; }
    }
}

int radius(int w, int h, int offset)
{
    if (h <= 0 || w <= 0 || distance(offset) >= h) return 0;
    double v = double(offset) / h;
    return int(.5 * w * std::sqrt(1 - v * v) + .5);
}
}

bool Process::render(DrawingContext& dc, Drawing d)
{
    auto* target = bitmap(dc.bitmap);
    bool direct = &dc == &screen;
    if (!direct && !target) return false;
    if (direct) changed();
    if ((direct && window.pixels.empty()) || d.kind == Drawing::Text) {
        auto& commands = direct ? window.drawing : target->labels;
        if (commands.size() >= MaxDraw) return fail("Drawing command limit reached");
        commands.push_back(std::move(d));
        return true;
    }
    Pixels out(*this, &dc);
    if (!out.data) return false;
    if (d.kind == Drawing::Line) {
        charge(*this, std::max(distance(d.x2 - d.x), distance(d.y2 - d.y)), d.thickness * d.thickness);
        line(out, d);
        return true;
    }
    int w = d.x2 - d.x, h = d.y2 - d.y;
    if (w <= 0 || h <= 0) return true;
    charge(*this, std::min(w, out.width), std::min(h, out.height));
    int edge = d.kind == Drawing::Fill || !d.color ? 0 : d.thickness;
    if (d.fill) out.clearLabels(d.x, d.y, d.x2, d.y2);
    for (int y = std::max(0, d.y); y < std::min(out.height, d.y2); ++y) {
        int left = d.x, right = d.x2, a = d.x + edge, b = d.x2 - edge;
        if (d.kind == Drawing::Ellipse) {
            int dy = 2 * (y - d.y) + 1 - h;
            int outer = radius(w, h, dy), inner = edge ? radius(w - 2 * edge, h - 2 * edge, dy) : outer;
            left = d.x + w / 2 - outer;
            right = d.x2 - w / 2 + outer;
            a = d.x + w / 2 - inner;
            b = d.x2 - w / 2 + inner;
            if (edge && !inner) a = b;
        } else if (y < d.y + edge || y >= d.y2 - edge) a = b;
        if (a >= b) out.fill(left, y, right, d.color);
        else {
            out.fill(left, y, a, d.color);
            out.fill(a, y, b, d.fill);
            out.fill(b, y, right, d.color);
        }
    }
    return true;
}

bool blit(Process& p, Pixels to, Region dst, Pixels from, Region src, unsigned op,
          uint32_t pattern, uint32_t transparent, bool mask)
{
    bool copy = op == SrcCopy || op == SrcAnd || op == SrcPaint || op == SrcInvert || op == NotSrcCopy ||
                op == MergePaint || op == SrcErase;
    if (!copy && op != PatCopy && op != Black && op != White && op != Invert && op != PatInvert) return false;
    if (!to.data || dst.w <= 0 || dst.h <= 0 || (copy && (!from.data || src.w <= 0 || src.h <= 0))) return false;
    int x0 = std::max(dst.x, to.left), y0 = std::max(dst.y, to.top);
    int x1 = std::min(dst.x + dst.w, std::min(to.width, to.right));
    int y1 = std::min(dst.y + dst.h, std::min(to.height, to.bottom));
    if (x1 <= x0 || y1 <= y0) return true;
    charge(p, x1 - x0, y1 - y0);
    vector<Byte> temp;
    vector<Drawing> labels;
    if (copy && from.data == to.data) {
        int pitch = distance(from.pitch);
        temp.resize(size_t(pitch) * from.height);
        for (int y = 0; y < from.height; ++y) memcpy(temp.data() + pitch * y, from.row(y), pitch);
        from.data = temp.data();
        from.pitch = pitch;
        if (from.labels) { labels = *from.labels; from.labels = &labels; }
    }
    if (!mask) to.clearLabels(x0, y0, x1, y1);
    bool fast = op == SrcCopy && !mask && from.depth == 32 && to.depth == 32 &&
                dst.w == src.w && src.x >= 0 && src.x + src.w <= from.width;
    for (int y = y0; y < y1; ++y) {
        if (op == Black || op == White || op == PatCopy) {
            to.fill(x0, y, x1, op == Black ? 0xff000000u : op == White ? 0xffffffffu : pattern);
            continue;
        }
        int sy = src.y + (y - dst.y) * src.h / dst.h;
        if (copy && (sy < 0 || sy >= from.height)) continue;
        if (fast) {
            Byte* out = to.row(y) + x0 * 4;
            memcpy(out, from.row(sy) + (x0 - dst.x + src.x) * 4, (x1 - x0) * 4);
            // RGBQUAD's reserved byte is often zero. MiniKit expects opaque pixels.
            if (!to.format) for (int x = 0; x < x1 - x0; ++x) out[4 * x + 3] = 255;
            continue;
        }
        for (int x = x0; x < x1; ++x) {
            int sx = src.x + (x - dst.x) * src.w / dst.w;
            if (copy && (sx < 0 || sx >= from.width)) continue;
            unsigned c = copy ? from.read(sx, sy) : pattern;
            if (mask && c == transparent) continue;
            switch (op) {
            case SrcAnd: c &= to.read(x, y); break;
            case SrcPaint: c |= to.read(x, y); break;
            case SrcInvert: case PatInvert: c ^= to.read(x, y); break;
            case Invert: c = ~to.read(x, y); break;
            case NotSrcCopy: c = ~c; break;
            case SrcErase: c &= ~to.read(x, y); break;
            case MergePaint: c = ~c | to.read(x, y); break;
            }
            to.put(x, y, c);
        }
    }
    if (op == SrcCopy && to.labels && from.labels) {
        for (auto d : *from.labels) {
            if (d.x < src.x || d.y < src.y || d.x >= src.x + src.w || d.y >= src.y + src.h) continue;
            d.x = dst.x + (d.x - src.x) * dst.w / src.w;
            d.y = dst.y + (d.y - src.y) * dst.h / src.h;
            if (!to.inside(d.x, d.y)) continue;
            if (d.x2) d.x2 = dst.x + (d.x2 - src.x) * dst.w / src.w;
            if (d.y2) d.y2 = dst.y + (d.y2 - src.y) * dst.h / src.h;
            if (to.labels->size() >= MaxDraw) return false;
            to.labels->push_back(std::move(d));
        }
    }
    if (to.labels == &p.window.drawing) {
        p.changed();
        p.work = 0; // A presenting PeekMessage loop may never call GetMessage.
    }
    return true;
}
}
