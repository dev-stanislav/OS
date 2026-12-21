// The base of everything on screen.
//
// Views form a tree owned from the top: a parent owns its children through
// unique_ptr, and add<T>() returns a raw pointer that stays valid while the
// child is in the tree.  A view removed while an event is being delivered is
// destroyed after the event, so removing the sender in its own callback is safe.
// Everything runs on the main thread (see async.h).
#pragma once

#include <minikit/painter.h>

namespace mk {

class Menu;
class Window;

// How a parent places the view.  Change it before the view is shown or call
// relayout() afterwards.
struct Layout {
    float width = -1, height = -1;              // fixed size, -1 = natural
    float minWidth = 0, minHeight = 0;
    float maxWidth = 1e6f, maxHeight = 1e6f;
    float grow = 0;                             // share of free space in a stack
    float shrink = 0;                           // gives way when space is short
    Insets margin;
    Align align = Align::Stretch;               // across a stack; Start..End or fill
    bool alignSet = false;                      // false: the stack's default is used
};

class View {
public:
    View() = default;
    virtual ~View();
    View(const View&) = delete;
    View& operator=(const View&) = delete;

    // --- Tree ----------------------------------------------------------------
    template <class T, class... Args>
    T* add(Args&&... args)
    {
        auto child = std::make_unique<T>(std::forward<Args>(args)...);
        T* raw = child.get();
        addView(std::move(child));
        return raw;
    }
    virtual View* addView(std::unique_ptr<View> child, int index = -1);
    virtual std::unique_ptr<View> remove(View* child);  // keep or drop the result
    void removeFromParent();                            // deferred destruction
    virtual void removeAll();
    View* parent() const { return parent_; }
    Window* window() const;                             // null while detached
    const std::vector<std::unique_ptr<View>>& children() const { return children_; }

    // --- Geometry and layout -----------------------------------------------------
    Layout layout;
    Rect frame() const { return frame_; }               // in the parent
    Rect bounds() const { return {0, 0, frame_.w, frame_.h}; }
    Point toWindow(Point p) const;
    Point fromWindow(Point p) const;
    Rect frameInWindow() const;
    // Natural size when at most `available` can be used.  Override measure()
    // and arrange() for custom containers; use the wrappers to call them.
    // Results of measure() are cached until relayout(); margins are not included
    // (the container adds them).
    virtual Size measure(Size available);
    virtual void arrange();                             // place children in bounds()
    Size measured(Size available);                      // applies `layout` limits
    void setFrame(Rect frame);                          // rounded to whole pixels
    void relayout();                                    // sizes may have changed
    // Scrolls the containers around the view so that `r` can be seen.
    virtual void reveal(Rect r);

    // --- Painting --------------------------------------------------------------------
    virtual void paint(Painter& p) {}                   // before the children
    virtual void paintOver(Painter& p) {}               // after the children
    void invalidate();
    void invalidate(Rect r);
    bool visible() const { return visible_; }
    void setVisible(bool v);                            // hidden views take no space
    float opacity() const { return opacity_; }
    void setOpacity(float v);
    bool clips = false;                                 // clip children to bounds

    // --- Input.  Return true when handled; otherwise the parent is asked. ---------------
    bool enabled() const;                               // and all parents
    void setEnabled(bool v);
    virtual bool mouseDown(const MouseEvent& e) { return false; }   // captures until up
    virtual void mouseDrag(const MouseEvent& e) {}
    virtual void mouseUp(const MouseEvent& e) {}
    virtual void mouseMove(const MouseEvent& e) {}
    virtual void mouseEnter() {}
    virtual void mouseLeave() {}
    virtual bool scroll(const ScrollEvent& e) { return false; }
    virtual bool keyDown(const KeyEvent& e) { return false; }
    virtual void keyUp(const KeyEvent& e) {}
    // Right click or the menu key.  Default: shows contextMenu if set.
    virtual bool contextMenuAt(Point p);
    std::function<Menu()> contextMenu;
    virtual Cursor cursorAt(Point p) { return cursor; }
    Cursor cursor = Cursor::Arrow;
    virtual bool hitTest(Point p) const { return bounds().contains(p); }
    // True where the view wants the pointer although a child is below it (scroll
    // bars, dividers).
    virtual bool interceptsAt(Point p) const { return false; }
    bool hovered() const { return hovered_; }           // pointer inside, maybe over a child

