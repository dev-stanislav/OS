// What a window does for its tree of views: layout, painting, focus, input.
// Knows nothing about the window server.  Private to MiniKit.
#pragma once

#include <minikit/view.h>

#include "loop.h"

namespace mk {

// KEY_* of a character on a US keyboard, 0 = none.
int keyCodeOf(uint32_t base);

struct WindowPrivate {
    explicit WindowPrivate(Window* w) : window(w) {}
    virtual ~WindowPrivate();

    Window* window;
    std::unique_ptr<View> root;
    Size size;
    bool active = false;                    // has the keyboard

    // --- Frame ----------------------------------------------------------------
    bool layoutNeeded = true;
    gfx_region damage = {};                 // device pixels, clipped to the window
    void setRoot(std::unique_ptr<View> view);
    void setSize(Size s);
    void layout();
    void addDamage(Rect r);
    void damageAll();
    gfx_rect pixels() const;                // the window in device pixels
    void paint(gfx_surface* target, gfx_rect clip);
    static void paintTree(View* view, Painter& p);
    virtual void wake() {}                  // there is something to lay out or draw

    // --- Focus ------------------------------------------------------------------
    View* focus = nullptr;
    bool keyboardUsed = false;              // the last input came from the keyboard
    void setFocus(View* view);
    void setActive(bool on);
    void moveFocus(bool forward);
    bool moveFocus(int arrowKey);           // to the nearest view in that direction
    std::vector<View*> focusOrder() const;

    // --- Input, window coordinates -------------------------------------------------
    View* capture = nullptr;
    int captureButton = 0;
    std::vector<View*> hoverPath;           // outermost first
    Point pointer{-1, -1};
    bool pointerInside = false;
    Mods pointerMods;
    uint32_t pressSerial = 0;
    View* hit(Point p) const;
    void pointerMove(Point p, Mods mods);
    void pointerLeave();
    bool pointerDown(Point p, int button, int clicks, Mods mods, uint32_t serial);
    void pointerUp(Point p, int button, Mods mods);
    void cancelCapture();
    bool scroll(Point p, float dx, float dy, Mods mods);
    bool key(const KeyEvent& e);            // to the focused view and its parents
    void keyUp(const KeyEvent& e);
    bool contextMenuKey();
    void updateHover();
    Cursor cursorHere() const;
    virtual void hoverChanged() {}

    // --- Drops -----------------------------------------------------------------------
    View* dropView = nullptr;
    int dragOver(Point p, const DataBundle& data, int offered, Mods mods);
    void dragLeave();
    int drop(Point p, const DataBundle& data, int offered, Mods mods);

    // The subtree leaves the window: drop every pointer into it.
    virtual void forget(View* subtree);
    static bool inside(const View* view, const View* subtree);
};
WindowPrivate* hostOf(const Window* window);

}  // namespace mk
