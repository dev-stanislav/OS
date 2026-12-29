// Software DirectDraw for a single virtual display. Only guest addresses
// enter the program's COM tables. All calls are interpreted by Process::api.
#include "direct.h"

namespace wincompat::direct
{
namespace
{
struct Interface {
    Object::Kind kind;
    unsigned version;
    Word low, high;
};
// IID values from ddraw.h, grouped as two little-endian words.
constexpr Interface interfaces[] = {
    {Object::Device, 1, 0x11cea7336c14db80ull, 0x60e50baf200021a5ull},
    {Object::Device, 2, 0x11cf2b43b3a6f3e0ull, 0x5633b900aa00dea2ull},
    {Object::Device, 4, 0x11d139bd9c59509aull, 0xc530d94fc0004a8cull},
    {Object::Device, 7, 0x11d23b9c15e65ec0ull, 0x5bea979760002fb9ull},
    {Object::Surface, 1, 0x11cea7336c14db81ull, 0x60e50baf200021a5ull},
    {Object::Surface, 2, 0x11cf6eec57805885ull, 0x270ec10323a84194ull},
    {Object::Surface, 4, 0x11d0ad350b2b8630ull, 0x5bea97976000a68eull},
    {Object::Surface, 7, 0x11d23b9b06675a80ull, 0x5bea979760002fb9ull},
    {Object::Palette, 1, 0x11cea7336c14db84ull, 0x60e50baf200021a5ull},
    {Object::Clipper, 1, 0x11cea7336c14db85ull, 0x60e50baf200021a5ull},
};

// Argument counts include the interface pointer. The x86 ABI callee pops them.
constexpr Byte deviceArgs[] = {3, 1, 1, 1, 4, 5, 4, 3, 5, 5, 1, 3, 2, 3, 2, 2, 2, 2, 2, 1, 3, 6, 3, 4, 3, 1, 1, 3, 4, 3};
constexpr Byte surfaceArgs[] = {
    3, 1, 1, 2, 2, 6, 4, 6, 3, 3, 4, 3, 3, 2, 2, 2, 3, 2, 2, 3, 2, 2, 2, 3, 1,
    5, 2, 1, 2, 3, 3, 2, 2, 6, 2, 3, 2, 2, 2, 3, 5, 4, 2, 2, 1, 2, 2, 2, 2
};
constexpr Byte paletteArgs[] = {3, 1, 1, 2, 5, 4, 5};
constexpr Byte clipperArgs[] = {3, 1, 1, 4, 2, 3, 2, 3, 3};
static_assert(sizeof surfaceArgs == DisplayMethods);
constexpr unsigned maxObjects = 96;
}

unsigned Driver::version(Word iid, Object::Kind kind)
{
    if (!iid) return 0;
    Word low = p.read(iid, 8), high = p.read(iid + 8, 8);
    if (!low && high == 0x46000000000000c0ull) return 100; // IUnknown
    for (auto& id : interfaces)
        if (id.kind == kind && id.low == low && id.high == high) return id.version;
    return 0;
}

Object* Driver::find(Word handle)
{
    if (handle)
        for (auto& item : display.objects) if (item.refs && item.handle == handle) return &item;
    return nullptr;
}

Object* Driver::make(Object::Kind kind, unsigned version, Word owner)
{
    if (!display.table) {
        display.table = p.reserve(DisplayMethods * p.ptr());
        if (!display.table) return nullptr;
        for (unsigned i = 0; i < DisplayMethods; ++i)
            p.setPointer(display.table + i * p.ptr(), p.gate + (MaxImports + i) * 16);
        display.objects.reserve(maxObjects);
    }
    size_t index = 0;
    while (index < display.objects.size() && display.objects[index].refs) ++index;
    if (index >= maxObjects) return nullptr;
    Word addr = p.reserve(p.ptr());
    if (!addr) return nullptr;
    p.setPointer(addr, display.table);
    if (index == display.objects.size()) display.objects.emplace_back();
    auto& item = display.objects[index];
    item.kind = kind;
    item.version = version;
    item.refs = 1;
    item.handle = addr;
    item.owner = owner;
    if (auto* parent = find(owner)) ++parent->refs;
    return &item;
}

unsigned Driver::drop(Object& item)
{
    if (--item.refs) return item.refs;
    if (item.dc) if (auto* dc = p.context(item.dc)) *dc = {};
    if (auto* b = p.bitmap(item.bitmap)) {
        p.release(b->address);
        *b = {};
    }
    if (display.primary == item.handle) display.primary = 0;
    for (auto handle : {item.attached, item.palette, item.clipper, item.owner})
        if (auto* other = find(handle)) drop(*other);
    p.release(item.handle);
    bool device = item.kind == Object::Device;
    item = {};
    if (device) {
        bool another = false;
        for (auto& d : display.objects) if (d.refs && d.kind == Object::Device) another = true;
        if (!another) { restore(); display.fullscreen = false; display.window = 0; }
    }
    return 0;
}

unsigned Driver::output(Object* item, Word dest)
{
    if (!dest) {
        if (item) drop(*item);
        return badArgument;
    }
    p.setPointer(dest, item ? item->handle : 0);
    return item ? 0 : noMemory;
}

unsigned Driver::get(Word handle, Word dest, unsigned missing)
{
    if (!dest) return badArgument;
    auto* value = find(handle);
    if (!value) { p.setPointer(dest, 0); return missing; }
    ++value->refs;
    return output(value, dest);
}

unsigned Driver::set(Word& slot, Word handle, Object::Kind kind)
{
    auto* incoming = find(handle);
    if (handle && (!incoming || incoming->kind != kind)) return badObject;
    if (incoming) ++incoming->refs;
    if (auto* prev = find(slot)) drop(*prev);
    slot = handle;
    return 0;
}

unsigned Driver::method(Object& item, unsigned op, unsigned& count)
{
    unsigned n = 0;
    if (item.kind == Object::Device && op < sizeof deviceArgs)
        n = op == 21 && item.version == 1 ? 4 : deviceArgs[op];
    else if (item.kind == Object::Surface && op < sizeof surfaceArgs) n = surfaceArgs[op];
    else if (item.kind == Object::Palette && op < sizeof paletteArgs) n = paletteArgs[op];
    else if (item.kind == Object::Clipper && op < sizeof clipperArgs) n = clipperArgs[op];
    if (!n) { p.fail("Unknown DirectDraw interface method"); return unsupported; }
    count = n;
    if (op == 0) {
        Word out = p.arg(2);
        if (!out) return badArgument;
        unsigned v = version(p.arg(1), item.kind);
        p.setPointer(out, 0);
        if (!v) return noInterface;
        if (v == 100 || v == item.version) return get(item.handle, out, noInterface);
        if (item.kind == Object::Device) return output(make(Object::Device, v), out);
        return noInterface;
    }
    if (op == 1) return ++item.refs;
    if (op == 2) return drop(item);
    if (item.kind == Object::Device) return device(item, op);
    if (item.kind == Object::Surface) return surface(item, op);
    if (item.kind == Object::Palette) return palette(item, op);
    return clipper(item, op);
}

void Driver::restore()
{
    if (display.previousW && display.previousH && p.window.exists) {
        p.window.width = display.previousW;
        p.window.height = display.previousH;
        p.window.pixels.clear();
        ++p.window.generation;
        p.changed();
    }
    display.previousW = display.previousH = 0;
    display.width = display.height = 0;
    display.depth = 32;
}

unsigned Driver::capabilities(Word out)
{
    if (!out) return 0;
    unsigned n = p.read(out, 4);
    if (n < 68 || n > 380) return badArgument;
    auto* bytes = p.span(out, n, Process::Write);
    if (!bytes) return badArgument;
    memset(bytes + 4, 0, n - 4);
    // Software blits, stretching, filling, indexed palettes, source color keys.
    p.write(out + 4, 4, 0x84408240u);
    p.write(out + 12, 4, 0x200);
    p.write(out + 24, 4, 0x44);
    p.write(out + 60, 4, HeapBytes);
    p.write(out + 64, 4, HeapBytes - p.usedHeap);
    if (n >= 368) p.write(out + 364, 4, 0xa7c);
    return 0;
}

unsigned Driver::device(Object& obj, unsigned op)
{
    Word a = p.arg(1);
    switch (op) {
    case 4:
        if (a || p.arg(3)) return badArgument;
        return output(make(Object::Clipper, 1, obj.handle), p.arg(2));
    case 5: {
        if (!(a & 4) || !p.arg(2) || p.arg(4)) return badArgument;
        auto* entries = p.span(p.arg(2), 256 * 4);
        if (!entries) return badArgument;
        auto* table = make(Object::Palette, 1, obj.handle);
        if (table) {
            table->flags = unsigned(a);
            table->colors.resize(256);
            memcpy(table->colors.data(), entries, 1024);
        }
        return output(table, p.arg(3));
    }
    case 6:
        if (p.arg(3)) return badArgument;
        return create(obj, a, p.arg(2));
    case 10:
        if (auto* s = find(display.primary)) return present(*s);
        return error(255);
    case 11:
        if (!a && !p.arg(2)) return badArgument;
        if (auto status = capabilities(a)) return status;
        return capabilities(p.arg(2));
    case 12: {
        BitmapFormat format;
        if (!format.layout(width(), -int(height()), display.depth)) return error(120);
        format.rgb565 = display.depth == 16;
        return report(a, format, primary);
    }
    case 13: if (!a) return badArgument; p.write(a, 4, 0); return 0;
    case 14: return get(display.primary, a, error(255));
    case 15: case 16: case 17: {
        if (!a) return badArgument;
        unsigned phase = unsigned((p.ticks * 60) % 1000);
        p.write(a, 4, op == 15 ? 60 : op == 16 ? height() * phase / 1000 : unsigned(phase >= 950));
        return 0;
    }
    case 18: return error(5);
    case 19: restore(); return 0;
    case 20: {
        unsigned level = unsigned(p.arg(2));
        if ((!a && !(level & 8)) || (a && a != Process::Main)) return badArgument;
        if (!(level & 8) && (level & 17) != 17) return badArgument;
        if (level & 8) restore();
        display.window = a ? a : Process::Main;
        display.fullscreen = !(level & 8);
        return 0;
    }
    case 21: {
        int w = signed32(a), h = signed32(p.arg(2)), depth = signed32(p.arg(3));
        if (!display.fullscreen) return error(225);
        if (w < 64 || w > 2048 || h < 48 || h > 1536 ||
            (depth != 8 && depth != 16 && depth != 24 && depth != 32)) return error(120);
        if (!display.previousW) {
            display.previousW = p.window.width;
            display.previousH = p.window.height;
        }
        display.width = p.window.width = w;
        display.height = p.window.height = h;
        display.depth = depth;
        p.window.pixels.clear();
        p.window.drawing.clear();
        ++p.window.generation;
        p.post({Process::Main, 5, 0, Word(w) | (Word(h) << 16)});
        p.changed();
        return 0;
    }
    case 22:
        if (a != 1 && a != 4) return unsupported;
        p.wake = p.ticks + (1000 - (p.ticks * 60) % 1000 + 59) / 60;
        if (p.state == State::Running) p.state = State::Sleeping;
        return 0;
    case 23:
        if (!p.arg(2) && !p.arg(3)) return badArgument;
        if (p.arg(2)) p.write(p.arg(2), 4, HeapBytes);
        if (p.arg(3)) p.write(p.arg(3), 4, HeapBytes - p.usedHeap);
        return 0;
    case 24:
        for (auto& s : display.objects)
            if (s.refs && s.kind == Object::Surface && a && s.dc == a) return get(s.handle, p.arg(2), error(255));
        return error(255);
    case 25: return 0; // System-memory surfaces stay resident.
    case 26: return p.active || !display.fullscreen ? 0 : error(225);
    default: return unsupported;
    }
}

unsigned Driver::palette(Object& item, unsigned op)
{
    Word a = p.arg(1);
    if (op == 3) {
        if (!a) return badArgument;
        p.write(a, 4, item.flags);
        return 0;
    }
    if (op == 5) return error(5);
    if (op != 4 && op != 6) return unsupported;
    unsigned start = unsigned(p.arg(2)), n = unsigned(p.arg(3));
    if (a || start >= 256 || n > 256 - start || !n || !p.arg(4)) return badArgument;
    Byte* bytes = p.span(p.arg(4), n * 4, op == 4 ? Process::Write : Process::Read);
    if (!bytes) return badArgument;
    if (op == 4) memcpy(bytes, item.colors.data() + start, n * 4);
    else {
        memcpy(item.colors.data() + start, bytes, n * 4);
        for (auto& s : display.objects) if (s.refs && s.palette == item.handle) applyPalette(s);
        auto* s = find(display.primary);
        if (s && s->palette == item.handle && !s->locked && !s->dc) return present(*s);
    }
    return 0;
}

unsigned Driver::clipper(Object& item, unsigned op)
{
    if (op == 8) {
        if (p.arg(1) || p.arg(2) != Process::Main) return badArgument;
        item.window = p.arg(2);
        return 0;
    }
    if (op == 4 && p.arg(1)) { p.setPointer(p.arg(1), item.window); return 0; }
    if (op == 5) return error(5);
    if (op == 6 && p.arg(1)) { p.write(p.arg(1), 4, 0); return 0; }
    return unsupported;
}
}

namespace wincompat
{
bool Process::displayCall(const string& name, Word& result, unsigned& count)
{
    direct::Driver driver(*this);
    bool extended = name == "DirectDrawCreateEx";
    bool clipper = name == "DirectDrawCreateClipper";
    if (!extended && !clipper && name != "DirectDrawCreate") return false;
    count = extended ? 4 : 3;
    unsigned v = extended ? driver.version(arg(2), DisplayObject::Device) : 1;
    Word dest = arg(1);
    if (dest) setPointer(dest, 0);
    if (!dest || arg(count - 1) || (clipper && arg(0))) result = direct::badArgument;
    else if (extended && v != 7) result = direct::noInterface;
    else if (arg(0) && arg(0) != 2) result = direct::unsupported; // Default or emulation-only device.
    else result = driver.output(driver.make(clipper ? DisplayObject::Clipper : DisplayObject::Device, v), dest);
    return true;
}

bool Process::displayMethod(unsigned op, Word& result, unsigned& count)
{
    direct::Driver driver(*this);
    auto* item = driver.find(arg(0));
    if (!item) return fail("Invalid DirectDraw object");
    result = driver.method(*item, op, count);
    return true;
}
}