    // --- Focus --------------------------------------------------------------------------------
    bool focusable = false;                             // Tab stops here
    void focus();
    bool clickFocus = true;                             // a handled click focuses it too
    bool focused() const;                               // key window and focused view
    bool focusRingVisible() const;                      // focused with the keyboard
    virtual void focusChanged(bool focused) { invalidate(); }

    // --- Drag and drop -----------------------------------------------------------------------------
    // Call from mouseDrag().  `done` gets the action the target performed.
    void startDrag(const DataBundle& data, const Image& image, Point hotSpot, int actions,
                   std::function<void(int action)> done = {});
    // Return the acceptable action for the position (DropNone = refuse).
    virtual int dragOver(const DragEvent& e) { return DropNone; }
    virtual void dragLeave() {}
    virtual int dropped(const DragEvent& e) { return DropNone; }    // action performed

    // --- Description ----------------------------------------------------------------------------------
    // Read by tests and assistive programs (see docs/TESTING.md, "uitree").
    std::string tooltip;
    std::string name;
    virtual std::string accessibleText() const { return name; }
    virtual const char* role() const { return ""; }     // "button"; "" = only holds others
    virtual std::string accessibleValue() const { return {}; }      // "on", "42"
    struct Part {                                       // drawn by the view itself: a row, a tab
        const char* role = "";
        std::string text;
        Rect rect;
        bool selected = false, enabled = true;
    };
    virtual std::vector<Part> accessibleParts() const { return {}; }    // visible ones
    View* find(const std::string& name);                // depth first

    virtual void attached() {}                          // now in a window
    virtual void detached() {}
    virtual void themeChanged();                        // default: relayout + invalidate

private:
    friend class Window;
    friend struct WindowPrivate;
    struct Measured { Size available{-1, -1}, size; };
    void attachTree();
    void detachTree();
    View* parent_ = nullptr;
    Window* window_ = nullptr;                          // root view only
    std::vector<std::unique_ptr<View>> children_;
    Rect frame_;
    float opacity_ = 1;
    bool visible_ = true, enabled_ = true, hovered_ = false, needsLayout_ = true;
    bool attached_ = false;
    uint8_t cached_ = 0, cacheNext_ = 0;
    Measured cache_[3];
};

// Draws with a function; for charts, previews and games.
class Canvas : public View {
public:
    explicit Canvas(std::function<void(Painter&, Rect bounds)> draw = {}) : onPaint(std::move(draw)) {}
    std::function<void(Painter&, Rect bounds)> onPaint;
    std::function<bool(const MouseEvent&)> onMouseDown;
    std::function<void(const MouseEvent&)> onMouseDrag, onMouseUp, onMouseMove;
    std::function<bool(const KeyEvent&)> onKey;
    std::function<bool(const ScrollEvent&)> onScroll;
    Size preferred{100, 100};
    Size measure(Size) override { return preferred; }
    void paint(Painter& p) override;
    bool mouseDown(const MouseEvent& e) override;
    void mouseDrag(const MouseEvent& e) override;
    void mouseUp(const MouseEvent& e) override;
    void mouseMove(const MouseEvent& e) override;
    bool keyDown(const KeyEvent& e) override;
    bool scroll(const ScrollEvent& e) override;
};

// --- Animation -------------------------------------------------------------------
enum class Easing { Linear, EaseOut, EaseInOut, Spring };
// Calls step(0..1) once per frame until `ms` passed, then done().  With reduced
// motion it jumps to the end.  Starting another one with the same non-null key
// replaces the running animation.  Stops silently when `owner` is destroyed.
void animate(View* owner, int ms, Easing easing, std::function<void(float)> step,
             std::function<void()> done = {}, const char* key = nullptr);

// Stops the animation with this key (no further step or done calls).
void stopAnimation(View* owner, const char* key);

// Lays out a detached tree at `size` (0 = natural) and draws it into an image of
// size * scale pixels.
Image renderView(View& root, Size size, float scale = 1, Color background = 0);

}  // namespace mk
