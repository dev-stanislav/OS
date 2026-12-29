#include "raster.h"

namespace wincompat
{
namespace
{
unsigned u32(const Byte* p)
{
    unsigned v;
    memcpy(&v, p, 4);
    return v;
}
unsigned u16(const Byte* p) { return p[0] | (unsigned(p[1]) << 8); }
}

bool BitmapFormat::layout(int w, int h, int bits, int alignment)
{
    if (w < 1 || w > 4096 || !h || h < -4096 || h > 4096) return false;
    if (bits != 1 && bits != 4 && bits != 8 && bits != 16 && bits != 24 && bits != 32) return false;
    width = w;
    height = h < 0 ? -h : h;
    topDown = h < 0;
    depth = bits;
    stride = ((w * bits + 7) / 8 + alignment - 1) & -alignment;
    if (bytes() > 16 * MiB) return false;
    colors = depth <= 8 ? 1u << depth : 0;
    for (unsigned i = 0; i < colors; ++i) palette[i] = 0xff000000 | 0x10101 * (i * 255 / (colors - 1));
    return true;
}

bool BitmapFormat::parse(const Byte* header, size_t length, unsigned& infoBytes)
{
    if (!header || length < 40) return false;
    unsigned size = u32(header), encoding = u32(header + 16);
    if (size < 40 || size > 124 || size > length || u16(header + 12) != 1) return false;
    if (!layout(signed32(u32(header + 4)), signed32(u32(header + 8)), u16(header + 14))) return false;
    if (encoding == 3 && (depth == 16 || depth == 32)) {
        if (size == 40) size += 12;
        if (size < 52 || size > length) return false;
        unsigned r = u32(header + 40), g = u32(header + 44), b = u32(header + 48);
        rgb565 = depth == 16 && g == 0x7e0;
        if (depth == 16 && (b != 31 || (rgb565 ? r != 0xf800 : r != 0x7c00 || g != 0x3e0))) return false;
        if (depth == 32 && (r != 0xff0000 || g != 0xff00 || b != 0xff)) return false;
    } else if (encoding != 0) return false;
    unsigned used = u32(header + 32);
    if (used > 256 || (colors && used > colors)) return false;
    if (colors && used) colors = used;
    infoBytes = size + 4 * (used ? used : colors);
    if (infoBytes > length) return false;
    for (unsigned i = 0; i < colors; ++i) palette[i] = u32(header + size + i * 4) | 0xff000000;
    return true;
}

DrawingContext* Process::context(Word id)
{
    if (id == DC) return &screen;
    if (id < MemoryDC || id - MemoryDC >= 32) return nullptr;
    auto& item = contexts[id - MemoryDC];
    return item.used ? &item : nullptr;
}

Bitmap* Process::bitmap(Word id)
{
    if (id < FirstBitmap || id - FirstBitmap >= bitmaps.size()) return nullptr;
    auto& item = bitmaps[size_t(id - FirstBitmap)];
    return item.address ? &item : nullptr;
}

Word Process::newBitmap(const BitmapFormat& format, const Byte* bits, bool section)
{
    size_t i = 0;
    while (i < bitmaps.size() && bitmaps[i].address) ++i;
    if (i == 256 || !format.bytes()) return 0;
    Word address = reserve(format.bytes());
    if (!address) return 0;
    if (i == bitmaps.size()) bitmaps.emplace_back();
    auto& item = bitmaps[i];
    item.format = format;
    item.address = address;
    item.section = section;
    if (bits) memcpy(heap.data + (address - heap.base), bits, format.bytes());
    return FirstBitmap + i;
}

Pixels::Pixels(Byte* bytes, const BitmapFormat& f, vector<Drawing>* text)
    : data(bytes), width(f.width), height(f.height), pitch(f.stride), depth(f.depth), format(&f), labels(text)
{
    if (data && !f.topDown) {
        data += (height - 1) * pitch;
        pitch = -pitch;
    }
}

Pixels::Pixels(Process& p, DrawingContext* dc)
{
    if (!dc) return;
    auto clip = [&] {
        left = std::max(0, dc->left); top = std::max(0, dc->top);
        right = std::min(width, dc->right); bottom = std::min(height, dc->bottom);
    };
    if (dc != &p.screen) {
        auto* item = p.bitmap(dc->bitmap);
        if (item && p.lengthOf(item->address) >= item->format.bytes())
            *this = Pixels(p.heap.data + (item->address - p.heap.base), item->format, &item->labels);
        clip();
        return;
    }
    auto& win = p.window;
    width = win.width;
    height = win.height;
    pitch = width * 4;
    if (win.pixels.size() != size_t(width * height)) {
        win.pixels.assign(size_t(width * height), win.background);
        auto previous = std::move(win.drawing);
        win.drawing.clear();
        for (auto& d : previous) p.render(*dc, std::move(d));
    }
    data = reinterpret_cast<Byte*>(win.pixels.data());
    labels = &win.drawing;
    clip();
}

uint32_t Pixels::read(int x, int y) const
{
    const Byte* p = row(y);
    if (depth == 32) return u32(p + x * 4) | 0xff000000;
    if (depth == 24) {
        p += x * 3;
        return 0xff000000u | unsigned(p[2]) << 16 | u16(p);
    }
    if (depth == 16) {
        unsigned v = u16(p + x * 2), green = format->rgb565 ? 63 : 31;
        unsigned r = (v >> (format->rgb565 ? 11 : 10)) & 31;
        return 0xff000000u | ((r * 255 / 31) << 16) | ((((v >> 5) & green) * 255 / green) << 8) | ((v & 31) * 255 / 31);
    }
    unsigned bit = x * depth;
    unsigned i = (p[bit / 8] >> (8 - depth - bit % 8)) & ((1u << depth) - 1);
    return i < format->colors ? format->palette[i] : 0xff000000;
}

void Pixels::put(int x, int y, uint32_t c)
{
    Byte* p = row(y);
    if (depth == 32) {
        c |= 0xff000000;
        memcpy(p + x * 4, &c, 4);
    } else if (depth == 24) {
        memcpy(p + x * 3, &c, 3);
    } else if (depth == 16) {
        unsigned rgb = format->rgb565 ? ((c >> 8) & 0xf800) | ((c >> 5) & 0x7e0) : ((c >> 9) & 0x7c00) | ((c >> 6) & 0x3e0);
        rgb |= (c >> 3) & 31;
        memcpy(p + x * 2, &rgb, 2);
    } else {
        unsigned best = 0, score = ~0u;
        for (unsigned i = 0; i < format->colors; ++i) {
            unsigned v = format->palette[i];
            int r = int((v >> 16) & 255) - int((c >> 16) & 255);
            int g = int((v >> 8) & 255) - int((c >> 8) & 255);
            int b = int(v & 255) - int(c & 255);
            unsigned d = r * r + g * g + b * b;
            if (d < score) { score = d; best = i; }
            if (!d) break;
        }
        unsigned bit = x * depth, shift = 8 - depth - bit % 8;
        p[bit / 8] = Byte((p[bit / 8] & ~(((1u << depth) - 1) << shift)) | (best << shift));
    }
}

void Pixels::fill(int x, int y, int end, uint32_t color)
{
    if (!color || y < top || y >= bottom || y >= height) return;
    x = std::max(x, left);
    end = std::min(end, std::min(width, right));
    if (x >= end) return;
    if (depth == 32 && !(reinterpret_cast<uintptr_t>(row(y)) & 3)) {
        auto* out = reinterpret_cast<uint32_t*>(row(y));
        std::fill(out + x, out + end, color | 0xff000000);
    } else if (depth == 8) {
        put(x, y, color);
        memset(row(y) + x, row(y)[x], end - x);
    } else {
        for (; x < end; ++x) put(x, y, color);
    }
}

void Pixels::clearLabels(int x, int y, int endX, int endY)
{
    if (!labels || labels->empty()) return;
    for (size_t i = labels->size(); i; --i) {
        auto& d = (*labels)[i - 1];
        if (d.x >= x && d.x < endX && d.y >= y && d.y < endY) labels->erase(labels->begin() + i - 1);
    }
}
}
