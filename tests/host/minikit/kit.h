// Shared by the tests of MiniKit's core.
#pragma once

#include <minikit/minikit.h>

#include <cmath>

#include "check.h"
#include "testing.h"
#include "window/private.h"

using namespace mk;
namespace ui = mk::testing;

// A leaf of a fixed size that records what happens to it.
class Probe : public View {
public:
    explicit Probe(Size s = {40, 20}, bool focus = false) : size(s) { focusable = focus; }
    Size size;
    std::string log;
    int measures = 0, paints = 0;
    std::function<void()> onDown, onUp, onKeyDown;
    bool takeKeys = false;
    Size measure(Size) override { measures++; return size; }
    void paint(Painter& p) override { paints++; p.fill(bounds(), 0xff336699u); }
    bool mouseDown(const MouseEvent&) override { log += "d"; if (onDown) onDown(); return true; }
    void mouseUp(const MouseEvent&) override { log += "u"; if (onUp) onUp(); }
    void mouseDrag(const MouseEvent&) override { log += "m"; }
    void mouseEnter() override { log += "e"; }
    void mouseLeave() override { log += "l"; }
    void focusChanged(bool on) override { log += on ? "F" : "f"; }
    bool keyDown(const KeyEvent&) override { log += "k"; if (onKeyDown) onKeyDown(); return takeKeys; }
};

inline Window* window(Size size, WindowStyle style = WindowStyle::Borderless)
{
    return Window::create({.title = "Test", .size = size, .minSize = {1, 1}, .style = style});
}
void picture(Window* w, const std::string& name);       // tests/out/minikit/<name>.png
std::string testRoot();                                 // a system made of the source tree
template <class T> T* find(View* v, const char* name) { return dynamic_cast<T*>(v->find(name)); }
