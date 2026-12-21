// Slider, ProgressBar, Spinner, Stepper.
#include "support.h"

namespace mk {

// --- Slider ---------------------------------------------------------------------------
static constexpr float kKnob = 16, kIcon = 16, kIconGap = 10;

Slider::Slider(double min, double max, double value, std::function<void(double)> changed)
    : min(min), max(max), onChange(std::move(changed)), value_(std::clamp(value, std::min(min, max), std::max(min, max)))
{
    focusable = true;
}
double Slider::snapped(double v) const
{
    if (!(v == v)) return min;                  // not a number
    if (step > 0) v = min + std::round((v - min) / step) * step;
    return std::clamp(v, min, std::max(min, max));
}
void Slider::setValue(double v)
{
    v = std::clamp(v == v ? v : min, min, std::max(min, max));
    if (v == value_) return;
    value_ = v;
    invalidate();
}
void Slider::change(double v, bool commit)
{
    v = snapped(v);
    bool changed = v != value_;
    setValue(v);
    if (changed && onChange) onChange(value_);
    if (commit && onCommit) onCommit(value_);
}
Rect Slider::trackRect() const
{
    float left = minIcon ? kIcon + kIconGap : 0, right = maxIcon ? kIcon + kIconGap : 0;
    float h = ticks > 1 ? 26 : 20;
    return {left, std::round((bounds().h - h) / 2), std::max(kKnob, bounds().w - left - right), 20};
}
Size Slider::measure(Size available) { return {std::min(available.w, 160.0f), ticks > 1 ? 26.0f : 20.0f}; }
void Slider::paint(Painter& p)
{
    const Theme& t = theme();
    bool on = enabled();
    Rect r = trackRect();
    float part = max > min ? static_cast<float>((value_ - min) / (max - min)) : 0;
    float x = r.x + kKnob / 2 + (r.w - kKnob) * part, y = r.y + 8;
    p.fill({r.x, y, r.w, 4}, 2, t.track);
    if (x > r.x) p.fill({r.x, y, x - r.x, 4}, 2, on ? t.accent : t.textDisabled);
    for (int i = 0; ticks > 1 && i < ticks; i++) {
        float tx = r.x + kKnob / 2 + (r.w - kKnob) * static_cast<float>(i) / static_cast<float>(ticks - 1);
        p.vline(std::round(tx), r.y + 21, 4, on ? t.fieldBorder : t.separator);
    }
    Point knob{x, r.y + 10};
    if (on) {
        p.shadow({knob.x - 8, knob.y - 8, kKnob, kKnob}, 8, 3, 1, 0x4018120A);
        p.circle(knob, 9, 0x2E18120A);
        p.circle(knob, 8, dragging_ ? 0xFFF1EFEB : 0xFFFFFFFF);
    } else {
        p.circle(knob, 8, t.dark ? 0xFF69655E : 0xFFE6E3DD);
    }
    Color ink = on ? t.textSecondary : t.textDisabled;
    if (minIcon) p.icon(minIcon, {0, r.y + 2, kIcon, kIcon}, ink);
    if (maxIcon) p.icon(maxIcon, {bounds().w - kIcon, r.y + 2, kIcon, kIcon}, ink);
    if (focusRingVisible()) p.focusRing({knob.x - 8, knob.y - 8, kKnob, kKnob}, 8);
}
bool Slider::mouseDown(const MouseEvent& e)
{
    if (e.button != 1) return false;
    Rect r = trackRect();
    float part = max > min ? static_cast<float>((value_ - min) / (max - min)) : 0;
    float knob = r.x + kKnob / 2 + (r.w - kKnob) * part;
    grab_ = std::fabs(e.pos.x - knob) <= kKnob / 2 ? e.pos.x - knob : 0;    // no jump when grabbed
    dragging_ = true;
    mouseDrag(e);
    invalidate();
    return true;
}
void Slider::mouseDrag(const MouseEvent& e)
{
    if (!dragging_) return;
    Rect r = trackRect();
    double part = r.w > kKnob ? (e.pos.x - grab_ - r.x - kKnob / 2) / (r.w - kKnob) : 0;
    change(min + (max - min) * std::clamp(part, 0.0, 1.0), false);
}
void Slider::mouseUp(const MouseEvent& e)
{
    if (!dragging_) return;
    dragging_ = false;
    invalidate();
    if (onCommit) onCommit(value_);
}
bool Slider::scroll(const ScrollEvent& e)
{
    // Only while it is the focused control, or pages of settings would change
    // their values when they are scrolled.
    float d = e.dx != 0 ? e.dx : -e.dy;
    if (!focused() || !enabled() || d == 0) return false;
    double by = step > 0 ? step : (max - min) / 50;
    change(value_ + (d > 0 ? by : -by), true);
    return true;
}
bool Slider::keyDown(const KeyEvent& e)
{
    if (!e.mods.none()) return false;
    double by = step > 0 ? step : (max - min) / 20, page = std::max(by, (max - min) / 5);
    switch (e.code) {
    case KEY_LEFT: case KEY_DOWN: change(value_ - by, true); return true;
    case KEY_RIGHT: case KEY_UP: change(value_ + by, true); return true;
    case KEY_PAGEDOWN: change(value_ - page, true); return true;
    case KEY_PAGEUP: change(value_ + page, true); return true;
    case KEY_HOME: change(min, true); return true;
    case KEY_END: change(max, true); return true;
    }
    return false;
}

// --- ProgressBar --------------------------------------------------------------------------
ProgressBar::ProgressBar(double value) : value_(value < 0 ? -1 : std::min(value, 1.0)) {}

void ProgressBar::setValue(double v)
{
    v = v == v ? v < 0 ? -1 : std::min(v, 1.0) : 0;
    if (v == value_) return;
    bool start = v < 0 && value_ >= 0;
    value_ = v;
    if (start) run();
    invalidate();
}
void ProgressBar::attached() { run(); }
void ProgressBar::run()
{
    if (value_ >= 0) return;
    loop(this, 1500, "progress", [this](float t) {
        phase_ = t;
        if (value_ < 0) invalidate();
        else animate(this, 0, Easing::Linear, {}, {}, "progress");
    });
}
Size ProgressBar::measure(Size available) { return {std::min(available.w, 160.0f), 6}; }
void ProgressBar::paint(Painter& p)
{
    const Theme& t = theme();
    Rect r{0, std::round((bounds().h - 6) / 2), bounds().w, 6};
    p.fill(r, 3, t.track);
    Color c = enabled() ? t.accent : t.textDisabled;
    if (value_ >= 0) {
        float w = r.w * static_cast<float>(value_);
        if (w > 0) p.fill({r.x, r.y, std::max(w, 6.0f), 6}, 3, c);
        return;
    }
    // A third of the bar travels through and out at the other side.
    float w = r.w * 0.34f, x = t.reduceMotion ? (r.w - w) / 2 : -w + (r.w + w) * phase_;
    p.save();
    p.clip(r, 3);
    p.fill({r.x + x, r.y, w, 6}, 3, c);
    p.restore();
}

// --- Spinner ----------------------------------------------------------------------------------
void Spinner::attached() { run(); }
void Spinner::run()
{
    loop(this, 1100, "spinner", [this](float t) {
        phase_ = t;
        invalidate();
    });
}
void Spinner::paint(Painter& p)
{
    // A lamp with a turning beam: ring and half disc.
    const Theme& t = theme();
    Point c = bounds().center();
    float k = std::min(bounds().w, bounds().h) / 20;
    p.stroke({c.x - 8 * k, c.y - 8 * k, 16 * k, 16 * k}, 8 * k, std::max(1.0f, 1.5f * k), t.track);
    gfx_path* path = gfx_path_create();
    if (!path) return;
    constexpr float kPi = 3.14159265f;
    float a = phase_ * 2 * kPi - kPi / 3, r = 5.25f * k;
    gfx_path_arc(path, c.x, c.y, r, a, a + kPi);
    gfx_path_close(path);
    gfx_paint paint = gfx_paint_color(enabled() ? t.accentText : t.textDisabled);
    gfx_fill_path(p.canvas(), path, &paint, GFX_NONZERO);
    gfx_path_destroy(path);
}

// --- Stepper --------------------------------------------------------------------------------------
Stepper::Stepper(int min, int max, int value, std::function<void(int)> changed)
    : onChange(std::move(changed)), min_(min), max_(std::max(min, max)), value_(std::clamp(value, min, std::max(min, max)))
{
    focusable = true;
}
Stepper::~Stepper()
{
    if (timer_) stopTimer(timer_);
}
void Stepper::setValue(int v)
{
    typed_.clear();
    value_ = std::clamp(v, min_, max_);
    invalidate();
}
void Stepper::change(int value)
{
    int old = value_;
    setValue(value);
    if (value_ != old && onChange) onChange(value_);
}
void Stepper::commit()
{
    if (typed_.empty()) return;
    int64_t v = 0;
    if (!base::parseInt(typed_, &v)) v = value_;    // a lonely minus sign
    change(static_cast<int>(std::clamp<int64_t>(v, min_, max_)));
}
Size Stepper::measure(Size available)
{
    float digits = std::max(theme().body.width(std::to_string(min_)), theme().body.width(std::to_string(max_)));
    return {std::min(available.w, std::ceil(digits) + 26 + 2 * 26), theme().controlHeight};
}
Rect Stepper::button(int direction) const
{
    float w = 26;
    return {bounds().w - (direction < 0 ? 2 * w : w) - 1, 1, w, bounds().h - 2};
}
int Stepper::buttonAt(Point p) const { return button(-1).contains(p) ? -1 : button(1).contains(p) ? 1 : 0; }
void Stepper::paint(Painter& p)
{
    const Theme& t = theme();
    bool on = enabled();
    Rect r = bounds();
    drawField(p, *this, r, false);
    float inside = r.w - 2 * 26 - 1;
    std::string shown = typed_.empty() ? std::to_string(value_) : typed_;
    p.text(shown, {9, 0, inside - 14, r.h}, t.body, on ? t.text : t.textDisabled);
    if (!typed_.empty()) p.fill({9 + t.body.width(shown) + 1, 6, 1.5f, r.h - 12}, t.accentText);
    for (int d : {-1, 1}) {
        Rect b = button(d);
        bool possible = on && (d < 0 ? value_ > min_ : value_ < max_);
        if (possible && (pressed_ == d || hot_ == d))
            p.fill(b.inset(2), 5, pressed_ == d ? t.pressed : t.hover);
        p.icon(d < 0 ? "symbols/minus" : "symbols/plus", b.centered({14, 14}), possible ? t.textSecondary : t.textDisabled);
    }
    p.vline(button(-1).x, 6, r.h - 12, t.separator);
}
bool Stepper::mouseDown(const MouseEvent& e)
{
    if (e.button != 1) return false;
    commit();
    pressed_ = buttonAt(e.pos);
    invalidate();
    if (!pressed_) return true;
    change(value_ + pressed_);
    // Held down: repeat, after a while in larger steps.
    if (timer_) stopTimer(timer_);
    timer_ = startTimer(350, false, [this] {
        timer_ = startTimer(60, true, [this, count = 0]() mutable {
            int by = ++count > 40 ? 10 : 1;
            int64_t to = static_cast<int64_t>(value_) + by * pressed_;
            change(static_cast<int>(std::clamp<int64_t>(to, min_, max_)));
        });
    });
    return true;
}
void Stepper::mouseUp(const MouseEvent&)
{
    if (timer_) stopTimer(timer_);
    timer_ = pressed_ = 0;
    invalidate();
}
void Stepper::mouseMove(const MouseEvent& e)
{
    int hot = buttonAt(e.pos);
    if (hot != hot_) invalidate();
    hot_ = hot;
}
void Stepper::mouseLeave()
{
    hot_ = 0;
    invalidate();
}
bool Stepper::scroll(const ScrollEvent& e)
{
    if (!focused() || !enabled() || e.dy == 0) return false;
    commit();
    if (e.dy < 0 ? value_ < max_ : value_ > min_) change(value_ + (e.dy < 0 ? 1 : -1));
    return true;
}
bool Stepper::keyDown(const KeyEvent& e)
{
    if (e.mods.ctrl || e.mods.alt || e.mods.super) return false;
    char c = e.text.size() == 1 ? e.text[0] : 0;
    if ((c >= '0' && c <= '9') || (c == '-' && min_ < 0 && typed_.empty())) {
        if (typed_.size() < 11) typed_ += c;
        invalidate();
        return true;
    }
    auto step = [this](int64_t by) {
        commit();
        change(static_cast<int>(std::clamp<int64_t>(value_ + by, min_, max_)));
    };
    switch (e.code) {
    case KEY_UP: case KEY_RIGHT: step(1); return true;
    case KEY_DOWN: case KEY_LEFT: step(-1); return true;
    case KEY_PAGEUP: step(10); return true;
    case KEY_PAGEDOWN: step(-10); return true;
    case KEY_HOME: change(min_); return true;
    case KEY_END: change(max_); return true;
    case KEY_BACKSPACE:
        if (typed_.empty()) typed_ = std::to_string(value_);
        typed_.pop_back();
        if (typed_.empty()) typed_ = "0";
        invalidate();
        return true;
    case KEY_ENTER: case KEY_KPENTER:
        if (typed_.empty()) return false;
        commit();
        return true;
    case KEY_ESC:
        if (typed_.empty()) return false;
        setValue(value_);
        return true;
    }
    return false;
}
void Stepper::focusChanged(bool focused)
{
    if (!focused) commit();
    invalidate();
}

}  // namespace mk
