// ComboBox, SegmentedControl.
#include "../core/loop.h"
#include "support.h"

namespace mk {

// --- ComboBox -------------------------------------------------------------------------
ComboBox::ComboBox(std::vector<std::string> options, int selected, std::function<void(int)> changed)
    : onChange(std::move(changed)), options_(std::move(options)), selected_(selected)
{
    focusable = true;
}
void ComboBox::setOptions(std::vector<std::string> options, int selected)
{
    options_ = std::move(options);
    selected_ = selected;
    relayout();
    invalidate();
}
void ComboBox::select(int index)
{
    if (index == selected_ || index >= static_cast<int>(options_.size())) return;
    selected_ = std::max(index, -1);
    invalidate();
}
void ComboBox::choose(int index)
{
    if (index == selected_ || index < 0 || index >= static_cast<int>(options_.size())) return;
    select(index);
    if (onChange) onChange(index);
}
std::string ComboBox::accessibleText() const
{
    bool any = selected_ >= 0 && selected_ < static_cast<int>(options_.size());
    std::string value = any ? options_[static_cast<size_t>(selected_)] : "";
    return name.empty() ? value : name + ", " + value;
}
Size ComboBox::measure(Size available)
{
    // The size of the widest option, so that a choice does not move the layout.
    float w = 40;
    for (const std::string& s : options_) w = std::max(w, theme().body.with(Weight::Medium).width(s));
    return {std::min(std::ceil(w) + 14 + 7 + 14 + 8, available.w), theme().controlHeight};
}
void ComboBox::paint(Painter& p)
{
    const Theme& t = theme();
    bool on = enabled();
    Rect r = bounds();
    if (on)
        drawBezel(p, r, t.radius, open_ ? t.controlPressed : gfx_mix(t.control, t.controlHover, hover_), t.controlBorder, !open_);
    else
        drawBezel(p, r, t.radius, t.controlDisabled, t.separator, false);
    if (selected_ >= 0 && selected_ < static_cast<int>(options_.size()))
        p.text(options_[static_cast<size_t>(selected_)], {14, 0, r.w - 14 - 7 - 14 - 8, r.h}, t.body.with(Weight::Medium),
               on ? t.text : t.textDisabled);
    p.icon("symbols/chevron-up-down", {r.w - 8 - 14, (r.h - 14) / 2, 14, 14}, on ? t.textSecondary : t.textDisabled);
    if (focusRingVisible()) p.focusRing(r, t.radius);
}
void ComboBox::open()
{
    if (options_.empty() || open_) return;
    Menu menu;
    for (size_t i = 0; i < options_.size(); i++) {
        menu.items.emplace_back(options_[i], [this, i] { choose(static_cast<int>(i)); });
        menu.items.back().checked = static_cast<int>(i) == selected_;
    }
    open_ = true;
    invalidate();
    ViewRef self(this);
    menu.popup(this, {0, bounds().h + 4}, [this, self] {
        if (!self) return;
        open_ = false;
        invalidate();
    });
}
void ComboBox::mouseEnter() { fadeHover(this, &hover_, true); }
void ComboBox::mouseLeave() { fadeHover(this, &hover_, false); }
bool ComboBox::mouseDown(const MouseEvent& e)
{
    if (e.button != 1) return false;
    // After this event: the press must not stay with this view, because the menu
    // gets the release.
    EventLoop::get().later([self = ViewRef(this), this] {
        if (self) open();
    });
    return true;
}
bool ComboBox::keyDown(const KeyEvent& e)
{
    if (e.mods.ctrl || e.mods.super) return false;
    int last = static_cast<int>(options_.size()) - 1;
    if (pressKey(e) || (e.mods.alt && e.code == KEY_DOWN)) {
        open();
        return true;
    }
    if (e.mods.alt || last < 0) return false;
    switch (e.code) {
    case KEY_UP: choose(std::max(0, selected_ - 1)); return true;
    case KEY_DOWN: choose(std::min(last, selected_ + 1)); return true;
    case KEY_HOME: choose(0); return true;
    case KEY_END: choose(last); return true;
    }
    if (e.text.empty() || static_cast<unsigned char>(e.text[0]) <= ' ') return false;
    int at = findTyped(e.text, selected_ + 1, last + 1, [this](int i) { return options_[static_cast<size_t>(i)]; });
    if (at >= 0) choose(at);
    return true;
}

// --- SegmentedControl ---------------------------------------------------------------------
SegmentedControl::SegmentedControl(std::vector<Segment> segments, int selected, std::function<void(int)> changed)
    : onChange(std::move(changed)), segments_(std::move(segments)), selected_(selected),
      position_(static_cast<float>(selected))
{
    focusable = true;
}
void SegmentedControl::select(int index)
{
    if (index == selected_ || index < 0 || index >= static_cast<int>(segments_.size())) return;
    selected_ = index;
    float from = position_, to = static_cast<float>(index);
    if (!window()) {
        position_ = to;
        return;
    }
    animate(this, 140, Easing::EaseOut, [this, from, to](float t) {
        position_ = from + (to - from) * t;
        invalidate();
    }, {}, "segment");
}
void SegmentedControl::choose(int index)
{
    if (index == selected_ || index < 0 || index >= static_cast<int>(segments_.size())) return;
    select(index);
    if (onChange) onChange(index);
}
float SegmentedControl::naturalWidth(const Segment& s) const
{
    if (s.title.empty()) return 32;
    float w = std::ceil(theme().body.with(Weight::Medium).width(s.title)) + 24;
    return std::max(30.0f, s.icon ? w + 16 + 6 : w);
}
Size SegmentedControl::measure(Size available)
{
    float w = 4;
    for (const Segment& s : segments_) w += naturalWidth(s);
    return {std::min(w, available.w), theme().controlHeight};
}
std::vector<Rect> SegmentedControl::rects() const
{
    // Extra or missing width is shared equally.
    std::vector<Rect> out;
    float all = 0, x = 2;
    for (const Segment& s : segments_) all += naturalWidth(s);
    float extra = segments_.empty() ? 0 : (bounds().w - 4 - all) / static_cast<float>(segments_.size());
    for (const Segment& s : segments_) {
        float next = x + naturalWidth(s) + extra;
        out.push_back({std::round(x), 2, std::round(next) - std::round(x), bounds().h - 4});
        x = next;
    }
    return out;
}
int SegmentedControl::segmentAt(Point p) const
{
    std::vector<Rect> r = rects();
    if (!bounds().contains(p)) return -1;
    for (size_t i = 0; i < r.size(); i++)
        if (p.x < r[i].right()) return static_cast<int>(i);
    return static_cast<int>(r.size()) - 1;
}
void SegmentedControl::paint(Painter& p)
{
    const Theme& t = theme();
    bool on = enabled();
    std::vector<Rect> r = rects();
    p.save();
    if (!on) p.opacity(0.4f);
    p.fill(bounds(), t.radius, t.track);
    if (selected_ >= 0 && selected_ < static_cast<int>(r.size())) {
        float at = std::clamp(position_, 0.0f, static_cast<float>(r.size() - 1));
        size_t a = static_cast<size_t>(at), b = std::min(a + 1, r.size() - 1);
        float k = at - static_cast<float>(a);
        Rect thumb{r[a].x + (r[b].x - r[a].x) * k, 2, r[a].w + (r[b].w - r[a].w) * k, bounds().h - 4};
        p.fill({thumb.x - 1, thumb.y - 1, thumb.w + 2, thumb.h + 2}, 6, t.separator);
        p.fill(thumb, 5, t.segment);
    }
    Font f = t.body.with(Weight::Medium);
    for (size_t i = 0; i < r.size(); i++) {
        const Segment& s = segments_[i];
        bool chosen = static_cast<int>(i) == selected_;
        Color ink = chosen || (on && hot_ == static_cast<int>(i)) ? t.text : t.textSecondary;
        if (s.title.empty()) {
            p.icon(s.icon, r[i].centered({16, 16}), ink);
            continue;
        }
        float w = std::min(std::ceil(f.width(s.title)), r[i].w - 8 - (s.icon ? 22 : 0));
        float x = r[i].x + (r[i].w - w - (s.icon ? 22 : 0)) / 2;
        if (s.icon) {
            p.icon(s.icon, {x, (bounds().h - 16) / 2, 16, 16}, ink);
            x += 22;
        }
        p.text(s.title, {x, 2, w, r[i].h}, f, ink);
    }
    p.restore();
    if (focusRingVisible()) p.focusRing(bounds(), t.radius);
}
bool SegmentedControl::mouseDown(const MouseEvent& e)
{
    if (e.button != 1) return false;
    choose(segmentAt(e.pos));
    return true;
}
void SegmentedControl::mouseMove(const MouseEvent& e)
{
    int hot = segmentAt(e.pos);
    if (hot == hot_) return;
    hot_ = hot;
    if (hot >= 0) tooltip = segments_[static_cast<size_t>(hot)].tooltip;
    invalidate();
}
void SegmentedControl::mouseLeave()
{
    hot_ = -1;
    invalidate();
}
bool SegmentedControl::keyDown(const KeyEvent& e)
{
    if (!e.mods.none()) return false;
    int last = static_cast<int>(segments_.size()) - 1;
    switch (e.code) {
    case KEY_LEFT: choose(std::max(0, selected_ - 1)); return true;
    case KEY_RIGHT: choose(std::min(last, selected_ + 1)); return true;
    case KEY_HOME: choose(0); return true;
    case KEY_END: choose(last); return true;
    }
    return false;
}

}  // namespace mk
