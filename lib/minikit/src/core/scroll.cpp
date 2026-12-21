#include <minikit/containers.h>

#include <cmath>

#include "loop.h"
#include "theme.h"

namespace mk {

// Overlay scroll bars: 6 units wide while scrolling, 10 in a track under the pointer.
static constexpr float barWidth = 6, barWide = 10, barMargin = 3, trackWidth = 16, minThumb = 28;
static constexpr int barDelay = 900, barFade = 250;

ScrollView::ScrollView(std::unique_ptr<View> content)
{
    clips = true;
    if (content) setContentView(std::move(content));
}
View* ScrollView::content() const { return children().empty() ? nullptr : children()[0].get(); }
void ScrollView::setContentView(std::unique_ptr<View> content)
{
    removeAll();
    offset_ = target_ = {};
    if (content) addView(std::move(content));
}

Size ScrollView::measure(Size available)
{
    View* c = content();
    if (!c) return {};
    Size n = c->measured({horizontal ? 1e6f : available.w - c->layout.margin.width(), vertical ? 1e6f : available.h});
    n = {n.w + c->layout.margin.width(), n.h + c->layout.margin.height()};
    return {std::min(n.w, available.w), std::min(n.h, available.h)};
}

void ScrollView::arrange()
{
    View* c = content();
    if (!c) return;
    const Insets& m = c->layout.margin;
    Size n = c->measured({horizontal ? 1e6f : bounds().w - m.width(), vertical ? 1e6f : bounds().h - m.height()});
    contentSize_ = {std::max(horizontal ? n.w + m.width() : 0, bounds().w),
                    std::max(vertical ? n.h + m.height() : 0, bounds().h)};
    place();
}

// Moves the content to the offset, limited to its size.
void ScrollView::place()
{
    auto limit = [this](Point p) {
        return Point{snapToPixel(std::clamp(p.x, 0.0f, std::max(0.0f, contentSize_.w - bounds().w))),
                     snapToPixel(std::clamp(p.y, 0.0f, std::max(0.0f, contentSize_.h - bounds().h)))};
    };
    Point before = offset_;
    offset_ = limit(offset_);
    target_ = limit(target_);
    if (View* c = content()) {
        const Insets& m = c->layout.margin;
        c->setFrame({m.left - offset_.x, m.top - offset_.y, contentSize_.w - m.width(), contentSize_.h - m.height()});
    }
    if (before.x != offset_.x || before.y != offset_.y) {
        invalidate();
        if (onScrolled) onScrolled();
    }
}

void ScrollView::scrollTo(Point offset, bool animated)
{
    target_ = offset;
    if (!animated || !window()) {
        stopAnimation(this, "scroll");
        offset_ = offset;
        place();
        return;
    }
    place();                            // limits target_
    Point from = offset_, to = target_;
    if (from.x == to.x && from.y == to.y) return;
    animate(this, 140, Easing::EaseOut, [this, from, to](float t) {
        offset_ = {from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t};
        Point keep = target_;
        place();
        target_ = keep;
    }, {}, "scroll");
}

void ScrollView::scrollToVisible(Rect r)
{
    Point p = offset_;
    auto fit = [](float& at, float view, float start, float end) {
        if (end - start > view || start < at) at = start;
        else if (end > at + view) at = end - view;
    };
    if (horizontal) fit(p.x, bounds().w, r.x, r.right());
    if (vertical) fit(p.y, bounds().h, r.y, r.bottom());
    if (p.x != offset_.x || p.y != offset_.y) scrollTo(p);
}
void ScrollView::reveal(Rect r)
{
    // `r` is in this view: the content is already moved by the offset.
    const float around = 8;
    scrollToVisible({r.x + offset_.x - around, r.y + offset_.y - around, r.w + 2 * around, r.h + 2 * around});
    View::reveal({0, 0, bounds().w, bounds().h});
}

bool ScrollView::scroll(const ScrollEvent& e)
{
    float dx = horizontal ? e.dx * scrollStep : 0, dy = vertical ? e.dy * scrollStep : 0;
    if (horizontal && !vertical && dx == 0) dx = e.dy * scrollStep;     // a wheel is enough
    Point to = {std::clamp(target_.x + dx, 0.0f, std::max(0.0f, contentSize_.w - bounds().w)),
                std::clamp(target_.y + dy, 0.0f, std::max(0.0f, contentSize_.h - bounds().h))};
    if (to.x == target_.x && to.y == target_.y) return false;   // at the end: the parent scrolls
    flashBars();
    scrollTo(to, true);
    return true;
}

// --- Bars ------------------------------------------------------------------------------
Rect ScrollView::bar(Axis axis, bool track) const
{
    const bool h = axis == Axis::Horizontal;
    float view = h ? bounds().w : bounds().h, all = h ? contentSize_.w : contentSize_.h;
    float at = h ? offset_.x : offset_.y;
    if (all <= view + 0.5f || view < minThumb) return {};
    bool both = contentSize_.w > bounds().w + 0.5f && contentSize_.h > bounds().h + 0.5f;
    float length = view - (both ? trackWidth : 0);
    if (track) return h ? Rect{0, bounds().h - trackWidth, length, trackWidth}
                        : Rect{bounds().w - trackWidth, 0, trackWidth, length};
    float room = length - 2 * barMargin;
    float thumb = std::max(minThumb, room * view / all);
    float pos = barMargin + (room - thumb) * at / (all - view);
    float width = (hot_ == (h ? 1 : 2) || dragging_ == (h ? 1 : 2)) ? barWide : barWidth;
    return h ? Rect{pos, bounds().h - barMargin - width, thumb, width}
             : Rect{bounds().w - barMargin - width, pos, width, thumb};
}

void ScrollView::flashBars()
{
    barAlpha_ = 1;
    invalidate();
    EventLoop& loop = EventLoop::get();
    shownUntil_ = loop.now() + barDelay;
    if (fading_) return;
    fading_ = true;
    stopAnimation(this, "bars");
    // One timer that is prolonged by further scrolling.
    ViewRef self(this);
    auto check = std::make_shared<std::function<void()>>();
    std::weak_ptr<std::function<void()>> weak = check;
    *check = [this, self, weak] {
        if (!self) return;
        uint64_t now = EventLoop::get().now();
        if (now < shownUntil_ || hot_ || dragging_) {
            int wait = now < shownUntil_ ? static_cast<int>(shownUntil_ - now) : barDelay;
            if (auto again = weak.lock()) EventLoop::get().startTimer(wait, false, [again] { (*again)(); });
            return;
        }
        fading_ = false;
        animate(this, barFade, Easing::Linear, [this](float t) {
            barAlpha_ = 1 - t;
            invalidate(bar(Axis::Horizontal, true));
            invalidate(bar(Axis::Vertical, true));
        }, {}, "bars");
    };
    EventLoop::get().startTimer(barDelay, false, [check] { (*check)(); });
}

void ScrollView::paintOver(Painter& p)
{
    if (barAlpha_ <= 0) return;
    const Theme& t = theme();
    for (Axis a : {Axis::Horizontal, Axis::Vertical}) {
        Rect r = bar(a);
        if (r.empty()) continue;
        int id = a == Axis::Horizontal ? 1 : 2;
        bool strong = hot_ == id || dragging_ == id;
        if (strong) p.fill(bar(a, true).inset(1), 7, gfx_with_alpha(t.hover, barAlpha_));
        Color c = dragging_ == id ? t.textSecondary : gfx_with_alpha(strong ? t.textSecondary : t.textTertiary,
                                                                     strong ? 0.8f : 0.55f);
        c = gfx_with_alpha(c, barAlpha_);
        p.fill(r, std::min(r.w, r.h) / 2, c);
    }
}

bool ScrollView::interceptsAt(Point p) const
{
    if (barAlpha_ <= 0) return false;
    return bar(Axis::Vertical, true).contains(p) || bar(Axis::Horizontal, true).contains(p);
}
void ScrollView::mouseMove(const MouseEvent& e)
{
    int hot = bar(Axis::Vertical, true).contains(e.pos) ? 2 : bar(Axis::Horizontal, true).contains(e.pos) ? 1 : 0;
    if (hot == hot_) return;
    hot_ = hot;
    if (hot) flashBars();
    invalidate();
}
void ScrollView::mouseLeave()
{
    if (!hot_) return;
    hot_ = 0;
    invalidate();
}
bool ScrollView::mouseDown(const MouseEvent& e)
{
    if (e.button != 1 || !interceptsAt(e.pos)) return false;
    bool h = !bar(Axis::Vertical, true).contains(e.pos);
    Rect thumb = bar(h ? Axis::Horizontal : Axis::Vertical);
    float at = h ? e.pos.x : e.pos.y, start = h ? thumb.x : thumb.y, length = h ? thumb.w : thumb.h;
    if (at < start || at >= start + length) {
        // A click in the track moves by a page.
        float page = (h ? bounds().w : bounds().h) * 0.9f * (at < start ? -1.0f : 1.0f);
        scrollTo({offset_.x + (h ? page : 0), offset_.y + (h ? 0 : page)}, true);
        return true;
    }
    stopAnimation(this, "scroll");
    dragging_ = h ? 1 : 2;
    grab_ = at - start;
    invalidate();
    return true;
}
void ScrollView::mouseDrag(const MouseEvent& e)
{
    if (!dragging_) return;
    bool h = dragging_ == 1;
    Axis a = h ? Axis::Horizontal : Axis::Vertical;
    Rect thumb = bar(a), track = bar(a, true);
    float view = h ? bounds().w : bounds().h, all = h ? contentSize_.w : contentSize_.h;
    float room = (h ? track.w - thumb.w : track.h - thumb.h) - 2 * barMargin;
    if (room <= 0) return;
    float at = ((h ? e.pos.x : e.pos.y) - grab_ - barMargin) / room * (all - view);
    scrollTo(h ? Point{at, offset_.y} : Point{offset_.x, at});
}
void ScrollView::mouseUp(const MouseEvent&)
{
    if (!dragging_) return;
    dragging_ = 0;
    flashBars();
}

}  // namespace mk
