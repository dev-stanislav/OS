// Overlay scroll bar of the views that scroll their own content (lists, text).
// The position is a double: a long text has more pixels than a float can count.
#pragma once

#include <minikit/view.h>

namespace mk {

class Scroller {
public:
    explicit Scroller(View* view, Axis axis = Axis::Vertical) : view_(view), axis_(axis) {}
    ~Scroller();
    // Set by the owner whenever it lays out: size of the content, and the part
    // of the view in which the content is seen.
    void setGeometry(double content, Rect area);
    double offset() const { return offset_; }
    double limit() const { return content_ > page() ? content_ - page() : 0; }
    double content() const { return content_; }
    float page() const { return axis_ == Axis::Vertical ? area_.h : area_.w; }
    bool scrollTo(double offset);                   // true when it moved; shows the bar
    void setOffset(double offset);                  // silently, clamped
    // Wheel events count in lines and scroll exactly as far as asked for.
    // False at the end: the parent may scroll.
    static constexpr float kWheelLine = 20;
    bool wheel(float lines) { return lines != 0 && limit() > 0 && scrollTo(offset_ + lines * kWheelLine); }
    void flash();

    void paint(Painter& p);
    bool contains(Point p) const;                   // the pointer would use the bar
    bool mouseDown(Point p);                        // starts dragging
    void drag(Point p);
    void mouseUp();
    void mouseMove(Point p);
    void mouseLeave();
    bool dragging() const { return dragging_; }
    std::function<void()> onScroll;                 // moved with the mouse

private:
    Rect track() const;
    Rect thumb() const;
    void invalidate();
    void fade();
    View* view_;
    Axis axis_;
    double offset_ = 0, content_ = 0;
    Rect area_;
    float alpha_ = 0, grab_ = 0;
    int timer_ = 0;
    bool dragging_ = false, hot_ = false;
};

}  // namespace mk
