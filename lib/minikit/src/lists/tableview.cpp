#include <cmath>

#include "../controls/support.h"
#include "interaction.h"

namespace mk {

namespace {
constexpr float kInset = 4, kPadding = 10, kGap = 8, kIndent = 16, kArrow = 16, kGrip = 4;
}

struct TableView::Impl {
    TableView* v;
    CollectionInput input;
    Scroller barH;
    std::vector<Column> columns;
    std::vector<float> widths;                  // as laid out, with `grow` columns
    int sort = -1;
    bool ascending = true;
    int rows = 0;
    // Header.
    int resizing = -1, pressed = -1, hot = -1;
    float grab = 0;

    explicit Impl(TableView* view) : v(view), input(view), barH(view, Axis::Horizontal)
    {
        input.title = [this](int i) { return v->text ? v->text(i, 0) : std::string(); };
        input.picture = [this](int i) { return v->icon ? v->icon(i, 0) : Icon(); };
        input.pageItems = [this] { return static_cast<int>(body().h / rowHeight()) - 1; };
        barH.onScroll = [this] { input.scrolled(); };
    }
    float rowHeight() const { return theme().rowHeight; }
    float headerHeight() const { return v->showHeader ? std::max(26.0f, theme().caption.lineHeight() + 12) : 0; }
    Rect body() const
    {
        float h = headerHeight();
        return {0, h, v->bounds().w, std::max(0.0f, v->bounds().h - h)};
    }
    void update()
    {
        rows = v->count ? std::max(0, v->count()) : 0;
        float all = 2 * kInset, grow = 0;
        widths.clear();
        for (const Column& c : columns) {
            widths.push_back(std::max(c.width, c.minWidth));
            all += widths.back();
            grow += c.grow ? 1 : 0;
        }
        float rest = v->bounds().w - all;
        for (size_t i = 0; i < columns.size() && rest > 0; i++)
            if (columns[i].grow) widths[i] += std::floor(rest / grow);
        input.bar.setGeometry(static_cast<double>(rows) * rowHeight() + 2 * kInset, body());
        barH.setGeometry(all, body());
        // `rest` that was given away is not content.
        if (rest > 0) barH.setGeometry(0, body());
    }
    float columnX(int column) const             // in the view
    {
        float x = kInset - static_cast<float>(barH.offset());
        for (int i = 0; i < column; i++) x += widths[static_cast<size_t>(i)];
        return x;
    }
    float total() const { return columnX(static_cast<int>(widths.size())) - columnX(0); }
    int borderAt(Point p) const                 // the column whose right edge is here
    {
        if (p.y < 0 || p.y >= headerHeight()) return -1;
        float x = columnX(0);
        int found = -1;
        for (size_t i = 0; i < widths.size(); i++) {
            x += widths[i];
            if (std::fabs(p.x - x) <= kGrip) found = static_cast<int>(i);
        }
        return found;
    }
    int columnAt(Point p) const
    {
        if (p.y < 0 || p.y >= headerHeight()) return -1;
        float x = columnX(0);
        for (size_t i = 0; i < widths.size(); i++) {
            if (p.x >= x && p.x < x + widths[i]) return static_cast<int>(i);
            x += widths[i];
        }
        return -1;
    }
    bool sortable(int column) const
    {
        return column >= 0 && column < static_cast<int>(columns.size()) && columns[static_cast<size_t>(column)].sortable &&
               v->onSort;
    }
    int expandable(int row) const { return v->expandable ? v->expandable(row) : 0; }
    // Where the text of a cell may start: behind indentation, triangle, icon.
    float contentLeft(int row, int column) const
    {
        float x = kPadding;
        if (column == 0 && v->expandable) x = 4 + (v->level ? static_cast<float>(v->level(row)) * kIndent : 0) + kArrow + 2;
        return x;
    }
    Rect arrow(int row) const
    {
        Rect r = v->itemRect(row);
        return {columnX(0) + contentLeft(row, 0) - kArrow - 2, r.y, kArrow, r.h};
    }
    bool toggle(int row, bool open)
    {
        int state = expandable(row);
        if (!v->onToggle || state != (open ? 1 : 2)) return false;
        v->onToggle(row);
        return true;
    }
    // Double click on a border: as wide as what can be seen in the column.
    void fit(int column)
    {
        const Theme& t = theme();
        Column& c = columns[static_cast<size_t>(column)];
        float w = t.caption.with(Weight::SemiBold).width(c.title) + 2 * kPadding + 14;
        int first = std::max(0, static_cast<int>(input.bar.offset() / rowHeight()));
        int last = std::min(rows, first + static_cast<int>(body().h / rowHeight()) + 2);
        for (int i = first; i < last && v->text; i++) {
            float x = contentLeft(i, column) + kPadding;
            if (v->icon && v->icon(i, column)) x += v->iconSize + kGap;
            w = std::max(w, x + t.body.width(v->text(i, column)));
        }
        c.width = std::max(c.minWidth, std::ceil(w));
    }

