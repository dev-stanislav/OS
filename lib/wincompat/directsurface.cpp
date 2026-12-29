#include "direct.h"

namespace wincompat::direct
{
unsigned Driver::describe(Word out, const BitmapFormat& f)
{
    if (!out) return badArgument;
    auto* bytes = p.span(out, 32, Process::Write);
    if (!bytes) return badArgument;
    memset(bytes, 0, 32);
    p.write(out, 4, 32);
    p.write(out + 4, 4, f.depth == 8 ? 0x60 : 0x40);
    p.write(out + 12, 4, f.depth);
    if (f.depth > 8) {
        p.write(out + 16, 4, f.depth > 16 ? 0xff0000 : f.rgb565 ? 0xf800 : 0x7c00);
        p.write(out + 20, 4, f.depth > 16 ? 0xff00 : f.rgb565 ? 0x7e0 : 0x3e0);
        p.write(out + 24, 4, f.depth > 16 ? 0xff : 31);
    }
    return 0;
}

unsigned Driver::report(Word out, const BitmapFormat& f, unsigned caps, Word addr, unsigned buffers)
{
    if (!out) return badArgument;
    unsigned size = p.read(out, 4);
    if (size != sizeOfDesc(false) && size != sizeOfDesc(true)) return badArgument;
    auto* bytes = p.span(out, size, Process::Write);
    if (!bytes) return badArgument;
    memset(bytes + 4, 0, size - 4);
    unsigned flags = 0x100f | (addr ? 0x800 : 0) | (buffers ? 0x20 : 0) | ((caps & primary) ? 0x40000 : 0);
    p.write(out + 4, 4, flags);
    p.write(out + 8, 4, f.height);
    p.write(out + 12, 4, f.width);
    p.write(out + 16, 4, f.stride);
    p.write(out + 20, 4, buffers);
    if (caps & primary) p.write(out + 24, 4, 60);
    p.setPointer(out + bitsAt(), addr);
    p.write(out + capsAt(), 4, caps);
    return describe(out + formatAt(), f);
}

unsigned Driver::create(Object& driver, Word def, Word dest)
{
    if (!def || !dest) return badArgument;
    p.setPointer(dest, 0);
    unsigned size = sizeOfDesc(driver.version >= 4);
    if (p.read(def, 4) != size || !p.span(def, size)) return badArgument;
    unsigned flags = p.read(def + 4, 4), caps = p.read(def + capsAt(), 4);
    if (!(flags & 1) || flags & 0x800) return badArgument;
    bool main = caps & primary;
    if (main && display.primary) return error(564);
    if (main && !display.window) return error(212);
    if (!main && (flags & 6) != 6) return badArgument;
    if (caps & (0x1000u | 0x20000u | 0x2000u)) return unsupported; // Textures, Z buffers, 3D targets.
    int w = main ? int(width()) : signed32(p.read(def + 12, 4));
    int h = main ? int(height()) : signed32(p.read(def + 8, 4));
    unsigned buffers = (flags & 0x20) ? p.read(def + 20, 4) : 0;
    if (buffers > 1 || (buffers && !main)) return unsupported;
    int bits = display.depth;
    bool rgb565 = bits == 16;
    if (flags & 0x1000) {
        Word fmt = def + formatAt();
        if (p.read(fmt, 4) != 32 || !(p.read(fmt + 4, 4) & 0x40)) return error(145);
        bits = signed32(p.read(fmt + 12, 4));
        rgb565 = bits == 16 && p.read(fmt + 20, 4) == 0x7e0;
        if (bits == 16 && (p.read(fmt + 16, 4) != (rgb565 ? 0xf800 : 0x7c00) || p.read(fmt + 24, 4) != 31 ||
                            (!rgb565 && p.read(fmt + 20, 4) != 0x3e0))) return error(145);
        if (bits >= 24 && (p.read(fmt + 16, 4) != 0xff0000 || p.read(fmt + 20, 4) != 0xff00 ||
                           p.read(fmt + 24, 4) != 0xff)) return error(145);
    }
    BitmapFormat f;
    if (bits < 8 || h < 1 || !f.layout(w, -h, bits)) return error(145);
    f.rgb565 = rgb565;
    auto allocate = [&](unsigned kind) -> Object* {
        auto* surface = make(Object::Surface, driver.version, driver.handle);
        if (!surface) return nullptr;
        surface->bitmap = p.newBitmap(f);
        if (!surface->bitmap) { drop(*surface); return nullptr; }
        p.bitmap(surface->bitmap)->surface = true;
        surface->flags = kind | ((kind & 0x4000) ? 0 : 0x800);
        return surface;
    };
    auto* s = allocate(caps | (buffers ? front | flip | complex : 0));
    if (!s) return noMemory;
    if (buffers) {
        auto* buffer = allocate((caps & ~primary) | back | flip | complex);
        if (!buffer) { drop(*s); return noMemory; }
        s->attached = buffer->handle;
    }
    if (flags & 0x10000) {
        s->keyed = true;
        s->low = p.read(def + formatAt() - 8, 4);
        s->high = p.read(def + formatAt() - 4, 4);
    }
    if (main) display.primary = s->handle;
    return output(s, dest);
}

Pixels Driver::pixels(Object& item)
{
    auto* b = p.bitmap(item.bitmap);
    if (!b || p.lengthOf(b->address) < b->format.bytes()) return {};
    return Pixels(p.heap.data + (b->address - p.heap.base), b->format, &b->labels);
}

void Driver::applyPalette(Object& item)
{
    auto* b = p.bitmap(item.bitmap);
    if (!b || b->format.depth != 8) return;
    auto* palette = find(item.palette);
    for (unsigned i = 0; i < 256; ++i) {
        unsigned v = palette ? palette->colors[i] : i * 0x010101;
        b->format.palette[i] = 0xff000000u | ((v & 255) << 16) | (v & 0xff00) | ((v >> 16) & 255);
    }
}

unsigned Driver::present(Object& item)
{
    ++item.serial;
    if (item.handle != display.primary) return 0;
    Pixels from = pixels(item);
    if (!from.data) return badObject;
    Region area{0, 0, from.width, from.height};
    if (!blit(p, Pixels(p, &p.screen), area, from, area, SrcCopy)) return badArgument;
    return 0;
}

bool Driver::rect(Word addr, int w, int h, Region& r, bool clip)
{
    if (!addr) { r = {0, 0, w, h}; return true; }
    int x = signed32(p.read(addr, 4)), y = signed32(p.read(addr + 4, 4));
    int x2 = signed32(p.read(addr + 8, 4)), y2 = signed32(p.read(addr + 12, 4));
    if (x < -8192 || y < -8192 || x2 > 8192 || y2 > 8192 || x >= x2 || y >= y2) return false;
    if (!clip && (x < 0 || y < 0 || x2 > w || y2 > h)) return false;
    r = {x, y, x2 - x, y2 - y};
    return true;
}

unsigned Driver::transfer(Object& item, bool fast)
{
    if (item.locked || item.dc) return busy;
    Pixels out = pixels(item);
    if (!out.data) return badObject;
    Region src, dst;
    unsigned flags = p.arg(fast ? 5 : 4);
    if (flags & ~(fast ? 0x31u : 0x09038600u)) return unsupported;
    Word fx = fast ? 0 : p.arg(5);
    if (!fast && (flags & 0x30400) && (!fx || p.read(fx, 4) != (p.info.x64 ? 128 : 100))) return badArgument;
    bool fill = !fast && (flags & 0x400);
    Object* source = fill ? nullptr : find(p.arg(fast ? 3 : 2));
    Pixels in;
    if (!fill) {
        if (!source || source->kind != Object::Surface) return badObject;
        if (source->locked || source->dc) return busy;
        in = pixels(*source);
        if (!in.data) return badObject;
        if (!rect(p.arg(fast ? 4 : 3), in.width, in.height, src, false)) return badRect;
    }
    if (fast) {
        dst = {signed32(p.arg(1)), signed32(p.arg(2)), src.w, src.h};
        if (dst.x < 0 || dst.y < 0 || dst.x > out.width - dst.w || dst.y > out.height - dst.h) return badRect;
    } else if (!rect(p.arg(1), out.width, out.height, dst, item.clipper != 0)) return badRect;
    int x0 = std::max(dst.x, 0), y0 = std::max(dst.y, 0);
    int x1 = std::min(dst.x + dst.w, out.width), y1 = std::min(dst.y + dst.h, out.height);
    if (x0 >= x1 || y0 >= y1) return 0;
    int bytes = out.depth / 8;
    if (fill) {
        unsigned value = p.read(fx + (p.info.x64 ? 104 : 80), 4);
        out.clearLabels(x0, y0, x1, y1);
        for (int y = y0; y < y1; ++y) {
            if (bytes == 1) memset(out.row(y) + x0, int(value & 255), x1 - x0);
            else if (bytes == 4) out.fill(x0, y, x1, value | 0xff000000);
            else for (int x = x0; x < x1; ++x) memcpy(out.row(y) + x * bytes, &value, bytes);
        }
        p.apiCost += unsigned((x1 - x0) * (y1 - y0)) / 64;
        return present(item);
    }
    bool keyed = flags & (fast ? 1 : 0x18000);
    unsigned low = source->low, high = source->high;
    if (!fast && (flags & 0x10000)) {
        Word at = fx + (p.info.x64 ? 120 : 92);
        low = p.read(at, 4);
        high = p.read(at + 4, 4);
    } else if (keyed && !source->keyed) return error(215);
    unsigned rop = (!fast && (flags & 0x20000)) ? unsigned(p.read(fx + 8, 4)) : SrcCopy;
    if (!keyed && (in.depth != 8 || out.depth != 8)) {
        if (!blit(p, out, dst, in, src, rop)) return unsupported;
        return present(item);
    }
    // Preserve color indices during palette animation. The color key also
    // refers to a native pixel value, before palette or RGB conversion.
    if (rop != SrcCopy || in.depth != out.depth) return unsupported;
    vector<Byte> scratch;
    if (in.data == out.data) {
        scratch.resize(size_t(in.pitch) * in.height);
        memcpy(scratch.data(), in.data, scratch.size());
        in.data = scratch.data();
    }
    if (!keyed) out.clearLabels(x0, y0, x1, y1);
    for (int y = y0; y < y1; ++y) {
        const Byte* row = in.row(src.y + (y - dst.y) * src.h / dst.h);
        if (!keyed && dst.w == src.w) {
            memcpy(out.row(y) + x0 * bytes, row + (src.x + x0 - dst.x) * bytes, (x1 - x0) * bytes);
            continue;
        }
        for (int x = x0; x < x1; ++x) {
            auto* at = row + (src.x + (x - dst.x) * src.w / dst.w) * bytes;
            unsigned v = 0;
            memcpy(&v, at, bytes);
            if (bytes == 4) v &= 0xffffff;
            if (!keyed || v < low || v > high) memcpy(out.row(y) + x * bytes, at, bytes);
        }
    }
    p.apiCost += unsigned((x1 - x0) * (y1 - y0)) / 64;
    return present(item);
}

unsigned Driver::surface(Object& item, unsigned op)
{
    auto* b = p.bitmap(item.bitmap);
    if (!b) return badObject;
    Word a = p.arg(1);
    auto& f = b->format;
    switch (op) {
    case 5: case 7: return transfer(item, op == 7);
    case 11: {
        auto* other = find(item.attached);
        if (!other || (a && other->handle != a)) return error(582);
        if (item.dc || item.locked || other->dc || other->locked) return busy;
        std::swap(item.bitmap, other->bitmap);
        applyPalette(item);
        applyPalette(*other);
        return present(item);
    }
    case 12: {
        if (!a || !p.arg(2)) return badArgument;
        auto* other = find(item.attached);
        unsigned required = p.read(a, 4);
        if (!other || (other->flags & required) != required) return error(255);
        return get(item.attached, p.arg(2), error(255));
    }
    case 13: case 18: return item.locked || item.dc ? busy : 0;
    case 14:
        if (!a) return badArgument;
        p.write(a, 4, item.flags);
        if (item.version >= 4) {
            p.write(a + 4, 4, 0);
            p.write(a + 8, 8, 0);
        }
        return 0;
    case 15: return get(item.clipper, a, error(568));
    case 16:
        if (a != 8 || !p.arg(2)) return badArgument;
        if (!item.keyed) return error(215);
        p.write(p.arg(2), 4, item.low);
        p.write(p.arg(2) + 4, 4, item.high);
        return 0;
    case 17:
        if (!a) return badArgument;
        p.setPointer(a, 0);
        if (item.dc) return error(620);
        if (item.locked) return busy;
        for (unsigned i = 0; i < 32; ++i) {
            auto& dc = p.contexts[i];
            if (dc.used) continue;
            dc = {};
            dc.used = true;
            dc.bitmap = item.bitmap;
            item.dc = Process::MemoryDC + i;
            p.setPointer(a, item.dc);
            return 0;
        }
        return noMemory;
    case 20: return get(item.palette, a, error(572));
    case 21: return describe(a, f);
    case 22: return report(a, f, item.flags, 0, item.attached != 0);
    case 23: return error(5);
    case 24: case 27: return 0; // No hardware surface can be lost.
    case 25: {
        if (item.dc || item.locked) return busy;
        if (p.arg(4)) return unsupported;
        Region r;
        if (!rect(a, f.width, f.height, r, false)) return badRect;
        if (p.lengthOf(b->address) < f.bytes()) return badObject;
        Word address = b->address + r.y * f.stride + r.x * (f.depth / 8);
        unsigned status = report(p.arg(2), f, item.flags, address, item.attached != 0);
        if (!status) item.locked = true;
        return status;
    }
    case 26: {
        if (!a || item.dc != a) return error(586);
        auto* dc = p.context(a);
        if (!dc) return error(586);
        *dc = {};
        item.dc = 0;
        return present(item);
    }
    case 28: return set(item.clipper, a, Object::Clipper);
    case 29:
        if ((a & ~Word(1)) != 8) return unsupported;
        item.keyed = p.arg(2) != 0;
        if (item.keyed) {
            item.low = p.read(p.arg(2), 4);
            item.high = p.read(p.arg(2) + 4, 4);
        }
        return 0;
    case 31:
        if (f.depth != 8) return error(589);
        if (auto status = set(item.palette, a, Object::Palette)) return status;
        applyPalette(item);
        return present(item);
    case 32:
        if (!item.locked) return error(584);
        item.locked = false;
        return present(item);
    case 36: return get(item.owner, a, badObject);
    case 43: if (!a) return badArgument; p.write(a, 4, item.serial); return 0;
    case 44: ++item.serial; return 0;
    default: return unsupported;
    }
}
}
