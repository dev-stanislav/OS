// Checkbox, RadioGroup, Switch.
#include "support.h"

namespace mk {

namespace {
constexpr float kBox = 16, kGap = 8;

void drawBox(Painter& p, Rect r, float radius, bool filled, bool enabled, float hot, bool pressed)
{
    const Theme& t = theme();
    if (!enabled) {
        p.fill(r, radius, t.controlDisabled);
        p.stroke(r, radius, 1, t.separator);
    } else if (filled) {
        p.fill(r, radius, pressed ? t.accentPressed : gfx_mix(t.accent, t.accentHover, hot));
    } else {
        p.fill(r, radius, pressed ? t.controlPressed : t.field);
        p.stroke(r, radius, 1, gfx_mix(t.fieldBorder, t.textSecondary, hot));
    }
}
}  // namespace

// --- Checkbox -----------------------------------------------------------------------
Checkbox::Checkbox(std::string title, bool checked, std::function<void(bool)> changed)
    : onChange(std::move(changed)), title_(std::move(title)), checked_(checked)
{
    focusable = true;
}
void Checkbox::setChecked(bool v)
{
    if (v == checked_ && !mixed) return;
    checked_ = v;
    mixed = false;
    invalidate();
}
void Checkbox::toggle()
{
    setChecked(mixed || !checked_);
    if (onChange) onChange(checked_);
}
Size Checkbox::measure(Size available)
{
    const Font& f = theme().body;
    float w = title_.empty() ? kBox : kBox + kGap + std::ceil(f.width(title_));
    return {std::min(w, available.w), std::max(kBox, f.lineHeight()) + 4};
}
void Checkbox::paint(Painter& p)
{
    const Theme& t = theme();
    bool on = enabled();
    Rect box{0, std::round((bounds().h - kBox) / 2), kBox, kBox};
    drawBox(p, box, 5, checked_ || mixed, on, hover_, pressed_);
    if (checked_ || mixed)
        p.icon(mixed ? "symbols/minus" : "symbols/check", box.inset(1), on ? t.onAccent : t.textDisabled);
    if (!title_.empty())
        p.text(title_, {kBox + kGap, 0, bounds().w - kBox - kGap, bounds().h}, t.body, on ? t.text : t.textDisabled);
    if (focusRingVisible()) p.focusRing(box, 5);
}
void Checkbox::mouseEnter() { fadeHover(this, &hover_, true); }
void Checkbox::mouseLeave() { fadeHover(this, &hover_, false); }
bool Checkbox::mouseDown(const MouseEvent& e)
{
    if (e.button != 1) return false;
    pressed_ = true;
    invalidate();
    return true;
}
void Checkbox::mouseUp(const MouseEvent& e)
{
    if (!pressed_) return;
    pressed_ = false;
    invalidate();
    if (bounds().contains(e.pos)) toggle();
}
bool Checkbox::keyDown(const KeyEvent& e)
{
    if (!e.is(KEY_SPACE) || e.repeat) return false;     // Enter belongs to the default button
    toggle();
    return true;
}

// --- RadioGroup -----------------------------------------------------------------------
RadioGroup::RadioGroup(std::vector<std::string> options, int selected, std::function<void(int)> changed)
    : onChange(std::move(changed)), options_(std::move(options)), selected_(selected)
{
    focusable = true;
}
float RadioGroup::rowHeight() const { return std::max(kBox, theme().body.lineHeight()) + 6; }
void RadioGroup::select(int index)
{
    if (index == selected_ || index >= static_cast<int>(options_.size())) return;
    selected_ = std::max(index, -1);
    invalidate();
}
void RadioGroup::choose(int index)
{
    if (index == selected_ || index < 0 || index >= static_cast<int>(options_.size())) return;
    select(index);
    if (onChange) onChange(index);
}
Size RadioGroup::measure(Size available)
{
    float w = 0;
    for (const std::string& s : options_) w = std::max(w, theme().body.width(s));
    return {std::min(kBox + kGap + std::ceil(w), available.w), rowHeight() * static_cast<float>(options_.size())};
}
void RadioGroup::paint(Painter& p)
{
    const Theme& t = theme();
    bool on = enabled();
    float h = rowHeight();
    for (size_t i = 0; i < options_.size(); i++) {
        bool chosen = static_cast<int>(i) == selected_;
        Rect row{0, static_cast<float>(i) * h, bounds().w, h};
        Rect box{0, row.y + std::round((h - kBox) / 2), kBox, kBox};
        drawBox(p, box, kBox / 2, chosen, on, hot_ == static_cast<int>(i) ? 1.0f : 0.0f, false);
        if (chosen) p.circle(box.center(), 3, on ? t.onAccent : t.textDisabled);
        p.text(options_[i], {kBox + kGap, row.y, row.w - kBox - kGap, h}, t.body, on ? t.text : t.textDisabled);
        if (focusRingVisible() && (chosen || (selected_ < 0 && i == 0))) p.focusRing(box, kBox / 2);
    }
}
bool RadioGroup::mouseDown(const MouseEvent& e)
{
    if (e.button != 1) return false;
    choose(static_cast<int>(std::floor(e.pos.y / rowHeight())));
    return true;
}
void RadioGroup::mouseMove(const MouseEvent& e)
{
    int hot = static_cast<int>(std::floor(e.pos.y / rowHeight()));
    if (hot != hot_) invalidate();
    hot_ = hot;
}
void RadioGroup::mouseLeave()
{
    hot_ = -1;
    invalidate();
}
bool RadioGroup::keyDown(const KeyEvent& e)
{
    int last = static_cast<int>(options_.size()) - 1;
    if (last < 0 || !e.mods.none()) return false;
    switch (e.code) {
    case KEY_UP: case KEY_LEFT: choose(std::max(0, selected_ - 1)); return true;
    case KEY_DOWN: case KEY_RIGHT: choose(std::min(last, selected_ + 1)); return true;
    case KEY_HOME: choose(0); return true;
    case KEY_END: choose(last); return true;
    case KEY_SPACE: choose(std::max(0, selected_)); return true;
    }
    return false;
}

// --- Switch ---------------------------------------------------------------------------
static constexpr Size kSwitch{36, 20};

Switch::Switch(bool on, std::function<void(bool)> changed)
    : onChange(std::move(changed)), on_(on), position_(on ? 1 : 0)
{
    focusable = true;
}
void Switch::setOn(bool v, bool animated)
{
    if (v == on_) return;
    on_ = v;
    float from = position_, to = v ? 1 : 0;
    if (!animated || !window()) {
        stopAnimation(this, "switch");
        position_ = to;
        invalidate();
        return;
    }
    animate(this, 140, Easing::EaseOut, [this, from, to](float t) {
        position_ = from + (to - from) * t;
        invalidate();
    }, {}, "switch");
}
void Switch::toggle()
{
    setOn(!on_);
    if (onChange) onChange(on_);
}
Size Switch::measure(Size) { return kSwitch; }
void Switch::paint(Painter& p)
{
    const Theme& t = theme();
    Rect r = bounds().centered(kSwitch);
    p.save();
    if (!enabled()) p.opacity(0.4f);
    Color off = pressed_ ? gfx_mix(t.fieldBorder, t.text, 0.15f) : t.fieldBorder;
    Color on = pressed_ ? t.accentPressed : gfx_mix(t.accent, t.accentHover, enabled() ? hover_ : 0);
    p.fill(r, r.h / 2, gfx_mix(off, on, position_));
    Point c{r.x + 10 + 16 * position_, r.y + 10};
    // Held down, the knob reaches for the other side.
    float wide = pressed_ ? 18 : 16;
    Rect knob{c.x - 8 - (wide - 16) * position_, c.y - 8, wide, 16};
    p.shadow(knob, 8, 3, 1, 0x4018120A);
    p.fill(knob, 8, 0xFFFFFFFF);
    p.restore();
    if (focusRingVisible()) p.focusRing(r, r.h / 2);
}
void Switch::mouseEnter() { fadeHover(this, &hover_, true); }
void Switch::mouseLeave() { fadeHover(this, &hover_, false); }
bool Switch::mouseDown(const MouseEvent& e)
{
    if (e.button != 1) return false;
    pressed_ = true;
    invalidate();
    return true;
}
void Switch::mouseUp(const MouseEvent& e)
{
    if (!pressed_) return;
    pressed_ = false;
    invalidate();
    if (bounds().contains(e.pos)) toggle();
}
bool Switch::keyDown(const KeyEvent& e)
{
    if (!e.is(KEY_SPACE) || e.repeat) return false;
    toggle();
    return true;
}

}  // namespace mk
