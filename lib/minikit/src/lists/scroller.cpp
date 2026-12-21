#include "scroller.h"

#include <minikit/window.h>

#include <cmath>

namespace mk {

namespace {
constexpr float kLane = 12;             // where the pointer reaches the bar
constexpr float kThin = 6, kWide = 8;   // thumb at rest and under the pointer
constexpr float kMinThumb = 28;
}  // namespace

Scroller::~Scroller()
{
    if (timer_) stopTimer(timer_);
}
void Scroller::setGeometry(double content, Rect area)
{
    content_ = content;
    area_ = area;
    offset_ = std::clamp(offset_, 0.0, limit());
}
void Scroller::setOffset(double offset) { offset_ = std::clamp(offset, 0.0, limit()); }
bool Scroller::scrollTo(double offset)
{
    double old = offset_;
    setOffset(offset);
    if (offset_ == old) return false;
    flash();
    return true;
}

Rect Scroller::track() const
{
    return axis_ == Axis::Vertical ? Rect{area_.right() - kLane, area_.y, kLane, area_.h}
                                   : Rect{area_.x, area_.bottom() - kLane, area_.w, kLane};
}
Rect Scroller::thumb() const
{
    Rect t = track();
    float length = (axis_ == Axis::Vertical ? t.h : t.w) - 4, thick = hot_ || dragging_ ? kWide : kThin;
    float size = std::min(length, std::max(kMinThumb, static_cast<float>(length * page() / content_)));
    float at = 2 + static_cast<float>((length - size) * (limit() > 0 ? offset_ / limit() : 0));
    return axis_ == Axis::Vertical ? Rect{t.right() - thick - 2, t.y + at, thick, size}
                                   : Rect{t.x + at, t.bottom() - thick - 2, size, thick};
}
void Scroller::invalidate() { view_->invalidate(track()); }

void Scroller::flash()
{
    if (limit() <= 0) return;
    alpha_ = 1;
    invalidate();
    if (timer_) stopTimer(timer_);
    timer_ = startTimer(900, false, [this] {
        timer_ = 0;
        if (!hot_ && !dragging_) fade();
    });
}
void Scroller::fade()
{
    animate(view_, 250, Easing::Linear, [this](float t) {
        if (hot_ || dragging_ || timer_) return;
        alpha_ = 1 - t;
        invalidate();
    }, {}, axis_ == Axis::Vertical ? "scroller-v" : "scroller-h");
}

void Scroller::paint(Painter& p)
{
    if (alpha_ <= 0 || limit() <= 0 || !p.visible(track())) return;
    const Theme& t = theme();
    if (hot_ || dragging_) p.fill(track(), gfx_with_alpha(t.track, 0.5f * alpha_));
    Rect r = thumb();
    float strength = dragging_ ? 0.62f : hot_ ? 0.52f : 0.38f;
    p.fill(r, std::min(r.w, r.h) / 2, gfx_with_alpha(t.text, (t.highContrast ? 0.8f : strength) * alpha_));
}

bool Scroller::contains(Point p) const { return dragging_ || (limit() > 0 && track().contains(p)); }
bool Scroller::mouseDown(Point p)
{
    if (limit() <= 0 || !track().contains(p)) return false;
    Rect r = thumb();
    float at = axis_ == Axis::Vertical ? p.y - r.y : p.x - r.x, size = axis_ == Axis::Vertical ? r.h : r.w;
    dragging_ = true;
    grab_ = at >= 0 && at < size ? at : size / 2;   // a click beside the thumb goes there
    drag(p);
    flash();
    return true;
}
void Scroller::drag(Point p)
{
    if (!dragging_) return;
    Rect t = track(), r = thumb();
    float length = (axis_ == Axis::Vertical ? t.h - r.h : t.w - r.w) - 4;
    float at = axis_ == Axis::Vertical ? p.y - t.y - grab_ : p.x - t.x - grab_;
    if (length > 0 && scrollTo(limit() * static_cast<double>((at - 2) / length)) && onScroll) onScroll();
}
void Scroller::mouseUp()
{
    if (!dragging_) return;
    dragging_ = false;
    flash();
}
void Scroller::mouseMove(Point p)
{
    bool hot = limit() > 0 && track().contains(p);
    if (hot == hot_) return;
    hot_ = hot;
    flash();
}
void Scroller::mouseLeave()
{
    if (!hot_) return;
    hot_ = false;
    flash();
}

}  // namespace mk
