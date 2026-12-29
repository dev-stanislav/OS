#include "document.h"

#include <algorithm>
#include <cstdlib>

namespace paint
{
namespace
{
gfx_rect area(const gfx_surface* s) { return {0, 0, s->width, s->height}; }
constexpr size_t historyPixels = 12 * 1024 * 1024;  // 48 MiB plus the active canvas
}

bool Document::accepts(int w, int h)
{
    return w > 0 && h > 0 && w <= 8192 && h <= 8192 && w <= maxPixels / h;
}

Document::Surface Document::blank(int w, int h)
{
    if (!accepts(w, h)) return {};
    return Surface(gfx_surface_create(w, h), gfx_surface_destroy);
}

Document::Document()
{
    current.image = blank(800, 448);
    if (image()) gfx_clear(surface(), area(image()), 0xffffffff);
}

bool Document::decode(const void* bytes, size_t size, bool replace)
{
    const char* type = nullptr;
    int w = 0, h = 0;
    if (!gfx_image_info(bytes, size, &w, &h, &type) || !accepts(w, h)) return false;
    Surface pic(gfx_image_decode(bytes, size), gfx_surface_destroy);
    if (!pic || pic->width != w || pic->height != h) return false;
    if (replace) {
        past.clear();
        future.clear();
        current = {std::move(pic), ++next};
        markSaved(current.revision);
    } else {
        commit(std::move(pic));
    }
    return true;
}

void Document::trim()
{
    size_t count = 0;
    auto pixels = [](const State& s) { return size_t(s.image->stride) * s.image->height; };
    for (auto& s : past) count += pixels(s);
    for (auto& s : future) count += pixels(s);
    while (count > historyPixels || past.size() + future.size() > 48) {
        auto& older = future.size() > past.size() ? future : past;
        count -= pixels(older.front());
        older.erase(older.begin());
    }
}
void Document::commit(Surface pic)
{
    future.clear();
    if (image()) past.push_back(std::move(current));
    current = {std::move(pic), ++next};
    trim();
}
void Document::undo()
{
    if (!canUndo()) return;
    future.push_back(std::move(current));
    current = std::move(past.back());
    past.pop_back();
    trim();
}
void Document::redo()
{
    if (!canRedo()) return;
    past.push_back(std::move(current));
    current = std::move(future.back());
    future.pop_back();
    trim();
}
bool Document::begin()
{
    if (!image()) return false;
    auto nextImage = blank(width(), height());
    if (!nextImage) return false;
    gfx_copy(nextImage.get(), 0, 0, image(), area(image()));
    commit(std::move(nextImage));
    return true;
}
gfx_color Document::pixel(int x, int y) const
{
    if (!image() || x < 0 || y < 0 || x >= width() || y >= height()) return 0;
    return gfx_unpremultiply(image()->pixels[y * image()->stride + x]);
}
bool Document::flood(int x, int y, gfx_color color)
{
    if (!image() || x < 0 || y < 0 || x >= width() || y >= height()) return false;
    auto before = snapshot();
    uint32_t source = image()->pixels[y * image()->stride + x];
    uint32_t fill = gfx_premultiply(color);
    if (source == fill) return true;
    // Mark each pixel when queued. Never recurse, even for a single huge region.
    size_t capacity = size_t(width()) * height();
    auto* stack = static_cast<int*>(malloc(sizeof(int) * capacity));
    if (!stack || !begin()) {
        free(stack);
        return false;
    }
    auto* s = surface();
    size_t count = 0;
    // Antialiased strokes leave partially covered pixels on the inside.
    // Finish those pixels only when their colour is a mix of the two inks
    // and they touch the original stroke. Never propagate across an edge.
    auto channel = [](uint32_t p, int c) { return int((p >> c) & 255); };
    int axis = 0, span = 0;
    for (int c : {0, 8, 16}) {
        int d = channel(fill, c) - channel(source, c);
        if (abs(d) > abs(span)) {
            span = d;
            axis = c;
        }
    }
    auto mixture = [&](uint32_t p) {
        if (p == fill || abs(span) < 10 || (source & p & fill) >> 24 != 255) return false;
        int pos = channel(p, axis) - channel(source, axis);
        if (pos * span <= 0 || abs(pos) >= abs(span)) return false;
        for (int c : {0, 8, 16}) {
            int d = channel(p, c) - channel(source, c);
            int mix = (channel(fill, c) - channel(source, c)) * pos;
            if (abs(d * span - mix) > 2 * abs(span)) return false;
        }
        return true;
    };
    auto edge = [&](int at) {
        int x = at % s->stride, y = at / s->stride;
        auto* original = before->pixels + y * before->stride + x;
        auto finish = [&](int dx, int dy) {
            // Diagonals may cover more than one sample at the stroke edge.
            for (int n = 1; n <= 3; ++n) {
                if (x + n * dx < 0 || x + n * dx >= s->width || y + n * dy < 0 || y + n * dy >= s->height)
                    return;
                auto next = original[n * (dy * before->stride + dx)];
                if (next == fill) {
                    for (int j = 0; j < n; ++j) s->pixels[at + j * (dy * s->stride + dx)] = fill;
                    return;
                }
                if (!mixture(next)) return;
            }
        };
        finish(-1, 0);
        finish(1, 0);
        finish(0, -1);
        finish(0, 1);
    };
    auto visit = [&](int at) {
        if (s->pixels[at] != source) {
            if (mixture(s->pixels[at])) edge(at);
            return;
        }
        s->pixels[at] = fill;
        stack[count++] = at;
    };
    visit(y * s->stride + x);
    while (count) {
        int at = stack[--count];
        int col = at % s->stride;
        if (col) visit(at - 1);
        if (col + 1 < s->width) visit(at + 1);
        if (at >= s->stride) visit(at - s->stride);
        if (at < (s->height - 1) * s->stride) visit(at + s->stride);
    }
    free(stack);
    return true;
}

bool Document::resize(int w, int h, bool scale)
{
    if (w == width() && h == height()) return true;
    auto pic = blank(w, h);
    if (!pic) return false;
    if (scale && image()) {
        gfx_scale(pic.get(), area(pic.get()), image(), area(image()));
    } else {
        gfx_clear(pic.get(), area(pic.get()), 0xffffffff);
        if (image()) gfx_copy(pic.get(), 0, 0, image(), area(image()));
    }
    commit(std::move(pic));
    return true;
}
bool Document::crop(gfx_rect r)
{
    if (!image()) return false;
    r = gfx_rect_intersect(r, area(image()));
    auto pic = blank(r.w, r.h);
    if (!pic) return false;
    gfx_copy(pic.get(), 0, 0, image(), r);
    commit(std::move(pic));
    return true;
}
bool Document::transform(bool rotate)
{
    auto pic = rotate ? blank(height(), width()) : blank(width(), height());
    if (!pic) return false;
    for (int y = 0; y < height(); y++) {
        auto* row = image()->pixels + y * image()->stride;
        for (int x = 0; x < width(); x++) {
            int dx = rotate ? height() - y - 1 : width() - x - 1;
            int dy = rotate ? x : y;
            pic->pixels[dy * pic->stride + dx] = row[x];
        }
    }
    commit(std::move(pic));
    return true;
}
}  // namespace paint
