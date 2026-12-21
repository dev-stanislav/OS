#include "scroller.h"

#include <minikit/window.h>

#include <cmath>

namespace mk {

namespace {
// The same bar as ScrollView's.
constexpr float kLane = 16, kThin = 6, kWide = 10, kMargin = 3, kMinThumb = 28;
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
    float length = (axis_ == Axis::Vertical ? t.h : t.w) - 2 * kMargin, thick = hot_ || dragging_ ? kWide : kThin;
    float size = std::min(length, std::max(kMinThumb, static_cast<float>(length * page() / content_)));
    float at = kMargin + static_cast<float>((length - size) * (limit() > 0 ? offset_ / limit() : 0));
    return axis_ == Axis::Vertical ? Rect{t.right() - thick - kMargin, t.y + at, thick, size}
                                   : Rect{t.x + at, t.bottom() - thick - kMargin, size, thick};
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
    bool strong = hot_ || dragging_;
    if (strong) p.fill(track().inset(1), 7, gfx_with_alpha(t.hover, alpha_));
    Rect r = thumb();
    Color c = strong ? t.textSecondary : t.textTertiary;
    float strength = t.highContrast || dragging_ ? 1 : strong ? 0.8f : 0.55f;
    p.fill(r, std::min(r.w, r.h) / 2, gfx_with_alpha(c, strength * alpha_));
}

bool Scroller::contains(Point p) const { return dragging_ || (limit() > 0 && track().contains(p)); }
bool Scroller::mouseDown(Point p)
{
    if (limit() <= 0 || !track().contains(p)) return false;
    Rect r = thumb();
    float at = axis_ == Axis::Vertical ? p.y - r.y : p.x - r.x, size = axis_ == Axis::Vertical ? r.h : r.w;
    if (at < 0 || at >= size) {                     // beside the thumb: one page
        if (scrollTo(offset_ + (at < 0 ? -0.9 : 0.9) * page()) && onScroll) onScroll();
        return true;
    }
    dragging_ = true;
    grab_ = at;
    flash();
    return true;
}
void Scroller::drag(Point p)
{
    if (!dragging_) return;
    Rect t = track(), r = thumb();
    float length = (axis_ == Axis::Vertical ? t.h - r.h : t.w - r.w) - 2 * kMargin;
    float at = axis_ == Axis::Vertical ? p.y - t.y - grab_ : p.x - t.x - grab_;
    if (length > 0 && scrollTo(limit() * static_cast<double>((at - kMargin) / length)) && onScroll) onScroll();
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
