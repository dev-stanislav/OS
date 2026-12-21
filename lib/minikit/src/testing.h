// Driving windows without a window server, for unit tests of MiniKit and its
// controls.  Not part of the public interface: add -Ilib/minikit/src.
//
//     mk::testing::begin();                        // manual clock, plain theme
//     auto* w = mk::Window::create({.title = "T", .size = {300, 200}});
//     auto* b = w->setContent<mk::Button>("OK", [&] { clicked = true; });
//     w->show();
//     mk::testing::click(b);
//     mk::testing::savePng(w->snapshot(), "ok.png");
#pragma once

#include <minikit/window.h>

namespace mk::testing {

struct Settings {
    bool dark = false, highContrast = false, reduceMotion = false;
    float textScale = 1, scale = 1;
    const char* accent = "tide";
};
// Starts from nothing: closes all windows, sets theme, scale and clock.
void begin(const Settings& settings = {});

// Lets virtual time pass in steps of 10 ms: timers, animations, posted
// functions, layout.  0 = only what is due now.
void advance(int ms);

// Synthetic input goes through the same code as events of the server.
void moveTo(Window* w, Point p);                    // window coordinates
void press(Window* w, Point p, int button = 1, int clicks = 1, Mods mods = {});
void release(Window* w, Point p, int button = 1, Mods mods = {});
void click(Window* w, Point p, int button = 1, int clicks = 1, Mods mods = {});
void click(View* v, int button = 1, int clicks = 1, Mods mods = {});    // its centre
void drag(Window* w, Point from, Point to, Mods mods = {});             // several steps
void wheel(Window* w, Point p, float dy, float dx = 0, Mods mods = {}); // lines
// "Tab", "Ctrl+S", "Enter", "a": to the window that has the keyboard.
void key(const char* shortcut);
void type(const char* text);

int dropOn(Window* w, Point p, const DataBundle& data, int offered = DropCopy | DropMove, Mods mods = {});

// The open popup windows (menus, popovers, tool tips), oldest first.
std::vector<Window*> popups();
Window* keyWindow();
// Damage in device pixels since the last snapshot() or clearDamage().
int damagedPixels(Window* w);
void clearDamage(Window* w);

bool savePng(const Image& image, const std::string& path);
uint32_t pixelAt(const Image& image, int x, int y);

}  // namespace mk::testing