    void paintHeader(Painter& p)
    {
        const Theme& t = theme();
        Rect r{0, 0, v->bounds().w, headerHeight()};
        if (r.empty() || !p.visible(r)) return;
        p.fill(r, t.window);
        Font f = t.caption.with(Weight::SemiBold);
        for (size_t i = 0; i < columns.size(); i++) {
            int n = static_cast<int>(i);
            Rect c{columnX(n), 0, widths[i], r.h};
            if (sortable(n) && (hot == n || pressed == n) && resizing < 0)
                p.fill({c.x, 2, c.w, c.h - 5}, 5, pressed == n ? t.pressed : t.hover);
            Rect text = c.inset(Insets(kPadding, 0));
            bool sorted = n == sort;
            TextAlign align = columns[i].align;
            if (sorted) {
                float width = std::min(f.width(columns[i].title), text.w - 14);
                float x = align == TextAlign::Right ? text.right() - 11 : text.x + width + 4;
                if (align == TextAlign::Center) x = text.x + (text.w + width) / 2 + 2;
                p.icon(ascending ? "symbols/chevron-up" : "symbols/chevron-down", {x, (r.h - 11) / 2, 11, 11}, t.textSecondary);
                text.w -= 14;
            }
            p.text(columns[i].title, text, f, sorted ? t.text : t.textSecondary, align);
            p.vline(c.right() - 1, 6, r.h - 12, t.separator);
        }
        p.hline(0, r.h - 1, r.w, t.separator);
    }
    void paintRow(Painter& p, int row, Rect r)
    {
        const Theme& t = theme();
        if (v->alternate && (row & 1)) p.fill(r, 6, t.rowAlternate);
        Color ink = input.paintRow(p, row, r, 6);
        bool chosen = ink != t.text;
        if (!v->enabled()) ink = t.textDisabled;
        for (size_t i = 0; i < columns.size(); i++) {
            int column = static_cast<int>(i);
            Rect c{columnX(column), r.y, widths[i], r.h};
            if (c.right() <= 0 || c.x >= v->bounds().w || !p.visible(c)) continue;
            float left = contentLeft(row, column);
            if (column == 0) {
                if (int state = expandable(row))
                    p.icon(state == 2 ? "symbols/chevron-down" : "symbols/chevron-right", arrow(row).centered({12, 12}),
                           chosen ? ink : t.textSecondary);
            }
            if (v->drawCell) {
                p.save();
                p.clip(c);
                v->drawCell(p, row, column, c, input.selected(row));
                p.restore();
                continue;
            }
            if (v->icon) {
                if (Icon icon = v->icon(row, column)) {
                    float s = icon.symbol() ? 16 : v->iconSize;
                    p.icon(icon, Rect{c.x + left, c.y, v->iconSize, c.h}.centered({s, s}), chosen ? ink : t.textSecondary);
                    left += v->iconSize + kGap;
                }
            }
            Color color = chosen ? (column ? gfx_with_alpha(ink, 0.85f) : ink) : column ? t.textSecondary : ink;
            if (!chosen && v->color)
                if (Color own = v->color(row, column)) color = own;
            if (!v->enabled()) color = t.textDisabled;
            if (v->text)
                p.text(v->text(row, column), {c.x + left, c.y, c.w - left - kPadding, c.h}, t.body, color, columns[i].align);
        }
    }
};

TableView::TableView() : impl_(std::make_unique<Impl>(this)) {}
TableView::~TableView() = default;

void TableView::setColumns(std::vector<Column> columns)
{
    impl_->columns = std::move(columns);
    if (impl_->sort >= static_cast<int>(impl_->columns.size())) impl_->sort = -1;
    impl_->update();
    invalidate();
}
int TableView::sortColumn() const { return impl_->sort; }
bool TableView::sortAscending() const { return impl_->ascending; }
void TableView::setSort(int column, bool ascending)
{
    impl_->sort = column;
    impl_->ascending = ascending;
    invalidate();
}
void TableView::reload()
{
    impl_->update();
    impl_->input.prune();
    placeEditor();
    invalidate();
}
int TableView::itemCount() const { return impl_->rows; }
std::string TableView::itemText(int index) const
{
    std::string line;
    for (size_t c = 0; text && c < impl_->columns.size(); c++)
        line += (c ? "\t" : "") + text(index, static_cast<int>(c));
    return line;
}
std::vector<View::Part> TableView::accessibleParts() const
{
    std::vector<Part> parts;
    for (size_t c = 0; showHeader && c < impl_->widths.size() && c < impl_->columns.size(); c++) {
        int column = static_cast<int>(c);
        parts.push_back({"column", impl_->columns[c].title, {impl_->columnX(column), 0, impl_->widths[c], impl_->headerHeight()},
                         column == impl_->sort, impl_->sortable(column)});
    }
    for (Part& row : Collection::accessibleParts()) parts.push_back(std::move(row));
    return parts;
}
Rect TableView::itemRect(int index) const
{
    float h = impl_->rowHeight();
    double y = static_cast<double>(index) * h - impl_->input.bar.offset();
    return {kInset - static_cast<float>(impl_->barH.offset()), static_cast<float>(y) + impl_->headerHeight() + kInset,
            std::max(impl_->total(), bounds().w - 2 * kInset), h};
}
int TableView::itemAt(Point p) const
{
    if (!impl_->body().contains(p)) return -1;
    double y = static_cast<double>(p.y - impl_->headerHeight() - kInset) + impl_->input.bar.offset();
    int i = y < 0 ? -1 : static_cast<int>(y / impl_->rowHeight());
    return i < impl_->rows ? i : -1;
}
void TableView::scrollToItem(int index)
{
    if (index < 0 || index >= impl_->rows || bounds().empty()) return;
    float h = impl_->rowHeight(), view = impl_->body().h - 2 * kInset;
    double y = static_cast<double>(index) * h, at = impl_->input.bar.offset();
    if (y < at) at = y;
    else if (y + h > at + view) at = y + h - view;
    if (impl_->input.bar.scrollTo(at)) impl_->input.scrolled();
}
Size TableView::measure(Size available)
{
    impl_->update();
    float w = 2 * kInset;
    for (const Column& c : impl_->columns) w += std::max(c.width, c.minWidth);
    float h = impl_->headerHeight() + 2 * kInset + static_cast<float>(std::clamp(impl_->rows, 3, 12)) * impl_->rowHeight();
    return {std::min(available.w, w), std::min(available.h, h)};
}
void TableView::arrange()
{
    impl_->update();
    placeEditor();
}
void TableView::paint(Painter& p)
{
    Impl& d = *impl_;
    p.fill(bounds(), theme().content);
    p.save();
    p.clip(d.body());
    int first = std::max(0, static_cast<int>((d.input.bar.offset() - kInset) / d.rowHeight()));
    for (int i = first; i < d.rows; i++) {
        Rect r = itemRect(i);
        if (r.y >= bounds().h) break;
        if (p.visible(r)) d.paintRow(p, i, r);
    }
    p.restore();
    d.paintHeader(p);
}
void TableView::paintOver(Painter& p)
{
    impl_->input.paintOver(p);
    impl_->barH.paint(p);
}
bool TableView::interceptsAt(Point p) const { return impl_->input.bar.contains(p) || impl_->barH.contains(p); }

bool TableView::mouseDown(const MouseEvent& e)
{
    Impl& d = *impl_;
    if (e.button != 1) return false;
    if (e.pos.y < d.headerHeight()) {
        int border = d.borderAt(e.pos);
        if (border >= 0) {
            if (e.clicks == 2) {
                d.fit(border);
                d.update();
                invalidate();
                return true;
            }
            // From now on the column has the width it is seen with.
            d.resizing = border;
            d.grab = e.pos.x - (d.columnX(border) + d.widths[static_cast<size_t>(border)]);
            return true;
        }
        d.pressed = d.columnAt(e.pos);
        invalidate();
        return true;
    }
    if (d.barH.mouseDown(e.pos)) return true;
    int row = d.input.bar.contains(e.pos) ? -1 : itemAt(e.pos);
    if (row >= 0 && d.expandable(row) && d.arrow(row).contains(e.pos)) {
        focus();
        if (onToggle) onToggle(row);
        return true;
    }
    return d.input.mouseDown(e);
}
void TableView::mouseDrag(const MouseEvent& e)
{
    Impl& d = *impl_;
    if (d.barH.dragging()) return d.barH.drag(e.pos);
    if (d.resizing >= 0) {
        size_t i = static_cast<size_t>(d.resizing);
        float w = std::max(d.columns[i].minWidth, e.pos.x - d.grab - d.columnX(d.resizing));
        // A growing column takes what is left; the change goes to its own width.
        d.columns[i].width = std::round(d.columns[i].width + w - d.widths[i]);
        if (d.columns[i].grow) d.columns[i].grow = false, d.columns[i].width = std::round(w);
        d.update();
        placeEditor();
        invalidate();
        return;
    }
    if (d.pressed >= 0) return;
    d.input.mouseDrag(e);
}
void TableView::mouseUp(const MouseEvent& e)
{
    Impl& d = *impl_;
    d.barH.mouseUp();
    if (d.resizing >= 0) {
        d.resizing = -1;
        return;
    }
    if (d.pressed >= 0) {
        int column = d.pressed;
        d.pressed = -1;
        invalidate();
        if (d.columnAt(e.pos) != column || !d.sortable(column)) return;
        setSort(column, d.sort == column ? !d.ascending : true);
        auto notify = onSort;
        notify(d.sort, d.ascending);
        return;
    }
    d.input.mouseUp(e);
}
void TableView::mouseMove(const MouseEvent& e)
{
    Impl& d = *impl_;
    d.barH.mouseMove(e.pos);
    int hot = d.borderAt(e.pos) >= 0 ? -1 : d.columnAt(e.pos);
    if (hot != d.hot) invalidate({0, 0, bounds().w, d.headerHeight()});
    d.hot = hot;
    d.input.mouseMove(e);
}
void TableView::mouseLeave()
{
    impl_->hot = -1;
    impl_->barH.mouseLeave();
    impl_->input.mouseLeave();
}
bool TableView::scroll(const ScrollEvent& e)
{
    bool moved = impl_->barH.wheel(e.dx);
    if (moved) impl_->input.scrolled();
    return impl_->input.scroll(e) || moved;
}
bool TableView::keyDown(const KeyEvent& e)
{
    Impl& d = *impl_;
    int row = current();
    bool side = e.code == KEY_LEFT || e.code == KEY_RIGHT;
    if (side && e.mods.none() && !(onKey && onKey(e))) {
        if (expandable && row >= 0) {
            if (d.toggle(row, e.code == KEY_RIGHT)) return true;
            int depth = level ? level(row) : 0;
            if (e.code == KEY_LEFT && depth > 0) {      // to the parent
                int up = row - 1;
                while (up > 0 && level(up) >= depth) up--;
                select(up);
                scrollToItem(up);
                return true;
            }
            if (e.code == KEY_RIGHT && d.expandable(row) == 2 && row + 1 < d.rows && level && level(row + 1) > depth) {
                select(row + 1);
                scrollToItem(row + 1);
                return true;
            }
        }
        if (d.barH.scrollTo(d.barH.offset() + (e.code == KEY_LEFT ? -40 : 40))) d.input.scrolled();
        return true;
    }
    return d.input.keyDown(e);
}
bool TableView::contextMenuAt(Point p)
{
    if (p.y < impl_->headerHeight() && !focusRingVisible()) return View::contextMenuAt(p);
    return impl_->input.contextMenuAt(p) || View::contextMenuAt(p);
}
Cursor TableView::cursorAt(Point p)
{
    return impl_->resizing >= 0 || impl_->borderAt(p) >= 0 ? Cursor::ResizeEW : cursor;
}
int TableView::dragOver(const DragEvent& e) { return impl_->input.dragOver(e); }
void TableView::dragLeave() { impl_->input.dragLeave(); }
int TableView::dropped(const DragEvent& e) { return impl_->input.dropped(e); }
Rect TableView::editRect(int index) const
{
    Rect r = itemRect(index);
    if (impl_->widths.empty()) return r;
    float left = impl_->contentLeft(index, 0) - 3;
    if (icon && icon(index, 0)) left += iconSize + kGap;
    return {impl_->columnX(0) + left, r.y, std::max(40.0f, impl_->widths[0] - left - 4), r.h};
}

}  // namespace mk
