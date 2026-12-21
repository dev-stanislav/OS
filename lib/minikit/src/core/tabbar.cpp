#include <minikit/containers.h>

#include <cmath>

#include "loop.h"
#include "theme.h"

namespace mk {

static constexpr float outer = 4, sideMargin = 8, inset = 2, tabHeight = 26, addWidth = 30;
static constexpr float closeArea = 22, maxTab = 220;

int TabBar::addTab(std::string title, Icon icon)
{
    Tab tab;
    tab.title = std::move(title);
    tab.icon = std::move(icon);
    tab.id = nextId_++;
    tabs_.push_back(std::move(tab));
    if (!selected_) selected_ = tabs_.back().id;
    relayout();
    invalidate();
    return tabs_.back().id;
}
void TabBar::removeTab(int id)
{
    for (size_t i = 0; i < tabs_.size(); i++) {
        if (tabs_[i].id != id) continue;
        tabs_.erase(tabs_.begin() + static_cast<ptrdiff_t>(i));
        hot_ = pressed_ = 0;
        dragging_ = false;
        if (selected_ == id) {
            selected_ = 0;
            if (!tabs_.empty()) select(tabs_[std::min(i, tabs_.size() - 1)].id);
        }
        break;
    }
    relayout();
    invalidate();
}
void TabBar::updateTab(int id, std::string title, bool modified)
{
    for (Tab& t : tabs_)
        if (t.id == id) t.title = std::move(title), t.modified = modified;
    invalidate();
}
void TabBar::select(int id)
{
    if (id == selected_) return;
    for (const Tab& t : tabs_)
        if (t.id == id) {
            selected_ = id;
            invalidate();
            if (onSelect) onSelect(id);
            return;
        }
}

Size TabBar::measure(Size available)
{
    if (hideWhenSingle && tabs_.size() < 2) return {available.w >= 1e6f ? 0 : available.w, 0};
    float natural = 2 * sideMargin + static_cast<float>(tabs_.size()) * 160 + addWidth;
    return {available.w >= 1e6f ? natural : available.w, tabHeight + 2 * inset + 2 * outer};
}

Rect TabBar::tabRect(size_t i) const
{
    float width = bounds().w - 2 * sideMargin - 2 * inset - (showAddButton ? addWidth : 0);
    float each = tabs_.empty() ? 0 : std::min(maxTab, width / static_cast<float>(tabs_.size()));
    float x = sideMargin + inset + static_cast<float>(i) * each;
    return {snapToPixel(x), outer + inset, snapToPixel(x + each) - snapToPixel(x), tabHeight};
}
Rect TabBar::addRect() const
{
    if (!showAddButton) return {};
    return {bounds().w - sideMargin - inset - addWidth, outer + inset, addWidth, tabHeight};
}
int TabBar::hit(Point p, bool* close) const
{
    *close = false;
    if (addRect().contains(p)) return -1;
    for (size_t i = 0; i < tabs_.size(); i++) {
        Rect r = tabRect(i);
        if (!r.contains(p)) continue;
        *close = p.x < r.x + closeArea && r.w > 60;
        return tabs_[i].id;
    }
    return 0;
}

void TabBar::paint(Painter& p)
{
    if (bounds().h <= 0) return;
    const Theme& t = theme();
    p.fill({sideMargin, outer, bounds().w - 2 * sideMargin, tabHeight + 2 * inset}, 8, t.track);
    auto draw = [&](size_t i, Rect r) {
        const Tab& tab = tabs_[i];
        bool on = tab.id == selected_, hot = tab.id == hot_;
        if (on) {
            p.shadow(r, 6, 2, 1, gfx_with_alpha(t.shadow, 0.4f));
            p.fill(r, 6, t.segment);
            if (t.highContrast) p.stroke(r, 6, 1, t.text);
        } else if (hot) {
            p.fill(r, 6, t.hover);
        } else if (i > 0 && tabs_[i - 1].id != selected_ && tabs_[i - 1].id != hot_) {
            p.vline(r.x, r.y + 6, r.h - 12, t.separator);
        }
        Rect button = {r.x + 4, r.y + (r.h - 18) / 2, 18, 18};
        bool roomy = r.w > 60;
        if (roomy && (hot || (on && !tab.modified))) {
            if (hot && hotClose_) p.fill(button, 5, pressedClose_ ? t.pressed : t.hover);
            p.icon("symbols/close", button.inset(3), hot && hotClose_ ? t.text : t.textTertiary);
        } else if (roomy && tab.modified) {
            p.circle(button.center(), 3.5f, on ? t.text : t.textSecondary);
        }
        float left = roomy ? closeArea : 6;
        Rect area = r.inset({left, 0, left, 0});
        const Font font = on ? t.body.with(Weight::Medium) : t.body;
        float width = std::min(font.width(tab.title), area.w - (tab.icon ? 20 : 0));
        float x = area.x + (area.w - width - (tab.icon ? 20 : 0)) / 2;
        if (tab.icon && area.w > 24) {
            p.icon(tab.icon, {x, r.y + (r.h - 16) / 2, 16, 16}, on ? t.textSecondary : t.textTertiary);
            x += 20;
        }
        p.text(tab.title, {x, r.y, width + 1, r.h}, font, on ? t.text : t.textSecondary);
    };
    size_t moving = tabs_.size();
    for (size_t i = 0; i < tabs_.size(); i++) {
        if (dragging_ && tabs_[i].id == pressed_) moving = i;
        else draw(i, tabRect(i));
    }
    if (moving < tabs_.size()) {        // the dragged one is on top
        Rect r = tabRect(moving);
        float low = sideMargin + inset, high = tabRect(tabs_.size() - 1).x;
        r.x = std::clamp(dragX_ - grab_, low, high);
        draw(moving, r);
    }
    if (showAddButton) {
        Rect r = addRect();
        if (hot_ == -1) p.fill(r, 6, pressed_ == -1 ? t.pressed : t.hover);
        p.icon("symbols/plus", r.centered({14, 14}), t.textSecondary);
    }
}

bool TabBar::mouseDown(const MouseEvent& e)
{
    bool close;
    int id = hit(e.pos, &close);
    if (!id || (e.button != 1 && e.button != 3)) return false;
    if (e.button == 3) {                // middle click closes, as in browsers
        if (id > 0 && onClose) onClose(id);
        return true;
    }
    pressed_ = id;
    pressedClose_ = close;
    dragX_ = e.pos.x;
    dragging_ = false;
    for (size_t i = 0; i < tabs_.size(); i++)
        if (tabs_[i].id == id) grab_ = e.pos.x - tabRect(i).x;
    if (id > 0 && !close) select(id);
    invalidate();
    return true;
}
void TabBar::mouseDrag(const MouseEvent& e)
{
    if (pressed_ <= 0 || pressedClose_ || tabs_.size() < 2) return;
    if (!dragging_ && std::fabs(e.pos.x - dragX_) < 5) return;
    dragging_ = true;
    dragX_ = e.pos.x;
    size_t at = 0;
    while (at < tabs_.size() && tabs_[at].id != pressed_) at++;
    if (at == tabs_.size()) return;
    float center = dragX_ - grab_ + tabRect(at).w / 2;
    bool moved = false;
    while (at > 0 && center < tabRect(at - 1).center().x) std::swap(tabs_[at], tabs_[at - 1]), at--, moved = true;
    while (at + 1 < tabs_.size() && center > tabRect(at + 1).center().x)
        std::swap(tabs_[at], tabs_[at + 1]), at++, moved = true;
    invalidate();
    if (moved && onReorder) onReorder();
}
void TabBar::mouseUp(const MouseEvent& e)
{
    bool close;
    int id = hit(e.pos, &close), was = pressed_;
    bool wasClose = pressedClose_;
    pressed_ = 0;
    pressedClose_ = dragging_ = false;
    invalidate();
    if (id != was) return;
    if (id == -1 && onAdd) onAdd();
    else if (id > 0 && wasClose && close && onClose) onClose(id);
}
void TabBar::mouseMove(const MouseEvent& e)
{
    bool close;
    int id = hit(e.pos, &close);
    if (id == hot_ && close == hotClose_) return;
    hot_ = id;
    hotClose_ = close;
    invalidate();
}
void TabBar::mouseLeave()
{
    hot_ = 0;
    hotClose_ = false;
    invalidate();
}

}  // namespace mk
