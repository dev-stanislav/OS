#include "engine.h"

namespace wincompat
{
namespace
{
uint32_t rgb(Word v)
{
    return uint32_t(((v & 255) << 16) | (v & 0xff00) | ((v >> 16) & 255));
}
int coord(Word v) { return std::clamp(int(signed32(v)), -4096, 4096); }
constexpr Word Stock = 0x500, Object = 0x600;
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
    if (name == "DeleteObject") {
        auto* obj = object(a);
        if (!obj || screen.pen == a || screen.brush == a) return call(1, 0);
        for (auto& item : contexts)
            if (item.used && (item.pen == a || item.brush == a)) return call(1, 0);
        obj->width = -1;
        return call(1, 1);
    }
    if (name == "GetSysColor") return call(1, a == 5 ? 0xffffff : a == 15 ? 0xf0f0f0 : 0);
    auto* dc = context(a);
    if (!dc) return false;
    if (name == "SelectObject") {
        Word handle = arg(1);
        auto* obj = object(handle);
        if (!obj && (handle < Stock || handle > Stock + 8)) return call(2, 0);
        Word& slot = (obj ? obj->brush : handle <= Stock + 5) ? dc->brush : dc->pen;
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
        d.fill = objectColor(arg(2));
    } else if (name == "TextOutA" || name == "TextOutW" || name == "DrawTextA" || name == "DrawTextW") {
        count = 5;
        d.kind = Drawing::Text;
        d.color = dc->textColor;
        if (dc->backgroundMode == 2) d.fill = dc->bgColor;
        bool draw = name[0] == 'D';
        int n = signed32(arg(draw ? 2 : 4));
        if (n < -1 || n > 4096) return call(5, 0);
        d.text = text(arg(draw ? 1 : 3), name.back() == 'W', n < 0 ? 4096 : unsigned(n), n >= 0);
        if (draw) {
            d.x = coord(read(arg(3), 4)); d.y = coord(read(arg(3) + 4, 4));
            d.x2 = coord(read(arg(3) + 8, 4)); d.y2 = coord(read(arg(3) + 12, 4));
            result = 20;
        }
    } else return false;
    if (!render(*dc, std::move(d))) result = 0;
    return true;
}
}
