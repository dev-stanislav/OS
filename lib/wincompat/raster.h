#pragma once
#include "engine.h"

namespace wincompat
{
// A short-lived view. Storage belongs to the emulated heap, the window,
// an input DIB, or a local copy used when the source overlaps the target.
struct Pixels {
    Byte* data = nullptr;
    int width = 0, height = 0, pitch = 0, depth = 32;
    int left = 0, top = 0, right = 4096, bottom = 4096;
    const BitmapFormat* format = nullptr;
    vector<Drawing>* labels = nullptr;

    Pixels() = default;
    Pixels(Process& process, DrawingContext* dc);
    Pixels(Byte* bytes, const BitmapFormat& layout, vector<Drawing>* text = nullptr);
    Byte* row(int y) const { return data + y * pitch; }
    bool inside(int x, int y) const
    {
        return data && x >= left && y >= top && x < std::min(right, width) && y < std::min(bottom, height);
    }
    uint32_t read(int x, int y) const;
    void put(int x, int y, uint32_t color);
    void fill(int x, int y, int end, uint32_t color);
    void clearLabels(int x, int y, int endX, int endY);
};

struct Region {
    int x = 0, y = 0, w = 0, h = 0;
};
constexpr unsigned SrcCopy = 0x00cc0020, PatCopy = 0x00f00021;
bool blit(Process& p, Pixels to, Region dst, Pixels from, Region src, unsigned op,
          uint32_t pattern = 0, uint32_t transparent = 0, bool mask = false);
}
