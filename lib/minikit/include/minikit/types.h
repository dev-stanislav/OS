// Geometry, colours, input events and data transfer.
#pragma once

#include <gfx/gfx.h>
#include <minios/input.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace mk {

// All coordinates are logical units; the window scales them to pixels.
struct Point {
    float x = 0, y = 0;
};
struct Size {
    float w = 0, h = 0;
};
struct Insets {
    float left = 0, top = 0, right = 0, bottom = 0;
    Insets() = default;
    Insets(float all) : left(all), top(all), right(all), bottom(all) {}
    Insets(float horizontal, float vertical)
        : left(horizontal), top(vertical), right(horizontal), bottom(vertical) {}
    Insets(float l, float t, float r, float b) : left(l), top(t), right(r), bottom(b) {}
    float width() const { return left + right; }
    float height() const { return top + bottom; }
};
struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
    Point center() const { return {x + w / 2, y + h / 2}; }
    bool empty() const { return w <= 0 || h <= 0; }
    bool contains(Point p) const { return p.x >= x && p.y >= y && p.x < x + w && p.y < y + h; }
    bool intersects(Rect o) const { return x < o.right() && o.x < right() && y < o.bottom() && o.y < bottom(); }
    Rect inset(Insets i) const { return {x + i.left, y + i.top, w - i.width(), h - i.height()}; }
    Rect offset(float dx, float dy) const { return {x + dx, y + dy, w, h}; }
    // A rectangle of the given size centred in this one.
    Rect centered(Size s) const { return {x + (w - s.w) / 2, y + (h - s.h) / 2, s.w, s.h}; }
};

using Color = gfx_color;        // 0xAARRGGBB, not premultiplied

enum class Align { Start, Center, End, Stretch };
enum class Axis { Horizontal, Vertical };

// --- Events ------------------------------------------------------------------
struct Mods {
    bool shift = false, ctrl = false, alt = false, super = false;
    bool none() const { return !shift && !ctrl && !alt && !super; }
};
struct MouseEvent {
    Point pos;                  // in the receiving view
    Point windowPos;
    int button = 0;             // 1 left, 2 right, 3 middle, 4 back, 5 forward
    int clicks = 1;             // 2 = double click
    Mods mods;
    uint32_t serial = 0;
};
struct ScrollEvent {
    Point pos;
    float dx = 0, dy = 0;       // logical units; positive dy scrolls down
    Mods mods;
};
struct KeyEvent {
    int code = 0;               // KEY_*
    uint32_t base = 0;          // US-layout character for shortcuts ('s'), 0 if none
    std::string text;           // what the key types in the active layout
    bool repeat = false;
    Mods mods;
    // True for e.g. is(KEY_ENTER) without modifiers other than the given ones.
    bool is(int key, Mods m = {}) const
    {
        return code == key && mods.shift == m.shift && mods.ctrl == m.ctrl &&
               mods.alt == m.alt && mods.super == m.super;
    }
};

// "Ctrl+Shift+S", "F5", "Ctrl+,", "Delete", "Alt+Left"
struct Shortcut {
    int code = 0;
    uint32_t base = 0;
    Mods mods;
    Shortcut() = default;
    Shortcut(const char* text);
    explicit operator bool() const { return code != 0 || base != 0; }
    bool matches(const KeyEvent& e) const;
    std::string display() const;
};

// --- Clipboard and drag data ---------------------------------------------------
struct DataBundle {
    std::vector<std::pair<std::string, std::string>> items;     // mime, bytes
    bool has(const char* mime) const;
    const std::string* get(const char* mime) const;
    void set(const char* mime, std::string data);
    static DataBundle text(std::string s);
    static DataBundle files(const std::vector<std::string>& paths);     // text/uri-list + text
    std::vector<std::string> filePaths() const;                 // from text/uri-list
};
enum DropAction { DropNone = 0, DropCopy = 1, DropMove = 2, DropLink = 4 };
struct DragEvent {
    Point pos;
    const DataBundle* data = nullptr;   // formats are known on enter, contents on drop
    int offered = 0;                    // DropAction bits
    Mods mods;
};
enum class Cursor {
    Arrow, Text, Hand, Move, ResizeNS, ResizeEW, ResizeNESW, ResizeNWSE, Crosshair,
    NotAllowed, Wait, Grab, Grabbing, Hidden
};

}  // namespace mk
