#include "engine.h"

namespace wincompat
{
namespace
{
// Both dialog formats store strings in UTF-16 and align each control to a
// four-byte boundary. Never cast the unaligned, variable-size template.
struct Template {
    Process& p;
    Word position, end;
    bool good = true;

    Word next(unsigned n)
    {
        if (!good || position > end || end - position < n) { good = false; return 0; }
        Word data = p.read(position, n);
        position += n;
        good = p.state != State::Error;
        return data;
    }

    unsigned u16() { return unsigned(next(2)); }
    unsigned u32() { return unsigned(next(4)); }
    int units(int scale) { return std::clamp(int(int16_t(u16())) * scale, -4096, 4096); }

    string label(unsigned& atom)
    {
        atom = 0;
        Word start = position;
        unsigned first = u16();
        if (first == 65535) { atom = u16(); return {}; }
        if (!first) return {};
        while (good && position - start <= 8192 && u16()) {}
        if (!good || position - start > 8194) { good = false; return {}; }
        return p.text(start, true, unsigned((position - start) / 2 - 1), true);
    }
};

string caption(const string& raw)
{
    string out;
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '&' && i + 1 < raw.size()) ++i;
        out += raw[i];
    }
    return out;
}
}

bool Process::createDialog(Word address, unsigned bytes)
{
    if (!address || bytes < 18 || address + bytes < address) return fail("Missing dialog template");
    Template t{*this, address, address + bytes};
    bool extended = t.u32() == 0xffff0001u;
    t.position = address;
    unsigned style;
    if (extended) {
        t.u32(); t.u32(); t.u32();
        style = t.u32();
    } else {
        style = t.u32();
        t.u32();
    }
    unsigned n = t.u16();
    if (n > MaxControls) return fail("Too many dialog controls");
    t.u16(); t.u16();
    // Approximate 8 x 16 font metrics in MiniKit logical pixels.
    unsigned width = t.u16() * 2, height = t.u16() * 2;
    if (!width || !height || width > 2048 || height > 1536) return fail("Invalid dialog size");
    unsigned atom;
    t.label(atom); // menu
    t.label(atom); // class
    uint32_t revision = window.revision, generation = window.generation;
    window = {};
    window.modal = true;
    window.generation = generation + 1;
    window.revision = revision;
    window.width = int(width);
    window.height = int(height);
    window.title = t.label(atom);
    if (style & 0x40) {
        t.u16();
        if (extended) { t.u16(); t.u16(); }
        t.label(atom);
    }
    focus = Main;
    for (unsigned i = 0; i < n && t.good; ++i) {
        t.position = (t.position + 3) & ~Word(3);
        Control item;
        if (extended) {
            t.u32(); t.u32();
            item.style = t.u32();
        } else {
            item.style = t.u32();
            t.u32();
        }
        item.x = t.units(2);
        item.y = t.units(2);
        item.w = std::max(1, t.units(2));
        item.h = std::max(1, t.units(2));
        item.id = extended ? t.u32() : t.u16();
        item.visible = item.style & 0x10000000;
        item.enabled = !(item.style & 0x08000000);
        unsigned type;
        string cls = lower(t.label(type));
        item.text = t.label(atom);
        if (type != 0x81 && cls != "edit" && !(item.style & 0x80)) item.text = caption(item.text);
        unsigned extra = t.u16();
        if (extra && !extended && extra < 2) return fail("Invalid dialog control data");
        if (extra) t.position += extended ? extra : extra - 2;
        if (!t.good || t.position > t.end) return fail("Truncated dialog control");
        if (focus == Main && item.visible && item.enabled && (item.style & 0x10000)) focus = First + i;
        if (!appendControl(std::move(item), type, cls)) return false;
    }
    if (!t.good) return fail("Truncated dialog template");
    if (focus >= First) window.initialFocus = int(focus - First);
    window.exists = window.visible = true;
    changed();
    return true;
}

bool Process::dialogCall(bool indirect, bool wide, Word& result)
{
    if (!modal.gate) {
        if (window.exists) return fail("A second top-level dialog is not supported");
        if ((arg(0) && arg(0) != mainHandle) || !arg(3)) {
            lastError = 87;
            result = trim(-Word(1));
            return true;
        }
        Resource data = indirect ? Resource{0, arg(1), 256 * 1024} : resource(5, arg(1), wide);
        if (!data.address) {
            lastError = 1814;
            result = trim(-Word(1));
            return true;
        }
        if (!createDialog(data.address, data.bytes)) return false;
        modal.gate = cpu.ip;
        modal.depth = callbacks.size();
        modal.proc = arg(3);
        modal.previous = 0x110;
        callback(modal.proc, {Main, 0x110, focus == Main ? 0 : focus, arg(4)});
        return true;
    }
    if (modal.gate != cpu.ip || modal.depth != callbacks.size())
        return fail("Nested resource dialogs are not supported");
    if (!modal.ending && !cpu.r[AX] && modal.previous == 0x10) {
        modal.previous = 0x111;
        callback(modal.proc, {Main, 0x111, 2, 0});
        return true;
    }
    if (modal.ending) {
        if (!modal.destroyed) {
            modal.destroyed = true;
            window.visible = false;
            timers.clear();
            queue.clear();
            changed();
            callback(modal.proc, {Main, 2}, false);
            return true;
        }
        result = modal.result;
        modal = {};
        window.exists = false;
        focus = Main;
        userData = 0;
        changed();
        return true;
    }
    if (queue.empty()) { state = State::Messages; return true; }
    Message next = queue.front();
    queue.erase(queue.begin());
    modal.previous = next.id;
    if (next.id == 275 && next.l) callback(next.l, {next.target, next.id, next.w, uint32_t(ticks)}, false);
    else callback(modal.proc, next);
    return true;
}
}
