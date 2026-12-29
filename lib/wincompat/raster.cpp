#include "raster.h"

namespace wincompat
{
namespace
{
unsigned swapRB(Word v)
{
    return ((v & 255) << 16) | (v & 0xff00) | ((v >> 16) & 255);
}

bool readInfo(Process& p, Word at, BitmapFormat& format)
{
    if (!at || !p.span(at, 40)) return false;
    unsigned size = p.read(at, 4), depth = p.read(at + 14, 2), used = p.read(at + 32, 4);
    if (size < 40 || size > 124 || used > 256) return false;
    if (!used && depth <= 8) used = 1u << depth;
    if (size == 40 && p.read(at + 16, 4) == 3) size += 12;
    size += used * 4;
    unsigned length;
    return format.parse(p.span(at, size), size, length);
}

Word loadBitmap(Process& p, bool wide, bool file, int w, int h)
{
    const Byte* data;
    size_t length;
    unsigned offset = 0;
    if (file) {
        auto key = fileKey(p.text(p.arg(1), wide, 513), p.currentDirectory);
        int i = p.findFile(key);
        if (i < 0) { p.lastError = 2; return 0; }
        auto& bytes = p.files[i].bytes;
        if (bytes.size() < 54 || bytes[0] != 'B' || bytes[1] != 'M') return 0;
        memcpy(&offset, bytes.data() + 10, 4);
        if (offset < 54 || offset > bytes.size()) return 0;
        offset -= 14;
        data = reinterpret_cast<const Byte*>(bytes.data() + 14);
        length = bytes.size() - 14;
    } else {
        auto r = p.resource(2, p.arg(1), wide);
        if (!r.address || !r.bytes) return 0;
        data = p.span(r.address, r.bytes);
        length = r.bytes;
    }
    BitmapFormat layout;
    unsigned size;
    if (!layout.parse(data, length, size)) return 0;
    if (!file) offset = size;
    if (offset < size || offset > length || layout.bytes() > length - offset) return 0;
    if (!w) w = layout.width;
    if (!h) h = layout.height;
    if (w == layout.width && h == layout.height) return p.newBitmap(layout, data + offset);
    BitmapFormat dest;
    if (h <= 0 || !dest.layout(w, -h, 32)) return 0;
    Word id = p.newBitmap(dest);
    if (auto* item = p.bitmap(id)) {
        Pixels from(const_cast<Byte*>(data + offset), layout);
        Pixels to(p.span(item->address, dest.bytes(), Process::Write), dest);
        blit(p, to, {0, 0, w, h}, from, {0, 0, from.width, from.height}, SrcCopy);
    }
    return id;
}

unsigned dibTransfer(Process& p, bool stretch)
{
    BitmapFormat f;
    constexpr unsigned slot = 10;
    auto* dc = p.context(p.arg(0));
    if (!dc || p.arg(slot + 1) || !readInfo(p, p.arg(slot), f)) return 0;
    auto coord = [&](unsigned i) { return std::clamp(int(signed32(p.arg(i))), -16384, 16384); };
    Region dst{coord(1), coord(2), coord(3), coord(4)};
    Region src{coord(5), coord(6), stretch ? coord(7) : dst.w, stretch ? coord(8) : dst.h};
    if (!stretch) {
        int start = coord(7), rows = coord(8);
        if (start < 0 || rows <= 0 || start >= f.height) return 0;
        rows = std::min(rows, f.height - start);
        if (!f.topDown) src.y = f.height - src.y - src.h;
        int top = f.topDown ? start : f.height - start - rows;
        int skip = std::max(0, top - src.y);
        src.y += skip - top;
        dst.y += skip;
        src.h = dst.h = std::min(rows - src.y, src.h - skip);
        f.height = rows;
    }
    Pixels from(p.span(p.arg(slot - 1), f.bytes()), f);
    unsigned op = stretch ? uint32_t(p.arg(12)) : SrcCopy;
    return blit(p, Pixels(p, dc), dst, from, src, op) ? unsigned(src.h) : 0;
}
}

bool Process::rasterCall(const string& name, Word& result, unsigned& count)
{
    auto call = [&](unsigned n, Word value) {
        count = n;
        result = value;
        return true;
    };
    Word a = arg(0);
    auto coord = [&](unsigned i) { return std::clamp(int(signed32(arg(i))), -16384, 16384); };
    auto* dc = context(a);
    if (name == "GetDeviceCaps") {
        if (!dc) return call(2, 0);
        switch (unsigned(arg(1))) {
        case 2: return call(2, 1);
        case 8: case 118: return call(2, 1024);
        case 10: case 117: return call(2, 768);
        case 12: return call(2, 32);
        case 14: return call(2, 1);
        case 24: return call(2, -Word(1));
        case 38: return call(2, 0x2a81);
        case 88: case 90: return call(2, 96);
        case 116: return call(2, 60);
        default: return call(2, 0);
        }
    }
    if (name == "CreateCompatibleDC") {
        if (a && !dc) return call(1, 0);
        for (unsigned i = 0; i < 32; ++i) if (!contexts[i].used) {
            auto& item = contexts[i];
            item = {};
            item.used = true;
            item.bitmap = DefaultBitmap;
            return call(1, MemoryDC + i);
        }
        return call(1, 0);
    }
    if (name == "DeleteDC") {
        if (!dc || dc == &screen) return call(1, 0);
        if (auto* b = bitmap(dc->bitmap); b && b->surface) return call(1, 0);
        *dc = {};
        return call(1, 1);
    }
    if (name == "CreateCompatibleBitmap" || name == "CreateBitmap") {
        BitmapFormat f;
        bool compatible = name == "CreateCompatibleBitmap";
        if (compatible) {
            int w = signed32(arg(1)), h = signed32(arg(2));
            return call(3, dc && h > 0 && f.layout(w, -h, 32) ? newBitmap(f) : 0);
        }
        if (arg(2) != 1 || !f.layout(signed32(a), signed32(arg(1)), signed32(arg(3)), 2)) return call(5, 0);
        return call(5, newBitmap(f, arg(4) ? span(arg(4), f.bytes()) : nullptr));
    }
    if (name == "CreateDIBSection" || name == "CreateDIBitmap") {
        bool section = name == "CreateDIBSection";
        BitmapFormat f;
        if (section && arg(3)) setPointer(arg(3), 0);
        if (section && (arg(2) || !arg(3) || arg(4) || arg(5))) return call(6, 0);
        if (!readInfo(*this, !section && arg(4) ? arg(4) : arg(1), f)) return call(6, 0);
        Byte* bytes = !section && (arg(2) & 4) ? span(arg(3), f.bytes()) : nullptr;
        Word handle = newBitmap(f, bytes, section);
        if (handle && section) setPointer(arg(3), bitmap(handle)->address);
        return call(6, handle);
    }
    if (name == "LoadBitmapA" || name == "LoadBitmapW") return call(2, loadBitmap(*this, name.back() == 'W', false, 0, 0));
    if (name == "LoadImageA" || name == "LoadImageW") {
        if (arg(2)) return call(6, 0);
        return call(6, loadBitmap(*this, name.back() == 'W', arg(5) & 16, signed32(arg(3)), signed32(arg(4))));
    }
    if (name == "GetObjectA" || name == "GetObjectW") {
        unsigned n = info.x64 ? 32 : 24;
        Word at = arg(2);
        auto* item = bitmap(a);
        if (!item) return call(3, 0);
        if (!at) return call(3, n);
        if (arg(1) < n) return call(3, 0);
        auto& f = item->format;
        write(at, 4, 0);
        write(at + 4, 4, f.width);
        write(at + 8, 4, f.height);
        write(at + 12, 4, f.stride);
        write(at + 16, 2, 1);
        write(at + 18, 2, f.depth);
        setPointer(at + (info.x64 ? 24 : 20), item->section ? item->address : 0);
        return call(3, n);
    }
    if (name == "DeleteObject" && a >= FirstBitmap) {
        auto* item = bitmap(a);
        if (!item || item->surface) return call(1, 0);
        for (auto& entry : contexts) if (entry.used && entry.bitmap == a) return call(1, 0);
        release(item->address);
        *item = {};
        return call(1, 1);
    }
    if (name == "SelectObject" && arg(1) >= DefaultBitmap) {
        Word handle = arg(1);
        if (!dc || dc == &screen || (handle != DefaultBitmap && !bitmap(handle))) return call(2, 0);
        if (auto* current = bitmap(dc->bitmap); current && current->surface) return call(2, 0);
        if (auto* next = bitmap(handle); next && next->surface) return call(2, 0);
        if (handle != DefaultBitmap) {
            for (auto& entry : contexts)
                if (&entry != dc && entry.used && entry.bitmap == handle) return call(2, 0);
        }
        Word old = dc->bitmap;
        dc->bitmap = handle;
        return call(2, old);
    }
    if (name == "GetCurrentObject") {
        unsigned kind = unsigned(arg(1));
        return call(2, !dc ? 0 : kind == 1 ? dc->pen : kind == 2 ? dc->brush : kind == 7 ? dc->bitmap : 0);
    }
    if (name == "GetDIBColorTable" || name == "SetDIBColorTable") {
        auto* b = dc ? bitmap(dc->bitmap) : nullptr;
        if (!b || arg(1) >= b->format.colors) return call(4, 0);
        unsigned first = arg(1), n = std::min(unsigned(arg(2)), b->format.colors - first);
        for (unsigned i = 0; i < n; ++i) {
            auto& c = b->format.palette[first + i];
            if (name[0] == 'S') c = uint32_t(read(arg(3) + i * 4, 4)) | 0xff000000;
            else write(arg(3) + i * 4, 4, c & 0xffffff);
        }
        return call(4, n);
    }
    if (name == "GetPixel" || name == "SetPixel" || name == "SetPixelV") {
        bool get = name[0] == 'G', flag = name.back() == 'V';
        Pixels out(*this, dc);
        int x = coord(1), y = coord(2);
        if (!out.inside(x, y)) return call(get ? 3 : 4, flag ? 0 : 0xffffffffu);
        if (!get) {
            out.put(x, y, 0xff000000 | swapRB(arg(3)));
            if (dc == &screen) changed();
        }
        return call(get ? 3 : 4, flag ? 1 : swapRB(out.read(x, y)));
    }
    if (name == "SetStretchBltMode") {
        if (!dc || !arg(1) || arg(1) > 4) return call(2, 0);
        unsigned was = dc->stretchMode;
        dc->stretchMode = unsigned(arg(1));
        return call(2, was);
    }
    if (name == "StretchDIBits" || name == "SetDIBitsToDevice")
        return call(name == "StretchDIBits" ? 13 : 12, dibTransfer(*this, name == "StretchDIBits"));
    if (name == "BitBlt" || name == "StretchBlt" || name == "TransparentBlt" || name == "PatBlt") {
        bool stretch = name == "StretchBlt" || name == "TransparentBlt";
        bool mask = name == "TransparentBlt", pattern = name == "PatBlt";
        unsigned n = pattern ? 6 : stretch ? 11 : 9;
        if (!dc) return call(n, 0);
        Region dst{coord(1), coord(2), coord(3), coord(4)};
        Region src;
        Pixels from;
        if (!pattern) {
            src = {coord(6), coord(7), stretch ? coord(8) : dst.w, stretch ? coord(9) : dst.h};
            from = Pixels(*this, context(arg(5)));
        }
        unsigned op = mask ? SrcCopy : uint32_t(arg(n - 1)) & 0x3fffffff;
        uint32_t key = mask ? 0xff000000 | swapRB(arg(10)) : 0;
        return call(n, blit(*this, Pixels(*this, dc), dst, from, src, op, objectColor(dc->brush), key, mask));
    }
    return false;
}
}
