// HTML Canvas 2D uses transparent libgfx surfaces. Their storage is budgeted
// independently from QuickJS, including offscreen canvases used as sprites.
#include "canvas.h"
#include <cmath>

namespace ripple
{
struct Canvas {
    gfx_surface* pixels = nullptr;
    gfx_path* path = nullptr;
    gfx_canvas gc{};
    gfx_font* font = nullptr;
    unsigned segments = 0;
    Canvas(int w, int h)
    {
        pixels = gfx_surface_create(w, h);
        path = gfx_path_create();
        gfx_canvas_init(&gc, pixels);
    }
    ~Canvas()
    {
        gfx_canvas_finish(&gc);
        if (font) gfx_font_release(font);
        if (path) gfx_path_destroy(path);
        if (pixels) gfx_surface_destroy(pixels);
    }
};

namespace
{
Canvas* get(Page& page, Element* e)
{
    auto it = page.canvases.find(e);
    if (it != page.canvases.end()) return it->second.get();
    if (page.canvases.size() >= 40) return nullptr;
    int w = 300, h = 150;
    if (!web::parseInteger(e->attrValue("width"), &w)) w = 300;
    if (!web::parseInteger(e->attrValue("height"), &h)) h = 150;
    if (w < 1 || h < 1 || w > 4096 || h > 4096) return nullptr;
    size_t used = w * h;
    for (const auto& entry : page.canvases)
        used += entry.second->pixels->width * entry.second->pixels->height;
    if (used > 4000000) return nullptr;
    auto surface = std::make_shared<Canvas>(w, h);
    if (!surface->pixels || !surface->path) return nullptr;
    page.canvases[e] = surface;
    return surface.get();
}

struct Args {
    JSContext* ctx;
    int count;
    JSValueConst* values;
    float operator[](int i) const
    {
        double n = 0;
        if (i >= count || !JS_IsNumber(values[i])) return 0;
        JS_ToFloat64(ctx, &n, values[i]);
        return std::isfinite(n) ? float(std::clamp(n, -65536., 65536.)) : 0;
    }
    string text(int i, size_t limit = 128) const
    {
        if (i >= count || !JS_IsString(values[i])) return {};
        size_t size = 0;
        auto* raw = JS_ToCStringLen(ctx, &size, values[i]);
        if (!raw) {
            JS_FreeValue(ctx, JS_GetException(ctx));
            return {};
        }
        string result(raw, std::min(limit, size));
        JS_FreeCString(ctx, raw);
        return result;
    }
    gfx_rectf box(int i) const
    {
        float x = (*this)[i], y = (*this)[i + 1], w = (*this)[i + 2], h = (*this)[i + 3];
        return {w < 0 ? x + w : x, h < 0 ? y + h : y, std::abs(w), std::abs(h)};
    }
    uint32_t color(int i) const
    {
        web::Color color;
        return web::parseColor(text(i), &color) ? color.argb : 0xff000000;
    }
};

gfx_paint paint(const Args& a, int first)
{
    int kind = int(a[first]);
    if (kind != 1 && kind != 2) return gfx_paint_color(a.color(first + 1));
    gfx_paint p{};
    p.kind = kind == 1 ? GFX_PAINT_LINEAR : GFX_PAINT_RADIAL;
    p.from = {a[first + 1], a[first + 2]};
    p.to = {a[first + 3], a[first + 4]};
    for (int i = first + 5; i + 1 < a.count && p.nstops < 8; i += 2)
        p.stops[p.nstops++] = {std::clamp(a[i], 0.f, 1.f), a.color(i + 1)};
    if (!p.nstops) return gfx_paint_color(GFX_TRANSPARENT);
    if (p.nstops == 1) return gfx_paint_color(p.stops[0].color);
    return p;
}

JSValue imageData(Canvas& canvas, const Args& a, bool read)
{
    int x = int(a[0]), y = int(a[1]), w = int(a[2]), h = int(a[3]);
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || w * h > 1024 * 1024)
        return JS_ThrowRangeError(a.ctx, "ImageData size");
    size_t bytes = size_t(w) * h * 4;
    vector<uint8_t> out;
    uint8_t* pixels = nullptr;
    if (read) {
        out.resize(bytes);
        pixels = out.data();
    } else {
        if (a.count < 5) return JS_ThrowTypeError(a.ctx, "ImageData buffer");
        size_t size = 0;
        pixels = JS_GetArrayBuffer(a.ctx, &size, a.values[4]);
        if (!pixels) return JS_EXCEPTION;
        if (size != bytes) return JS_ThrowRangeError(a.ctx, "ImageData length");
    }
    const auto& s = *canvas.pixels;
    for (int j = std::max(0, -y); j < std::min(h, s.height - y); j++) {
        for (int i = std::max(0, -x); i < std::min(w, s.width - x); i++) {
            auto& pixel = s.pixels[(y + j) * s.stride + x + i];
            uint8_t* rgba = pixels + (j * w + i) * 4;
            if (read) {
                auto color = gfx_unpremultiply(pixel);
                rgba[0] = color >> 16;
                rgba[1] = color >> 8;
                rgba[2] = color;
                rgba[3] = color >> 24;
            } else
                pixel = gfx_premultiply(GFX_RGBA(rgba[0], rgba[1], rgba[2], rgba[3]));
        }
    }
    return read ? JS_NewArrayBufferCopy(a.ctx, pixels, bytes) : JS_UNDEFINED;
}

void ellipse(gfx_path* path, const Args& a)
{
    constexpr float tau = 6.28318530718f;
    float cx = a[0], cy = a[1], rx = a[2], ry = a[3], rotation = a[4], begin = a[5], sweep = a[6] - a[5];
    if (rx <= 0 || ry <= 0) return;
    if (!a[7] && sweep >= tau)
        sweep = tau;
    else if (a[7] && sweep <= -tau)
        sweep = -tau;
    else {
        sweep = std::fmod(sweep, tau);
        if (sweep < 0 && !a[7]) sweep += tau;
        if (sweep > 0 && a[7]) sweep -= tau;
    }
    if (rotation == 0 && std::abs(sweep) >= tau - .00001f) {
        gfx_path_ellipse(path, {cx - rx, cy - ry, 2 * rx, 2 * ry});
        return;
    }
    float cosine = std::cos(rotation), sine = std::sin(rotation);
    int steps = std::clamp(int(std::abs(sweep) * std::sqrt(std::max(rx, ry)) * 1.4f), 8, 160);
    for (int i = 0; i <= steps; i++) {
        float angle = begin + sweep * i / steps;
        float x = rx * std::cos(angle), y = ry * std::sin(angle);
        float px = cx + x * cosine - y * sine, py = cy + x * sine + y * cosine;
        if (i == 0)
            gfx_path_move(path, px, py);
        else
            gfx_path_line(path, px, py);
    }
}
}

