#include "raster.h"

namespace wincompat
{
namespace
{
uint32_t rgb(Word v)
{
    return uint32_t(((v & 255) << 16) | (v & 0xff00) | ((v >> 16) & 255));
}
int coord(Word v) { return std::clamp(int(signed32(v)), -4096, 4096); }
constexpr Word Stock = 0x500, SystemBrush = 0x520, Object = 0x600;
// RGB, indexed by COLOR_* in winuser.h. Convert to COLORREF only at the ABI.
constexpr uint32_t systemColors[] = {
    0xc8c8c8, 0x186bc6, 0x99b4d1, 0xbfcddb, 0xf0f0f0, 0xffffff, 0x646464, 0x000000,
    0x000000, 0x000000, 0xb4b4b4, 0xf4f7fc, 0xababab, 0x0078d7, 0xffffff, 0xf0f0f0,
    0xa0a0a0, 0x6d6d6d, 0x000000, 0x434e54, 0xffffff, 0x696969, 0xe3e3e3, 0x000000,
    0xffffe1, 0x000000, 0x0066cc, 0xb9d1ea, 0xd7e4f2, 0x3399ff, 0xf0f0f0,
};
constexpr unsigned colorCount = sizeof(systemColors) / sizeof(*systemColors);
}

uint32_t Process::objectColor(Word handle) const
{
    if (handle >= Object && handle - Object < objects.size()) {
        const auto& obj = objects[size_t(handle - Object)];
        if (obj.width >= 0) return obj.color;
    }
    constexpr uint32_t colors[] = {0xffffffff, 0xffcccccc, 0xff888888, 0xff444444, 0xff000000,
                                   0, 0xffffffff, 0xff000000, 0};
    if (handle >= Stock && handle <= Stock + 8) return colors[handle - Stock];
    if (handle >= SystemBrush && handle - SystemBrush < colorCount)
        return 0xff000000u | systemColors[handle - SystemBrush];
    return window.background;
}

bool Process::drawCall(const string& name, Word& result, unsigned& count)
{
    auto call = [&](unsigned n, Word value) {
        count = n;
        result = value;
        return true;
    };
    auto object = [&](Word handle) -> FontObject* {
        if (handle < Object || handle - Object >= objects.size()) return nullptr;
        auto& obj = objects[size_t(handle - Object)];
        return obj.width >= 0 ? &obj : nullptr;
    };
    Word a = arg(0);
    if (name == "GetDC" || name == "GetWindowDC") return call(1, !a || a == Main ? DC : 0);
    if (name == "ReleaseDC") return call(2, arg(1) == DC);
    if (name == "BeginPaint") {
        Word at = arg(1);
        unsigned size = info.x64 ? 72 : 64;
        if (auto* bytes = span(at, size, Write)) memset(bytes, 0, size);
        setPointer(at, DC);
        write(at + ptr(), 4, 1);
        write(at + ptr() + 12, 4, window.width);
        write(at + ptr() + 16, 4, window.height);
        window.drawing.clear();
        screen.x = screen.y = 0;
        changed();
        return call(2, DC);
    }
    if (name == "EndPaint") { changed(); return call(2, 1); }
    if (name == "GetStockObject") return call(1, a <= 19 ? Stock + a : 0);
    if (name == "CreatePen" || name == "CreateSolidBrush") {
        bool solid = name == "CreateSolidBrush";
        unsigned n = solid ? 1 : 3;
        if (!solid && a != 0 && a != 5) return call(n, 0);
        FontObject obj{solid, 0xff000000u | rgb(solid ? a : arg(2)), solid ? 1 : std::clamp(coord(arg(1)), 1, 32)};
        if (!solid && a == 5) obj.color = 0;
        for (size_t i = 0; i < objects.size(); ++i) {
            if (objects[i].width >= 0) continue;
            objects[i] = obj;
            return call(n, Object + i);
        }
        if (objects.size() >= 256) return call(n, 0);
        objects.push_back(obj);
        return call(n, Object + objects.size() - 1);
    }
    if (rasterCall(name, result, count)) return true;
    if (fontCall(name, result, count)) return true;
    if (name == "DeleteObject") {
        auto* obj = object(a);
        if (!obj || screen.pen == a || screen.brush == a || screen.font == a) return call(1, 0);
        for (auto& item : contexts)
            if (item.used && (item.pen == a || item.brush == a || item.font == a)) return call(1, 0);
        obj->width = -1;
        return call(1, 1);
    }
    if (name == "GetSysColor") return call(1, a < colorCount ? rgb(systemColors[a]) : 0);
    if (name == "GetSysColorBrush") return call(1, a < colorCount ? SystemBrush + a : 0);
    auto* dc = context(a);
    if (!dc) return false;
    if (name == "SelectClipRgn" || name == "IntersectClipRect") {
        if (name == "SelectClipRgn") {
            if (arg(1)) return call(2, 0);
            dc->left = dc->top = 0;
            dc->right = dc->bottom = 4096;
            return call(2, 2);
        }
        dc->left = std::max(dc->left, coord(arg(1)));
        dc->top = std::max(dc->top, coord(arg(2)));
        dc->right = std::min(dc->right, coord(arg(3)));
        dc->bottom = std::min(dc->bottom, coord(arg(4)));
        if (dc == &screen && window.pixels.empty()) (void)Pixels(*this, dc);
        return call(5, dc->left < dc->right && dc->top < dc->bottom ? 2 : 1);
    }
    if (name == "SetMapMode") return call(2, arg(1) == 1 ? 1 : 0);
    if (name == "SelectObject") {
        Word handle = arg(1);
        auto* obj = object(handle);
        bool system = handle >= SystemBrush && handle - SystemBrush < colorCount;
        if (!obj && !system && (handle < Stock || handle > Stock + 8)) return call(2, 0);
        Word& slot = (obj ? obj->brush : system || handle <= Stock + 5) ? dc->brush : dc->pen;
        Word old = slot;
        slot = handle;
        return call(2, old);
    }
    if (name == "SetTextColor" || name == "SetBkColor") {
        auto& current = name == "SetTextColor" ? dc->textColor : dc->bgColor;
        unsigned old = rgb(current);
        current = 0xff000000u | rgb(arg(1));
        return call(2, old);
    }
    if (name == "SetBkMode" || name == "SetTextAlign") {
        auto& slot = name == "SetBkMode" ? dc->backgroundMode : dc->align;
        unsigned old = slot;
        slot = unsigned(arg(1));
        return call(2, old);
    }
    if (name == "MoveToEx") {
        if (arg(3)) { write(arg(3), 4, dc->x); write(arg(3) + 4, 4, dc->y); }
        dc->x = coord(arg(1));
        dc->y = coord(arg(2));
        return call(4, 1);
    }
    Drawing d;
    d.color = objectColor(dc->pen);
    if (auto* obj = object(dc->pen)) d.thickness = obj->width;
    d.x = coord(arg(1));
    d.y = coord(arg(2));
    result = 1;
    if (name == "Polygon" || name == "Polyline") {
        bool polygon = name == "Polygon";
        unsigned n = unsigned(arg(2));
        if (n < 2 || n > 2048 || !span(arg(1), n * 8)) return call(3, 0);
        struct Point { int x, y; };
        vector<Point> pts;
        int top = 4096, bottom = -4096;
        for (unsigned i = 0; i < n; ++i) {
            Word at = arg(1) + i * 8;
            int x = coord(read(at, 4)), y = coord(read(at + 4, 4));
            pts.push_back({x, y});
            top = std::min(y, top);
            bottom = std::max(y, bottom);
        }
        if (polygon) pts.push_back(pts.front());
        Pixels out(*this, dc);
        if (!out.data) return call(3, 0);
        if (unsigned fill = objectColor(dc->brush); polygon && fill) {
            vector<int> xs;
            for (int y = std::max(top, out.top); y < std::min(bottom, out.bottom); ++y) {
                xs.clear();
                for (unsigned i = 0; i < n; ++i) {
                    Point low = pts[i], high = pts[i + 1];
                    if (low.y > high.y) std::swap(low, high);
                    if (low.y <= y && y < high.y)
                        xs.push_back(low.x + (high.x - low.x) * (2 * (y - low.y) + 1) / (2 * (high.y - low.y)));
                }
                if (xs.size() > 1) std::sort(xs.begin(), xs.end());
                for (size_t i = 1; i < xs.size(); i += 2) out.fill(xs[i - 1], y, xs[i] + 1, fill);
            }
            apiCost += n * unsigned(bottom - top);
        }
        d.kind = Drawing::Line;
        for (size_t i = 1; i < pts.size() && d.color; ++i) {
            d.x = pts[i - 1].x; d.y = pts[i - 1].y;
            d.x2 = pts[i].x; d.y2 = pts[i].y;
            render(*dc, d);
        }
        if (dc == &screen) changed();
        return call(3, 1);
    }
    if (name == "LineTo") {
        count = 3;
        d.kind = Drawing::Line;
        d.x2 = d.x; d.y2 = d.y;
        d.x = dc->x; d.y = dc->y;
        dc->x = d.x2; dc->y = d.y2;
    } else if (name == "Rectangle" || name == "Ellipse") {
        count = 5;
        d.kind = name == "Rectangle" ? Drawing::Box : Drawing::Ellipse;
        d.x2 = coord(arg(3)); d.y2 = coord(arg(4));
        d.fill = objectColor(dc->brush);
    } else if (name == "FillRect") {
        count = 3;
        d.kind = Drawing::Fill;
        d.x = coord(read(arg(1), 4)); d.y = coord(read(arg(1) + 4, 4));
        d.x2 = coord(read(arg(1) + 8, 4)); d.y2 = coord(read(arg(1) + 12, 4));
        Word brush = arg(2);
        d.fill = objectColor(brush && brush <= colorCount ? SystemBrush + brush - 1 : brush);
    } else return false;
    if (!render(*dc, std::move(d))) result = 0;
    return true;
}
}
