#include <cmath>

#include "../controls/support.h"
#include "interaction.h"

namespace mk {

namespace {
constexpr float kInset = 4, kSidebarInset = 8, kPadding = 10, kGap = 9;
}

struct ListView::Impl {
    ListView* v;
    CollectionInput input;
    std::vector<ListItem> items;
    // Rows have one height, except headings.  tops[i] is only filled when
    // there are any; an offset is then found by binary search.
    std::vector<double> tops;
    float row = 28;
    bool subtitles = false, headers = false;

    explicit Impl(ListView* view) : v(view), input(view)
    {
        input.selectable = [this](int i) {
            if (custom()) return true;
            const ListItem& item = items[static_cast<size_t>(i)];
            return item.enabled && !item.header;
        };
        input.title = [this](int i) { return custom() ? std::string() : items[static_cast<size_t>(i)].title; };
        input.picture = [this](int i) { return custom() ? Icon() : items[static_cast<size_t>(i)].icon; };
        input.pageItems = [this] { return static_cast<int>(v->bounds().h / row) - 1; };
    }
    bool custom() const { return static_cast<bool>(v->count); }
    int count() const { return custom() ? std::max(0, v->count()) : static_cast<int>(items.size()); }
    float inset() const { return v->sidebar ? kSidebarInset : kInset; }
    float headerHeight(int i) const { return i == 0 && v->sidebar ? 24 : 32; }

    void update()
    {
        const Theme& t = theme();
        row = v->rowHeight > 0 ? v->rowHeight : subtitles ? std::max(44.0f, t.body.lineHeight() + t.caption.lineHeight() + 12)
                                                           : t.rowHeight;
        tops.clear();
        if (headers && !custom()) {
            double y = 0;
            tops.reserve(items.size() + 1);
            for (size_t i = 0; i < items.size(); i++) {
                tops.push_back(y);
                y += items[i].header ? headerHeight(static_cast<int>(i)) : row;
            }
            tops.push_back(y);
        }
        input.bar.setGeometry(contentHeight() + 2 * inset(), v->bounds());
    }
    double top(int i) const { return tops.empty() ? static_cast<double>(i) * row : tops[static_cast<size_t>(i)]; }
    double contentHeight() const { return top(count()); }
    int rowAt(double y) const                   // unclamped
    {
        if (tops.empty()) return static_cast<int>(std::floor(y / row));
        return static_cast<int>(std::upper_bound(tops.begin(), tops.end(), y) - tops.begin()) - 1;
    }
    double toContent(float y) const { return static_cast<double>(y) - inset() + input.bar.offset(); }

