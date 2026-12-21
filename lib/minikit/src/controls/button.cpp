#include "support.h"

namespace mk {

Button::Button(std::string title, std::function<void()> action, ButtonStyle style)
    : onClick(std::move(action)), style(style), title_(std::move(title))
{
    focusable = true;
    clickFocus = false;                         // the text field keeps the keyboard
}
Button::Button(Icon icon, std::string tip, std::function<void()> action)
    : Button("", std::move(action), ButtonStyle::Plain)
{
    icon_ = std::move(icon);
    tooltip = std::move(tip);
}
void Button::setTitle(std::string title)
{
    if (title == title_) return;
    title_ = std::move(title);
    relayout();
    invalidate();
}
void Button::setIcon(Icon icon)
{
    if (icon.name() == icon_.name()) return;
    icon_ = std::move(icon);
    relayout();
    invalidate();
}
void Button::click()
{
    if (!enabled() || !onClick) return;
    auto action = onClick;                      // the action may replace itself
    action();
}

Size Button::measure(Size available)
{
    const Theme& t = theme();
    float h = small ? t.smallControlHeight : t.controlHeight;
    if (title_.empty()) return {std::max(h + 2, iconSize + 12), std::max(h, iconSize + 8)};
    Font f = (small ? t.caption : t.body).with(Weight::Medium);
    float w = std::ceil(f.width(title_)) + 2 * (small ? 10 : 14);
    if (icon_) w += iconSize + 7;
    if (!small && style != ButtonStyle::Plain && style != ButtonStyle::Link) w = std::max(w, 64.0f);
    return {std::min(w, available.w), h};
}
void Button::paint(Painter& p)
{
    const Theme& t = theme();
    Rect r = bounds();
    bool on = enabled(), down = on && pressed_ && inside_, hot = on && hovered() && !pressed_;
    float hover = on ? hover_ : 0;
    float radius = std::min(t.radius, r.h / 2);
    Color ink = t.text, symbol = t.text;
    switch (style) {
    case ButtonStyle::Plain:
        if (down) p.fill(r, radius, t.pressed);
        else if (toggled) p.fill(r, radius, t.track);
        else if (hover > 0) p.fill(r, radius, gfx_with_alpha(t.hover, hover));
        ink = toggled ? t.accentText : t.text;
        symbol = toggled ? t.accentText : t.textSecondary;
        break;
    case ButtonStyle::Link:
        ink = symbol = down ? t.text : t.accentText;
        break;
    case ButtonStyle::Primary:
    case ButtonStyle::Danger: {
        bool primary = style == ButtonStyle::Primary;
        Color fill = primary ? (down ? t.accentPressed : gfx_mix(t.accent, t.accentHover, hover))
                             : (down ? t.dangerFillPressed : gfx_mix(t.dangerFill, t.dangerFillHover, hover));
        if (on) drawBezel(p, r, radius, fill, 0, !down);
        ink = symbol = t.onAccent;
        break;
    }
    case ButtonStyle::Normal:
        if (on)
            drawBezel(p, r, radius, down || toggled ? t.controlPressed : gfx_mix(t.control, t.controlHover, hover),
                      t.controlBorder, !down);
        if (toggled) ink = symbol = t.accentText;
        break;
    }
    if (!on) {
        if (style != ButtonStyle::Plain && style != ButtonStyle::Link)
            drawBezel(p, r, radius, t.controlDisabled, t.separator, false);
        ink = symbol = t.textDisabled;
    }
    Font f = (small ? t.caption : t.body).with(Weight::Medium);
    if (title_.empty()) {
        p.icon(icon_, r.centered({iconSize, iconSize}), symbol);
    } else {
        float gap = icon_ ? iconSize + 7 : 0, pad = std::min(small ? 10.0f : 14.0f, std::max(4.0f, (r.w - gap) / 8));
        float w = std::min(std::ceil(f.width(title_)), r.w - 2 * pad - gap), x = (r.w - w - gap) / 2;
        if (icon_) p.icon(icon_, {x, (r.h - iconSize) / 2, iconSize, iconSize}, symbol);
        p.text(title_, {x + gap, 0, w, r.h}, f, ink);
        if (style == ButtonStyle::Link && hot) p.hline(x + gap, std::round(r.h / 2) + 7, w, ink);
    }
    if (focusRingVisible()) p.focusRing(r, radius);
}

void Button::mouseEnter() { fadeHover(this, &hover_, true); }
void Button::mouseLeave() { fadeHover(this, &hover_, false); }
bool Button::mouseDown(const MouseEvent& e)
{
    if (e.button != 1) return false;
    pressed_ = inside_ = true;
    invalidate();
    return true;
}
void Button::mouseDrag(const MouseEvent& e)
{
    bool inside = bounds().contains(e.pos);
    if (inside != inside_) invalidate();
    inside_ = inside;
}
void Button::mouseUp(const MouseEvent& e)
{
    bool hit = pressed_ && bounds().contains(e.pos);
    pressed_ = inside_ = false;
    invalidate();
    if (hit) click();
}
bool Button::keyDown(const KeyEvent& e)
{
    if (!pressKey(e)) return false;
    click();
    return true;
}

}  // namespace mk
