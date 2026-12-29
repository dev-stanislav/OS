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
}

bool Process::drawCall(const string& name, Word& result, unsigned& count)
{
    auto call = [&](unsigned n, Word value) {
        count = n;
        result = value;
        return true;
    };
    constexpr Word Stock = 0x500, Object = 0x600;
    auto object = [&](Word handle) -> FontObject* {
        if (handle < Object || handle - Object >= objects.size()) return nullptr;
        auto& obj = objects[size_t(handle - Object)];
        return obj.width >= 0 ? &obj : nullptr;
    };
    auto color = [&](Word handle) -> uint32_t {
        if (auto* obj = object(handle)) return obj->color;
        constexpr uint32_t colors[] = {0xffffffff, 0xffcccccc, 0xff888888, 0xff444444, 0xff000000,
                                       0, 0xffffffff, 0xff000000, 0};
        if (handle >= Stock && handle <= Stock + 8) return colors[handle - Stock];
        return window.background;
    };
    Word a = arg(0);
    if (name == "GetDC" || name == "GetWindowDC") return call(1, a == Main ? DC : 0);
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
        pointerX = pointerY = 0;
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
    if (name == "DeleteObject") {
        auto* obj = object(a);
        if (!obj || pen == a || brush == a) return call(1, 0);
        obj->width = -1;
        return call(1, 1);
    }
    if (name == "SelectObject") {
        Word handle = arg(1);
        auto* obj = object(handle);
        if (!obj && (handle < Stock || handle > Stock + 8)) return call(2, 0);
        Word& slot = (obj ? obj->brush : handle <= Stock + 5) ? brush : pen;
        Word old = slot;
        slot = handle;
        return call(2, old);
    }
    if (name == "SetTextColor" || name == "SetBkColor") {
        auto& current = name == "SetTextColor" ? textColor : bgColor;
        unsigned old = rgb(current);
        current = 0xff000000u | rgb(arg(1));
        return call(2, old);
    }
    if (name == "SetBkMode" || name == "SetTextAlign") {
        auto& slot = name == "SetBkMode" ? backgroundMode : align;
        unsigned old = slot;
        slot = unsigned(arg(1));
        return call(2, old);
    }
    if (name == "GetSysColor") return call(1, a == 5 ? 0xffffff : a == 15 ? 0xf0f0f0 : 0);
    if (name == "MoveToEx") {
        if (arg(3)) { write(arg(3), 4, pointerX); write(arg(3) + 4, 4, pointerY); }
        pointerX = coord(arg(1));
        pointerY = coord(arg(2));
        return call(4, 1);
    }
    if (a != DC) return false;
    if (window.drawing.size() >= MaxDraw) return fail("Drawing command limit reached");
    Drawing d;
    d.color = color(pen);
    if (auto* obj = object(pen)) d.thickness = obj->width;
    d.x = coord(arg(1));
    d.y = coord(arg(2));
    result = 1;
    if (name == "LineTo") {
        count = 3;
        d.kind = Drawing::Line;
        d.x2 = d.x; d.y2 = d.y;
        d.x = pointerX; d.y = pointerY;
        pointerX = d.x2; pointerY = d.y2;
    } else if (name == "Rectangle" || name == "Ellipse") {
        count = 5;
        d.kind = name == "Rectangle" ? Drawing::Box : Drawing::Ellipse;
        d.x2 = coord(arg(3)); d.y2 = coord(arg(4));
        d.fill = color(brush);
    } else if (name == "FillRect") {
        count = 3;
        d.kind = Drawing::Fill;
        d.x = coord(read(arg(1), 4)); d.y = coord(read(arg(1) + 4, 4));
        d.x2 = coord(read(arg(1) + 8, 4)); d.y2 = coord(read(arg(1) + 12, 4));
        d.fill = color(arg(2));
    } else if (name == "TextOutA" || name == "TextOutW" || name == "DrawTextA" || name == "DrawTextW") {
        count = 5;
        d.kind = Drawing::Text;
        d.color = textColor;
        if (backgroundMode == 2) d.fill = bgColor;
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
    window.drawing.push_back(std::move(d));
    changed();
    return true;
}
}