    void drawItem(Painter& p, int index, Rect r)
    {
        const Theme& t = theme();
        const ListItem& item = items[static_cast<size_t>(index)];
        if (item.header) {
            float h = t.caption.lineHeight();
            p.text(item.title, {r.x + kPadding, r.bottom() - h - 5, r.w - 2 * kPadding, h}, t.caption.with(Weight::SemiBold),
                   t.textTertiary);
            return;
        }
        Color ink = input.paintRow(p, index, r, v->sidebar ? 7 : 6, v->sidebar);
        bool chosen = ink != t.text, on = item.enabled && v->enabled();
        Color second = chosen ? gfx_with_alpha(ink, 0.8f) : t.textSecondary;
        if (!on) ink = second = t.textDisabled;
        float x = r.x + kPadding, right = r.right() - kPadding;
        if (item.icon) {
            float s = v->iconSize;
            Color tint = chosen || !on ? ink : v->sidebar ? t.accentText : t.textSecondary;
            // Pictures have a margin of their own, symbols do not.
            bool symbol = item.icon.symbol();
            float size = symbol && v->iconSize == 18 ? 16 : s;
            p.icon(item.icon, Rect{x, r.y, s, r.h}.centered({size, size}), tint);
            x += s + kGap;
        }
        if (!item.badge.empty()) {
            Font f = t.caption.with(Weight::SemiBold);
            float w = std::max(18.0f, std::ceil(f.width(item.badge)) + 10);
            Rect b{right - w, r.y + std::round((r.h - 18) / 2), w, 18};
            p.fill(b, 9, chosen ? gfx_with_alpha(ink, 0.22f) : t.track);
            p.text(item.badge, b, f, chosen ? ink : second, TextAlign::Center);
            right = b.x - 8;
        }
        if (!item.detail.empty()) {
            float w = std::min(std::ceil(t.caption.width(item.detail)), (right - x) * 0.6f);
            p.text(item.detail, {right - w, r.y, w, r.h}, t.caption, second, TextAlign::Right);
            right -= w + 10;
        }
        Font title = v->sidebar && input.selected(index) ? t.body.with(Weight::Medium) : t.body;
        if (item.subtitle.empty()) {
            p.text(item.title, {x, r.y, right - x, r.h}, title, ink);
        } else {
            float a = t.body.lineHeight(), b = t.caption.lineHeight(), y = r.y + std::round((r.h - a - b - 1) / 2);
            p.text(item.title, {x, y, right - x, a}, title, ink);
            p.text(item.subtitle, {x, y + a + 1, right - x, b}, t.caption, second);
        }
    }
};

ListView::ListView() : impl_(std::make_unique<Impl>(this)) {}
ListView::~ListView() = default;

void ListView::setItems(std::vector<ListItem> items)
{
    impl_->items = std::move(items);
    impl_->subtitles = impl_->headers = false;
    for (const ListItem& i : impl_->items) {
        impl_->subtitles |= !i.subtitle.empty();
        impl_->headers |= i.header;
    }
    reload();
}
const std::vector<ListItem>& ListView::items() const { return impl_->items; }
void ListView::reload()
{
    impl_->input.prune();
    impl_->update();
    placeEditor();
    relayout();
    invalidate();
}
int ListView::itemCount() const { return impl_->count(); }
std::string ListView::itemText(int index) const
{
    if (impl_->custom()) return searchText ? searchText(index) : std::string();
    const ListItem& item = impl_->items[static_cast<size_t>(index)];
    std::string text = item.title;
    for (const std::string* more : {&item.subtitle, &item.detail, &item.badge})
        if (!more->empty()) text += "\t" + *more;
    return text;
}
Rect ListView::itemRect(int index) const
{
    float pad = impl_->inset();
    double y = impl_->top(index), next = impl_->top(index + 1);
    return {pad, static_cast<float>(y - impl_->input.bar.offset()) + pad, bounds().w - 2 * pad, static_cast<float>(next - y)};
}
int ListView::itemAt(Point p) const
{
    if (!bounds().contains(p)) return -1;
    double y = impl_->toContent(p.y);
    int i = y < 0 ? -1 : impl_->rowAt(y);
    return i < impl_->count() ? i : -1;
}
void ListView::scrollToItem(int index)
{
    if (index < 0 || index >= itemCount() || bounds().empty()) return;
    double y = impl_->top(index), h = impl_->top(index + 1) - y, at = impl_->input.bar.offset();
    float view = bounds().h - 2 * impl_->inset();
    // A heading above the first item of a group comes into view with it.
    if (index > 0 && !impl_->custom() && impl_->items[static_cast<size_t>(index) - 1].header && y < at + impl_->row)
        h += y - impl_->top(index - 1), y = impl_->top(index - 1);
    if (y < at) at = y;
    else if (y + h > at + view) at = y + h - view;
    if (impl_->input.bar.scrollTo(at)) impl_->input.scrolled();
}

Size ListView::measure(Size available)
{
    impl_->update();
    float h = static_cast<float>(std::min(impl_->contentHeight(), 1e6)) + 2 * impl_->inset();
    return {std::min(available.w, 220.0f), std::min(h, available.h)};
}
void ListView::arrange()
{
    impl_->update();
    placeEditor();
}
void ListView::paint(Painter& p)
{
    const Theme& t = theme();
    if (!sidebar) p.fill(bounds(), t.content);
    Impl& d = *impl_;
    int n = d.count();
    for (int i = std::max(0, d.rowAt(d.toContent(0) - 0)); i < n; i++) {
        Rect r = itemRect(i);
        if (r.y >= bounds().h) break;
        if (!p.visible(r)) continue;
        bool chosen = d.input.selected(i), before = i > 0 && d.input.selected(i - 1);
        if (alternate && (i & 1) && !chosen) p.fill(r, 6, t.rowAlternate);
        if (separators && i > 0 && !chosen && !before) p.hline(r.x + kPadding, r.y, r.w - 2 * kPadding, t.separator);
        if (d.custom()) {
            d.input.paintRow(p, i, r, 6);
            if (drawRow) {
                p.save();
                drawRow(p, i, r, chosen, focused() || editing());
                p.restore();
            }
        } else {
            d.drawItem(p, i, r);
        }
    }
}
void ListView::paintOver(Painter& p) { impl_->input.paintOver(p); }
bool ListView::interceptsAt(Point p) const { return impl_->input.bar.contains(p); }
bool ListView::mouseDown(const MouseEvent& e) { return impl_->input.mouseDown(e); }
void ListView::mouseDrag(const MouseEvent& e) { impl_->input.mouseDrag(e); }
void ListView::mouseUp(const MouseEvent& e) { impl_->input.mouseUp(e); }
void ListView::mouseMove(const MouseEvent& e) { impl_->input.mouseMove(e); }
void ListView::mouseLeave() { impl_->input.mouseLeave(); }
bool ListView::scroll(const ScrollEvent& e) { return impl_->input.scroll(e); }
bool ListView::keyDown(const KeyEvent& e) { return impl_->input.keyDown(e); }
bool ListView::contextMenuAt(Point p) { return impl_->input.contextMenuAt(p) || View::contextMenuAt(p); }
int ListView::dragOver(const DragEvent& e) { return impl_->input.dragOver(e); }
void ListView::dragLeave() { impl_->input.dragLeave(); }
int ListView::dropped(const DragEvent& e) { return impl_->input.dropped(e); }
Rect ListView::editRect(int index) const
{
    Rect r = itemRect(index);
    float left = kPadding - 3;
    if (!impl_->custom() && impl_->items[static_cast<size_t>(index)].icon) left += iconSize + kGap;
    return {r.x + left, r.y, r.w - left - 4, r.h};
}

}  // namespace mk
