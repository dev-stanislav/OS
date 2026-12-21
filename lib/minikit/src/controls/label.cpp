#include "../text/unicode.h"
#include "support.h"

namespace mk {

Label::Label(std::string text, Font font, Color color)
    : text_(std::move(text)), font_(font), color_(0), fontScale_(theme().textScale)
{
    setColor(color);
}
void Label::setText(std::string text)
{
    if (text == text_) return;
    text_ = std::move(text);
    caret_ = anchor_ = 0;
    relayout();
    invalidate();
}
void Label::setColor(Color c)
{
    // Remember which role of the theme it is, to follow a change of the theme.
    static constexpr Color Theme::*roles[] = {
        &Theme::text, &Theme::textSecondary, &Theme::textTertiary, &Theme::textDisabled, &Theme::accentText,
        &Theme::danger, &Theme::warning, &Theme::success, &Theme::onAccent, &Theme::accent};
    role_ = nullptr;
    for (auto role : roles)
        if (c && !role_ && theme().*role == c) role_ = role;
    color_ = c;
    invalidate();
}
void Label::setFont(Font f)
{
    font_ = f;
    fontScale_ = theme().textScale;
    relayout();
    invalidate();
}
void Label::themeChanged()
{
    font_.size *= theme().textScale / fontScale_;
    fontScale_ = theme().textScale;
    if (role_) color_ = theme().*role_;
    View::themeChanged();
}

Size Label::measure(Size available)
{
    Size s = textSize(text_, font_, wrap ? available.w : 0);
    s.w = std::min(std::ceil(s.w), available.w);
    if (maxLines > 0) s.h = std::min(s.h, static_cast<float>(maxLines) * font_.lineHeight());
    return s;
}
std::vector<gfx_text_line> Label::lines() const
{
    int n = static_cast<int>(text_.size());
    float width = wrap ? bounds().w + 0.75f : 1e6f;
    std::vector<gfx_text_line> all(16);
    int count = gfx_text_wrap(font_.face(), font_.size, text_.data(), n, width, all.data(), 16);
    if (count > 16) {
        all.resize(static_cast<size_t>(count));
        gfx_text_wrap(font_.face(), font_.size, text_.data(), n, width, all.data(), count);
    }
    all.resize(static_cast<size_t>(std::max(count, 0)));
    if (maxLines > 0 && count > maxLines) all.resize(static_cast<size_t>(maxLines));
    return all;
}
float Label::lineX(float width) const
{
    if (align == TextAlign::Left || width > bounds().w) return 0;
    return align == TextAlign::Center ? (bounds().w - width) / 2 : bounds().w - width;
}
void Label::paint(Painter& p)
{
    const Theme& t = theme();
    Color c = !enabled() ? t.textDisabled : color_ ? color_ : secondary ? t.textSecondary : t.text;
    if (selectable && caret_ != anchor_) {
        int a = std::min(caret_, anchor_), b = std::max(caret_, anchor_), row = 0;
        float h = font_.lineHeight(), top = boxed() ? 0 : (bounds().h - h) / 2;
        for (const gfx_text_line& l : lines()) {
            int from = std::max(a, l.start), to = std::min(b, l.start + l.length);
            if (from < to) {
                float x = lineX(l.width);
                float x0 = gfx_text_x_at(font_.face(), font_.size, text_.data() + l.start, l.length, from - l.start);
                float x1 = gfx_text_x_at(font_.face(), font_.size, text_.data() + l.start, l.length, to - l.start);
                p.fill({x + x0, top + static_cast<float>(row) * h, std::min(x1, bounds().w) - x0, h},
                       focused() ? t.textSelection : t.selectionInactive);
            }
            row++;
        }
    }
    if (boxed()) p.textBox(text_, bounds(), font_, c, align, maxLines);
    else p.text(text_, bounds(), font_, c, align, middleEllipsis);
}

// --- Selecting with the mouse -----------------------------------------------------
int Label::offsetAt(Point p) const
{
    float h = font_.lineHeight(), top = boxed() ? 0 : (bounds().h - h) / 2;
    std::vector<gfx_text_line> all = lines();
    if (all.empty()) return 0;
    int row = std::clamp(static_cast<int>(std::floor((p.y - top) / h)), 0, static_cast<int>(all.size()) - 1);
    const gfx_text_line& l = all[static_cast<size_t>(row)];
    int at = gfx_text_index_at(font_.face(), font_.size, text_.data() + l.start, l.length, p.x - lineX(l.width));
    return static_cast<int>(utf::graphemeStart(text_, static_cast<size_t>(l.start + at)));
}
bool Label::mouseDown(const MouseEvent& e)
{
    if (!selectable || e.button != 1) return false;
    focus();
    int at = offsetAt(e.pos);
    clicks_ = (e.clicks - 1) % 3 + 1;
    caret_ = at;
    if (!e.mods.shift) anchor_ = at;
    if (clicks_ == 2) {
        size_t a, b;
        utf::wordAt(text_, static_cast<size_t>(at), &a, &b);
        anchor_ = wordStart_ = static_cast<int>(a);
        caret_ = wordEnd_ = static_cast<int>(b);
    } else if (clicks_ == 3) {
        anchor_ = 0;
        caret_ = static_cast<int>(text_.size());
    }
    invalidate();
    return true;
}
void Label::mouseDrag(const MouseEvent& e)
{
    if (!selectable || clicks_ == 3) return;
    int at = offsetAt(e.pos);
    if (clicks_ == 2) {
        size_t a, b;
        utf::wordAt(text_, static_cast<size_t>(at), &a, &b);
        bool before = static_cast<int>(a) < wordStart_;
        anchor_ = before ? wordEnd_ : wordStart_;
        at = before ? static_cast<int>(a) : std::max(wordEnd_, static_cast<int>(b));
    }
    caret_ = at;
    invalidate();
}
void Label::copy() const
{
    int a = std::min(caret_, anchor_), b = std::max(caret_, anchor_);
    // Nothing selected: the whole text, that is what one wants from a label.
    clipboard::setText(a == b ? text_ : text_.substr(static_cast<size_t>(a), static_cast<size_t>(b - a)));
}
bool Label::keyDown(const KeyEvent& e)
{
    if (!selectable || !e.mods.ctrl || e.mods.alt || e.mods.super || e.mods.shift) return false;
    if (e.base == 'c') {
        copy();
        return true;
    }
    if (e.base != 'a') return false;
    anchor_ = 0;
    caret_ = static_cast<int>(text_.size());
    invalidate();
    return true;
}
bool Label::contextMenuAt(Point p)
{
    if (contextMenu || !selectable) return View::contextMenuAt(p);
    focus();
    Menu({MenuItem(tr("Copy"), [this] { copy(); }, "Ctrl+C", "symbols/copy")}).popup(this, p);
    return true;
}
void Label::focusChanged(bool focused)
{
    if (!focused && window() && window()->isActive()) caret_ = anchor_;
    invalidate();
}

}  // namespace mk
