#pragma once
#include "raster.h"

namespace wincompat::direct
{
using Object = DisplayObject;
constexpr unsigned badArgument = 0x80070057, unsupported = 0x80004001, noInterface = 0x80004002;
constexpr unsigned error(unsigned n) { return 0x88760000 + n; }
constexpr unsigned badObject = error(130), badRect = error(150), noMemory = error(380), busy = error(430);
constexpr unsigned primary = 0x200, flip = 16, back = 4, front = 32, complex = 8;

class Driver
{
public:
    explicit Driver(Process& p) : p(p), display(p.display) {}
    Object* find(Word handle);
    Object* make(Object::Kind kind, unsigned version, Word owner = 0);
    unsigned output(Object* item, Word dest);
    unsigned method(Object& item, unsigned index, unsigned& count);
    unsigned version(Word iid, Object::Kind kind);
    unsigned drop(Object& item);
    void restore();

private:
    Process& p;
    DisplayState& display;

    unsigned width() const { return display.width ? display.width : p.window.width; }
    unsigned height() const { return display.height ? display.height : p.window.height; }
    unsigned formatAt() const { return p.info.x64 ? 80 : 72; }
    unsigned capsAt() const { return formatAt() + 32; }
    unsigned bitsAt() const { return p.info.x64 ? 40 : 36; }
    unsigned sizeOfDesc(bool modern) const { return p.info.x64 ? (modern ? 136 : 120) : (modern ? 124 : 108); }
    unsigned report(Word out, const BitmapFormat& f, unsigned caps, Word addr = 0, unsigned buffers = 0);
    unsigned capabilities(Word out);
    unsigned describe(Word out, const BitmapFormat& f);
    bool rect(Word addr, int w, int h, Region& result, bool clip);
    unsigned device(Object& item, unsigned op);
    unsigned palette(Object& item, unsigned op);
    unsigned clipper(Object& item, unsigned op);
    unsigned surface(Object& item, unsigned op);
    unsigned create(Object& driver, Word def, Word dest);
    unsigned set(Word& slot, Word handle, Object::Kind kind);
    unsigned get(Word handle, Word dest, unsigned missing);
    void applyPalette(Object& item);
    unsigned present(Object& item);
    unsigned transfer(Object& item, bool fast);
    Pixels pixels(Object& item);
};
}
