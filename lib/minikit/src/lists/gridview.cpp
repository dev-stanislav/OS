#include <cmath>

#include "../controls/support.h"
#include "../text/unicode.h"
#include "interaction.h"

namespace mk {

namespace {
constexpr float kPadX = 12, kPadY = 14, kGapX = 6, kGapY = 8, kLabelGap = 4, kLabelLine = 16;
}

struct GridView::Impl {
    GridView* v;
    CollectionInput input;
    int count = 0, columns = 1;

    explicit Impl(GridView* view) : v(view), input(view)
    {
        input.rubberBand = true;
        input.title = [this](int i) { return v->item ? v->item(i).title : std::string(); };
        input.picture = [this](int i) { return v->item ? v->item(i).icon : Icon(); };
        input.pageItems = [this] {
            return columns * std::max(1, static_cast<int>(v->bounds().h / (cellHeight() + kGapY)));
        };
        input.neighbour = [this](int from, int key) {
            int to = key == KEY_LEFT ? from - 1 : key == KEY_RIGHT ? from + 1 : key == KEY_UP ? from - columns : from + columns;
            // Down from the last full row goes to the last item.
            if (key == KEY_DOWN && to >= count && from / columns < (count - 1) / columns) to = count - 1;
            return to >= 0 && to < count ? to : -1;
        };
        input.inBand = [this](int i, Rect band) {
            Rect c = cellInContent(i);
            return band.intersects(pictureRect(c)) || band.intersects(labelArea(c));
        };
    }
    float cellHeight() const
    {
        float k = theme().textScale, h = v->iconSize + kLabelGap + 2 * std::ceil(kLabelLine * k) + 2;
        if (v->info) h = v->iconSize + kLabelGap + std::ceil(kLabelLine * k) * 2 + theme().caption.lineHeight() + 2;
        return std::max(v->cell.h, h);
    }
    void update()
    {
        count = v->count ? std::max(0, v->count()) : 0;
        float w = v->bounds().w - 2 * kPadX;
        columns = std::max(1, static_cast<int>((w + kGapX) / (std::max(16.0f, v->cell.w) + kGapX)));
        int rows = (count + columns - 1) / columns;
        input.bar.setGeometry(rows ? static_cast<double>(rows) * (cellHeight() + kGapY) - kGapY + 2 * kPadY : 0, v->bounds());
    }
    Rect cellInContent(int i) const
    {
        float w = (v->bounds().w - 2 * kPadX) / static_cast<float>(columns), width = std::min(w, v->cell.w);
        float x = kPadX + w * static_cast<float>(i % columns) + (w - width) / 2;
        return {std::floor(x), kPadY + static_cast<float>(i / columns) * (cellHeight() + kGapY), width, cellHeight()};
    }
    Rect pictureRect(Rect cell) const
    {
        return {cell.x + std::round((cell.w - v->iconSize) / 2), cell.y, v->iconSize, v->iconSize};
    }
    Rect labelArea(Rect cell) const             // generous, for the pointer
    {
        float y = cell.y + v->iconSize;
        return {cell.x + 8, y, cell.w - 16, 22};
    }
    // The name in one or two lines; the second is shortened in the middle.
    struct Label {
        std::string first, second;
    };
    Label breakTitle(const std::string& title, float width) const
    {
        const Font& f = theme().body;
        std::string shown = utf::clean(title, utf::Breaks::Space);
        if (f.width(shown) <= width) return {std::move(shown), ""};
        gfx_text_line lines[2] = {};
        int n = gfx_text_wrap(f.face(), f.size, shown.data(), static_cast<int>(shown.size()), width, lines, 2);
        if (n < 2) return {std::move(shown), ""};
        size_t rest = static_cast<size_t>(lines[1].start);
        return {shown.substr(static_cast<size_t>(lines[0].start), static_cast<size_t>(lines[0].length)), shown.substr(rest)};
    }

