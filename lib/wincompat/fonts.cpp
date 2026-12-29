#include "raster.h"

namespace wincompat
{
namespace
{
// Fixed virtual metrics keep the host and MiniOS interpreter independent
// of installed fonts. The frontend uses its own system typeface.
int width(const string& text, int size)
{
    unsigned units = 0;
    for (unsigned char c : text) {
        if ((c & 0xc0) == 0x80) continue;
        if (c == 'i' || c == 'l' || c == ' ' || c == '.' || c == ':') units += 31;
        else if (c == 'M' || c == 'W' || c == 'm' || c == 'w') units += 84;
        else units += 58;
    }
    return int((units * unsigned(size) + 50) / 100);
}
int coord(Word a) { return std::clamp(int(signed32(a)), -4096, 4096); }
}

bool Process::fontCall(const string& name, Word& result, unsigned& count)
{
    auto call = [&](unsigned n, Word v) { count = n; result = v; return true; };
    bool wide = name.back() == 'W';
    string_view fn(name);
    if (wide || name.back() == 'A') fn.remove_suffix(1);
    Word a = arg(0);
    if (fn == "CreateFont" || fn == "CreateFontIndirect") {
        bool indirect = fn == "CreateFontIndirect";
        int size = coord(indirect ? read(a, 4) : a);
        int weight = signed32(indirect ? read(a + 16, 4) : arg(4));
        FontObject obj;
        obj.size = size ? std::clamp(size < 0 ? -size : size, 6, 160) : 14;
        obj.bold = weight >= 600;
        size_t i = 0;
        while (i < objects.size() && objects[i].width >= 0) ++i;
        if (i >= 256) return call(indirect ? 1 : 14, 0);
        if (i == objects.size()) objects.push_back(obj);
        else objects[i] = obj;
        return call(indirect ? 1 : 14, 0x600 + i);
    }
    auto* dc = context(a);
    if (!dc) return false;
    auto font = [&](Word handle) -> FontObject* {
        if (handle < 0x600 || handle - 0x600 >= objects.size()) return nullptr;
        auto& object = objects[size_t(handle - 0x600)];
        return object.size && object.width >= 0 ? &object : nullptr;
    };
    if (fn == "SelectObject") {
        Word id = arg(1);
        if (!font(id) && (id < 0x50a || id > 0x511 || id == 0x50f)) return false;
        Word previous = dc->font;
        dc->font = id;
        return call(2, previous);
    }
    auto* face = font(dc->font);
    int size = face ? face->size : 14;
    if (fn == "GetTextMetrics") {
        Word at = arg(1);
        unsigned bytes = wide ? 60 : 56;
        auto* buf = span(at, bytes, Write);
        if (!buf) return call(2, 0);
        memset(buf, 0, bytes);
        write(at, 4, size);
        write(at + 4, 4, size - size / 5);
        write(at + 8, 4, size / 5);
        write(at + 20, 4, (size * 58 + 50) / 100);
        write(at + 24, 4, size);
        write(at + 28, 4, face && face->bold ? 700 : 400);
        write(at + 36, 4, 96);
        write(at + 40, 4, 96);
        for (unsigned i = 0; i < 4; ++i) {
            unsigned unit = wide ? 2 : 1;
            write(at + 44 + i * unit, unit, i == 1 ? 255 : i == 2 ? 63 : 32);
        }
        return call(2, 1);
    }
    if (fn == "GetTextExtentPoint32" || fn == "GetTextExtentPoint") {
        int n = signed32(arg(2));
        if (n < 0 || n > 4096) return call(4, 0);
        auto s = n ? text(arg(1), wide, unsigned(n), true) : string();
        write(arg(3), 4, width(s, size));
        write(arg(3) + 4, 4, size);
        return call(4, 1);
    }
    if (fn != "TextOut" && fn != "ExtTextOut" && fn != "DrawText") return false;
    bool draw = fn == "DrawText", ext = fn == "ExtTextOut";
    count = ext ? 8 : 5;
    unsigned flags = ext ? unsigned(arg(3)) : draw ? unsigned(arg(4)) : 0;
    if (ext && (flags & 2) && arg(4)) {
        Drawing rect;
        rect.kind = Drawing::Fill;
        rect.fill = dc->bgColor;
        rect.x = coord(read(arg(4), 4)); rect.y = coord(read(arg(4) + 4, 4));
        rect.x2 = coord(read(arg(4) + 8, 4)); rect.y2 = coord(read(arg(4) + 12, 4));
        render(*dc, std::move(rect));
    }
    int n = signed32(arg(draw ? 2 : ext ? 6 : 4));
    if (!n) return call(count, 1);
    if (n < -1 || n > 4096) return call(count, 0);
    Drawing d;
    d.kind = Drawing::Text;
    d.text = text(arg(draw ? 1 : ext ? 5 : 3), wide, n < 0 ? 4096 : unsigned(n), n >= 0);
    d.color = dc->textColor;
    if (dc->backgroundMode == 2) d.fill = dc->bgColor;
    d.fontSize = size;
    d.bold = face && face->bold;
    int extent = width(d.text, size);
    if (draw) {
        Word box = arg(3);
        d.x = coord(read(box, 4)); d.y = coord(read(box + 4, 4));
        d.x2 = coord(read(box + 8, 4)); d.y2 = coord(read(box + 12, 4));
        if (flags & 0x400) {
            write(box + 8, 4, d.x + extent);
            write(box + 12, 4, d.y + size);
            return call(count, size);
        }
        if (flags & 1) d.x += (d.x2 - d.x - extent) / 2;
        else if (flags & 2) d.x = d.x2 - extent;
        if (flags & 4) d.y += (d.y2 - d.y - size) / 2;
        else if (flags & 8) d.y = d.y2 - size;
        d.y2 = d.y + size + 2;
    } else {
        d.x = coord(arg(1)); d.y = coord(arg(2));
        if ((dc->align & 6) == 6) d.x -= extent / 2;
        else if (dc->align & 2) d.x -= extent;
        if ((dc->align & 24) == 24) d.y -= size - size / 5;
        else if (dc->align & 8) d.y -= size;
        d.y2 = d.y + (face ? size + 2 : 20);
    }
    if (d.y < dc->bottom && d.y2 > dc->top && d.x < dc->right && d.x + extent > dc->left)
        if (!render(*dc, std::move(d))) return call(count, 0);
    return call(count, draw ? size : 1);
}
}
