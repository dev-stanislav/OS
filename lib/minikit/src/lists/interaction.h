// What all collections do in the same way: selection with mouse and keyboard,
// type-to-select, scrolling, drag and drop, menus.  A view describes its
// geometry and forwards its events.
#pragma once

#include <minikit/window.h>

#include "../core/loop.h"
#include "scroller.h"

namespace mk {

struct CollectionInput {
    explicit CollectionInput(Collection* c) : c(c), bar(c)
    {
        bar.onScroll = [this] { scrolled(); };
    }
    ~CollectionInput();

    Collection* c;
    Scroller bar;
    bool rubberBand = false;                            // drag on the background selects
    std::function<bool(int)> selectable;                // null = all
    std::function<std::string(int)> title;              // default for searchText, drag picture
    std::function<Icon(int)> picture;                   // for the drag picture
    // The item reached with an arrow key, or -1.  Null = a list.
    std::function<int(int from, int key)> neighbour;
    std::function<int()> pageItems;                     // for Page Up/Down
    std::function<bool(int item, Rect band)> inBand;    // band in content coordinates

    bool ok(int index) const { return index >= 0 && index < c->itemCount() && (!selectable || selectable(index)); }
    int nearest(int index, int direction) const;        // the next selectable item
    bool selected(int index) const { return c->selected_.count(index) != 0; }
    int current() const { return c->current_; }
    int hot() const { return c->hot_; }
    int dropTarget() const { return c->dropTarget_; }
    void prune();                                       // after reload()
    void scrolled();                                    // offset changed: hover, editor, repaint

    bool mouseDown(const MouseEvent& e);
    void mouseDrag(const MouseEvent& e);
    void mouseUp(const MouseEvent& e);
    void mouseMove(const MouseEvent& e);
    void mouseLeave();
    bool scroll(const ScrollEvent& e);
    bool keyDown(const KeyEvent& e);
    bool contextMenuAt(Point p);
    int dragOver(const DragEvent& e);
    void dragLeave();
    int dropped(const DragEvent& e);

    Rect band() const;                                  // in the view, empty = none
    void paintOver(Painter& p);                         // rubber band, drop on the background
    // Fill of a row in its state; returns the colour for its text.
    Color paintRow(Painter& p, int index, Rect r, float radius, bool activeWithoutFocus = false);

private:
    void go(int index, const KeyEvent& e);
    bool type(const std::string& text);
    void startDragging(Point p);
    void updateBand();
    void setTimer(bool on);
    void autoScroll();

    int pressed_ = -1;                                  // item under the button
    bool collapse_ = false;                             // select only it when released
    bool banding_ = false;
    Point start_, last_;                                // start_ in content coordinates while banding
    std::set<int> bandBase_;
    std::string typed_;
    uint64_t typedAt_ = 0;
    int timer_ = 0;
    bool dropping_ = false;
};

}  // namespace mk