    void paintItem(Painter& p, int index, Rect cell)
    {
        const Theme& t = theme();
        if (!v->item) return;
        Item item = v->item(index);
        bool chosen = input.selected(index), strong = v->focused() || v->editing();
        Rect box = pictureRect(cell);
        if (chosen || index == input.dropTarget()) p.fill(box, 8, v->lightText ? 0x40FFFFFF : t.hover);
        else if (index == input.hot()) p.fill(box, 8, v->lightText ? 0x20FFFFFF : gfx_with_alpha(t.hover, 0.6f));
        if (index == input.dropTarget()) p.stroke(box, 8, 2, t.focusRing);
        if (index == input.current() && v->focusRingVisible()) p.stroke(box, 8, 2, v->lightText ? 0xFFFFFFFF : t.focusRing);
        float margin = std::round(v->iconSize / 16);
        p.save();
        if (item.dimmed) p.opacity(0.5f);
        if (item.thumbnail) {
            // The outline has the shape of the picture, not of its box.
            Rect in = box.inset(margin + 1);
            float w = static_cast<float>(item.thumbnail.width()), h = static_cast<float>(item.thumbnail.height());
            float k = std::min({in.w / std::max(1.0f, w), in.h / std::max(1.0f, h)});
            Rect picture = in.centered({std::max(1.0f, std::round(w * k)), std::max(1.0f, std::round(h * k))});
            p.shadow(picture, 3, 4, 1, 0x30000000);
            p.imageFit(item.thumbnail, picture, 3);
            p.stroke(picture, 3, 1, t.separator);
        } else if (item.icon) {
            Color tint = v->lightText ? 0xFFFFFFFF : t.textSecondary;
            p.icon(item.icon, box.inset(margin), tint);
        }
        if (v->editing() && input.current() == index) {
            p.restore();
            return;                             // the field covers the name
        }
        Color ink = v->lightText ? 0xFFFFFFFF : t.text, pill = 0;
        if (chosen) {
            pill = strong ? t.selection : t.selectionInactive;
            ink = strong ? t.selectionText : t.text;
        }
        if (!v->enabled()) ink = t.textDisabled;
        Label label = breakTitle(item.title, cell.w - 14);
        float line = std::ceil(kLabelLine * t.textScale), y = box.bottom() + kLabelGap;
        std::string info = v->info ? v->info(index) : std::string();
        float widths[2] = {}, h = label.second.empty() ? line : 2 * line;
        int n = label.second.empty() ? 1 : 2;
        for (int i = 0; i < n; i++)
            widths[i] = std::min(cell.w, std::ceil(t.body.width(i ? label.second : label.first)) + 14);
        if (pill) {
            float w = std::max(widths[0], widths[1]);
            p.fill({cell.x + std::round((cell.w - w) / 2), y - 1, w, h + 2}, 5, pill);
        }
        for (int i = 0; i < n; i++) {
            const std::string& text = i ? label.second : label.first;
            Rect r{cell.x + std::round((cell.w - widths[i]) / 2) + 7, y + static_cast<float>(i) * line, widths[i] - 14, line};
            if (v->lightText && !pill)          // reads on every wallpaper
                for (Point o : {Point{0, 1}, Point{0.5f, 1.5f}, Point{-0.5f, 1.5f}})
                    p.text(text, r.offset(o.x, o.y), t.body, 0x60000000, TextAlign::Center, true);
            p.text(text, r, t.body, ink, TextAlign::Center, true);
        }
        if (!info.empty())
            p.text(info, {cell.x, y + h + 1, cell.w, t.caption.lineHeight()}, t.caption,
                   v->lightText ? 0xD0FFFFFF : t.textTertiary, TextAlign::Center);
        p.restore();
    }
};

GridView::GridView() : impl_(std::make_unique<Impl>(this)) {}
GridView::~GridView() = default;

void GridView::reload()
{
    impl_->update();
    impl_->input.prune();
    placeEditor();
    invalidate();
}
int GridView::itemCount() const { return impl_->count; }
std::string GridView::itemText(int index) const { return item ? item(index).title : std::string(); }
Rect GridView::itemRect(int index) const
{
    return impl_->cellInContent(index).offset(0, -static_cast<float>(impl_->input.bar.offset()));
}
int GridView::itemAt(Point p) const
{
    if (!bounds().contains(p)) return -1;
    float w = (bounds().w - 2 * kPadX) / static_cast<float>(impl_->columns);
    double y = p.y - kPadY + impl_->input.bar.offset();
    int column = static_cast<int>(std::floor((p.x - kPadX) / w));
    int row = static_cast<int>(std::floor(y / (impl_->cellHeight() + kGapY)));
    if (column < 0 || column >= impl_->columns || row < 0) return -1;
    int i = row * impl_->columns + column;
    if (i >= impl_->count) return -1;
    // Only picture and name: a drag that starts beside them selects.
    Rect cell = itemRect(i);
    return impl_->pictureRect(cell).contains(p) || impl_->labelArea(cell).contains(p) ? i : -1;
}
void GridView::scrollToItem(int index)
{
    if (index < 0 || index >= impl_->count || bounds().empty()) return;
    Rect r = impl_->cellInContent(index);
    double at = impl_->input.bar.offset();
    if (r.y - kGapY < at) at = index < impl_->columns ? 0 : r.y - kGapY;
    else if (r.bottom() + kGapY > at + bounds().h) at = r.bottom() + kGapY - bounds().h;
    if (impl_->input.bar.scrollTo(at)) impl_->input.scrolled();
}
Size GridView::measure(Size available)
{
    int n = count ? std::max(0, count()) : 0;
    float w = std::min(available.w, 5 * (cell.w + kGapX) - kGapX + 2 * kPadX);
    int across = std::max(1, static_cast<int>((w - 2 * kPadX + kGapX) / (std::max(16.0f, cell.w) + kGapX)));
    float h = static_cast<float>(std::max(1, (n + across - 1) / across)) * (impl_->cellHeight() + kGapY) - kGapY + 2 * kPadY;
    return {w, std::min(h, available.h)};
}
void GridView::arrange()
{
    impl_->update();
    placeEditor();
}
void GridView::paint(Painter& p)
{
    Impl& d = *impl_;
    if (!lightText) p.fill(bounds(), theme().content);
    float row = d.cellHeight() + kGapY;
    int first = std::max(0, static_cast<int>((d.input.bar.offset() - kPadY) / row)) * d.columns;
    for (int i = first; i < d.count; i++) {
        Rect r = itemRect(i);
        if (r.y >= bounds().h) break;
        if (p.visible({r.x - 4, r.y - 4, r.w + 8, r.h + 8})) d.paintItem(p, i, r);
    }
}
void GridView::paintOver(Painter& p) { impl_->input.paintOver(p); }
bool GridView::interceptsAt(Point p) const { return impl_->input.bar.contains(p); }
bool GridView::mouseDown(const MouseEvent& e) { return impl_->input.mouseDown(e); }
void GridView::mouseDrag(const MouseEvent& e) { impl_->input.mouseDrag(e); }
void GridView::mouseUp(const MouseEvent& e) { impl_->input.mouseUp(e); }
void GridView::mouseMove(const MouseEvent& e) { impl_->input.mouseMove(e); }
void GridView::mouseLeave() { impl_->input.mouseLeave(); }
bool GridView::scroll(const ScrollEvent& e) { return impl_->input.scroll(e); }
bool GridView::keyDown(const KeyEvent& e) { return impl_->input.keyDown(e); }
bool GridView::contextMenuAt(Point p) { return impl_->input.contextMenuAt(p) || View::contextMenuAt(p); }
int GridView::dragOver(const DragEvent& e) { return impl_->input.dragOver(e); }
void GridView::dragLeave() { impl_->input.dragLeave(); }
int GridView::dropped(const DragEvent& e) { return impl_->input.dropped(e); }
Rect GridView::editRect(int index) const
{
    Rect r = itemRect(index);
    return {r.x, r.y + iconSize + kLabelGap - 2, r.w, 22};
}

}  // namespace mk