void Page::paintCanvas(mk::Painter& painter, Element* el, Rect r)
{
    if (const auto* frame = graphicsSurface(el)) {
        gfx_draw_image(painter.canvas(), frame, nullptr, {r.x, r.y, r.w, r.h}, GFX_BILINEAR);
        return;
    }
    auto it = canvases.find(el);
    if (it == canvases.end()) return;
    auto* pixels = it->second->pixels;
    gfx_draw_image(painter.canvas(), pixels, nullptr, {r.x, r.y, r.w, r.h}, GFX_BILINEAR);
}

JSValue canvasCommand(Page& page, JSContext* ctx, Element* el, Element* src, const string& op, int count,
                      JSValueConst* args)
{
    if (!el || !el->is(web::T_canvas)) return JS_ThrowTypeError(ctx, "expected canvas");
    if (op == "reset") {
        page.canvases.erase(el);
        page.repaint = true;
        return JS_UNDEFINED;
    }
    auto* canvas = get(page, el);
    if (!canvas) return JS_ThrowRangeError(ctx, "canvas surface limit");
    const Args a{ctx, count, args};
    gfx_canvas* c = &canvas->gc;
    auto* path = canvas->path;
    auto& state = c->state[c->depth];
    if (op == "save") {
        if (c->depth + 1 < GFX_STATE_MAX) gfx_save(c);
    } else if (op == "restore") {
        if (c->depth > 0) gfx_restore(c);
    } else if (op == "matrix") {
        state.matrix = {a[0], a[1], a[2], a[3], a[4], a[5]};
    } else if (op == "begin") {
        gfx_path_reset(path);
        canvas->segments = 0;
    } else if (op == "get") {
        return imageData(*canvas, a, true);
    } else if (op == "put") {
        page.repaint = true;
        return imageData(*canvas, a, false);
    } else if (op == "clip") {
        gfx_clip_path(c, path);
    } else if (op == "width" || op == "text") {
        if (!canvas->font) canvas->font = gfx_font_load("/System/Library/Fonts/Inter-Regular.ttf");
        if (!canvas->font) return JS_UNDEFINED;
        auto text = a.text(0, 4096);
        float size = std::clamp(a[1], 1.f, 256.f);
        float w = gfx_text_width(canvas->font, size, text.data(), int(text.size()));
        if (op == "width") return JS_NewFloat64(ctx, w);
        float x = a[2] - w * a[4], y = a[3];
        state.opacity = std::clamp(a[5], 0.f, 1.f);
        gfx_draw_text(c, canvas->font, size, x, y, text.data(), int(text.size()), a.color(6));
        page.repaint = true;
    } else if (op == "image") {
        const gfx_surface* pixels = nullptr;
        auto it = page.canvases.find(src);
        if (it != page.canvases.end())
            pixels = it->second->pixels;
        else if (src && src->is(web::T_img))
            if (auto* image = page.imageFor(src)) pixels = image->pixels.surface();
        if (!pixels || pixels == canvas->pixels) return JS_UNDEFINED;
        state.opacity = std::clamp(a[0], 0.f, 1.f);
        gfx_rectf from{0, 0, float(pixels->width), float(pixels->height)};
        if (count >= 10) from = a.box(2);
        auto to = a.box(count >= 10 ? 6 : 2);
        if (count == 4) {
            to.w = from.w;
            to.h = from.h;
        }
        if (to.w > 0 && to.h > 0 && from.w > 0 && from.h > 0)
            gfx_draw_image(c, pixels, &from, to, a[1] ? GFX_BILINEAR : GFX_NEAREST);
        page.repaint = true;
    } else if (op == "clear") {
        auto m = state.matrix;
        auto rect = a.box(0);
        float left = m.a * rect.x + m.c * rect.y + m.e;
        float top = m.b * rect.x + m.d * rect.y + m.f;
        float w = m.a * rect.w + m.c * rect.h, h = m.b * rect.w + m.d * rect.h;
        auto clip = gfx_clip_bounds(c);
        int x = std::max(clip.x, int(std::clamp(std::min(left, left + w), -65536.f, 65536.f)));
        int y = std::max(clip.y, int(std::clamp(std::min(top, top + h), -65536.f, 65536.f)));
        int right = std::min(clip.x + clip.w, int(std::clamp(std::max(left, left + w), -65536.f, 65536.f)));
        int bottom = std::min(clip.y + clip.h, int(std::clamp(std::max(top, top + h), -65536.f, 65536.f)));
        if (right > x && bottom > y) gfx_clear(canvas->pixels, {x, y, right - x, bottom - y}, 0);
        page.repaint = true;
    } else if (op == "fill" || op == "stroke" || op == "fillRect" || op == "strokeRect") {
        bool rectangle = op == "fillRect" || op == "strokeRect";
        auto* shape = rectangle ? gfx_path_create() : path;
        if (!shape) return JS_UNDEFINED;
        if (rectangle) gfx_path_rect(shape, a.box(0));
        int first = rectangle ? 4 : 0;
        state.opacity = std::clamp(a[first], 0.f, 1.f);
        auto brush = paint(a, first + 5);
        if (op == "fill" || op == "fillRect")
            gfx_fill_path(c, shape, &brush, a[first + 2] ? GFX_EVENODD : GFX_NONZERO);
        else
            gfx_stroke_path(c, shape, &brush, std::clamp(a[first + 1], .1f, 512.f),
                            a[first + 2] ? GFX_CAP_ROUND : GFX_CAP_BUTT, a[first + 3] ? GFX_JOIN_ROUND : GFX_JOIN_MITER);
        if (rectangle) gfx_path_destroy(shape);
        if (a[first + 4] > 0 && canvas->pixels->width * canvas->pixels->height <= 65536)
            gfx_blur(canvas->pixels, {0, 0, canvas->pixels->width, canvas->pixels->height},
                     std::clamp(int(a[first + 4] + .5f), 1, 8));
        page.repaint = true;
    } else {
        canvas->segments += op == "ellipse" ? 160 : 1;
        if (canvas->segments > 16384) return JS_ThrowRangeError(ctx, "canvas path limit");
        if (op == "move") gfx_path_move(path, a[0], a[1]);
        else if (op == "line") gfx_path_line(path, a[0], a[1]);
        else if (op == "quad") gfx_path_quad(path, a[0], a[1], a[2], a[3]);
        else if (op == "cubic") gfx_path_cubic(path, a[0], a[1], a[2], a[3], a[4], a[5]);
        else if (op == "ellipse") ellipse(path, a);
        else if (op == "rect") gfx_path_rect(path, a.box(0));
        else if (op == "rrect") gfx_path_rrect(path, a.box(0), std::max(0.f, a[4]));
        else if (op == "close") gfx_path_close(path);
    }
    return JS_UNDEFINED;
}
}
