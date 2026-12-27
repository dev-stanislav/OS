// Table layout (CSS 2.1 chapter 17): automatic and fixed column widths, row
// and column spans, captions, separated and collapsed borders.
#include "layout_impl.h"

namespace web {

namespace {

struct Column {
    float min = 0, max = 0;
    float percent = 0;          // of the table width, 0 = none
    bool fixed = false;         // a specified length
    float width = 0;            // result
    float specified = -1;       // from <col> or the first row (fixed layout)
};

struct TableData : BoxData {
    std::vector<Box*> rows, cells, captions;
    std::vector<Box*> groups;
    std::vector<Column> columns;
    int ncols = 0;
    float minWidth = 0, maxWidth = 0;   // of the grid including spacing, without table borders
    bool structured = false, measured = false;
    float spacingX = 0, spacingY = 0;
    bool collapse = false;
    float outerBorder[4] = {};          // half of the collapsed outer border
};

constexpr int kMaxColumns = 2000;
constexpr int kMaxSpan = 1000;

int spanAttr(const Box* cell, const char* name, int limit) {
    const Element* e = cell->element();
    int v = 1;
    if (!e || cell->isPseudo || !parseInteger(e->attrValue(name), &v) || v < 1) return 1;
    return std::min(v, limit);
}

// Finds rows and cells and assigns grid positions.
void buildStructure(Box* table, TableData& t) {
    t.rows.clear();
    t.cells.clear();
    t.captions.clear();
    t.groups.clear();
    std::vector<Box*> header, body, footer;
    for (Box* c = table->firstChild; c; c = c->next) {
        if (isOutOfFlow(c)) continue;
        if (c->type == BoxType::TableCaption) t.captions.push_back(c);
        else if (c->type == BoxType::TableRowGroup) {
            Display d = c->style->display;
            (d == Display::TableHeaderGroup && header.empty() ? header
             : d == Display::TableFooterGroup && footer.empty() ? footer : body).push_back(c);
        } else if (c->type == BoxType::TableRow) {
            body.push_back(c);
        }
    }
    for (auto* list : {&header, &body, &footer})
        for (Box* g : *list) {
            if (g->type == BoxType::TableRow) {
                t.rows.push_back(g);
                continue;
            }
            t.groups.push_back(g);
            for (Box* r = g->firstChild; r; r = r->next)
                if (r->type == BoxType::TableRow) t.rows.push_back(r);
        }
    // Occupancy: for every column, the row index up to which a rowspan reaches.
    std::vector<int> busyUntil;
    t.ncols = 0;
    for (size_t r = 0; r < t.rows.size(); r++) {
        int col = 0;
        for (Box* c = t.rows[r]->firstChild; c; c = c->next) {
            if (c->type != BoxType::TableCell) continue;
            while (col < int(busyUntil.size()) && busyUntil[size_t(col)] > int(r)) col++;
            if (col >= kMaxColumns) break;
            if (!c->cell) c->cell = std::make_unique<TableCellInfo>();
            TableCellInfo& info = *c->cell;
            info.row = int(r);
            info.column = col;
            info.colSpan = std::min(spanAttr(c, "colspan", kMaxSpan), kMaxColumns - col);
            info.rowSpan = std::min(spanAttr(c, "rowspan", 65534), int(t.rows.size() - r));
            if (int(busyUntil.size()) < col + info.colSpan) busyUntil.resize(size_t(col + info.colSpan), 0);
            for (int k = 0; k < info.colSpan; k++) busyUntil[size_t(col + k)] = int(r) + info.rowSpan;
            t.cells.push_back(c);
            col += info.colSpan;
            t.ncols = std::max(t.ncols, col);
        }
    }
    // <col> elements can add columns.
    int colIndex = 0;
    for (Box* c = table->firstChild; c; c = c->next) {
        auto count = [&](Box* col) {
            colIndex += spanAttr(col, "span", kMaxSpan);
        };
        if (c->type == BoxType::TableColumn) count(c);
        else if (c->type == BoxType::TableColumnGroup) {
            bool any = false;
            for (Box* k = c->firstChild; k; k = k->next)
                if (k->type == BoxType::TableColumn) {
                    count(k);
                    any = true;
                }
            if (!any) count(c);
        }
    }
    t.ncols = std::min(kMaxColumns, std::max(t.ncols, colIndex));
    t.structured = true;
}

// The winner of two borders that share an edge.
struct Edge {
    float width = 0;
    BorderStyle style = BorderStyle::None;
    Color color;
};
Edge edgeOf(const Box* b, int side) {
    const ComputedStyle& s = *b->style;
    Edge e;
    e.style = s.borderStyle[side];
    e.width = s.usedBorder(side);
    e.color = s.borderColor[side];
    return e;
}
Edge stronger(const Edge& a, const Edge& b) {
    if (a.style == BorderStyle::Hidden) return a;
    if (b.style == BorderStyle::Hidden) return b;
    if (b.width > a.width) return b;
    if (b.width == a.width && a.style == BorderStyle::None) return b;
    return a;
}

}  // namespace

void Layout::tableIntrinsic(Box* table) {
    if (!table->data) table->data = std::make_unique<TableData>();
    TableData& t = static_cast<TableData&>(*table->data);
    if (!t.structured) buildStructure(table, t);
    const ComputedStyle& ts = *table->style;
    t.collapse = ts.borderCollapse;
    t.spacingX = t.collapse ? 0 : ts.borderSpacingX;
    t.spacingY = t.collapse ? 0 : ts.borderSpacingY;
    if (!t.measured) {
        t.measured = true;
        t.columns.assign(size_t(t.ncols), Column());
        // Widths given on <col>.
        int colIndex = 0;
        auto applyCol = [&](Box* col) {
            int span = spanAttr(col, "span", kMaxSpan);
            for (int k = 0; k < span && colIndex < t.ncols; k++, colIndex++) {
                const Length& w = col->style->width;
                Column& c = t.columns[size_t(colIndex)];
                if (w.isFixed()) {
                    c.fixed = true;
                    c.specified = w.v;
                    c.min = std::max(c.min, 0.f);
                    c.max = std::max(c.max, w.v);
                } else if (w.kind == Length::Percent) {
                    c.percent = std::max(c.percent, w.v);
                }
            }
        };
        for (Box* c = table->firstChild; c; c = c->next) {
            if (c->type == BoxType::TableColumn) applyCol(c);
            else if (c->type == BoxType::TableColumnGroup) {
                bool any = false;
                for (Box* k = c->firstChild; k; k = k->next)
                    if (k->type == BoxType::TableColumn) {
                        applyCol(k);
                        any = true;
                    }
                if (!any) applyCol(c);
            }
        }
        // Cells: first those in one column, then the spanning ones.
        struct CellSize { float min, max; };
        std::vector<CellSize> sizes(t.cells.size());
        for (size_t i = 0; i < t.cells.size(); i++) {
            Box* c = t.cells[i];
            const ComputedStyle& s = *c->style;
            intrinsic(c);
            float pb = 0;
            for (int side : {1, 3}) {
                pb += s.padding[side].isFixed() ? s.padding[side].v : 0;
                pb += t.collapse ? s.usedBorder(side) / 2 : s.usedBorder(side);
            }
            float lo = c->minContent + pb, hi = c->maxContent + pb;
            if (s.width.isFixed()) {
                float w = s.boxSizing == BoxSizing::BorderBox ? s.width.v : s.width.v + pb;
                hi = std::max(lo, w);
                if (!s.wraps()) lo = std::max(lo, w);
            }
            if (s.minWidth.isFixed()) lo = std::max(lo, s.minWidth.v + pb), hi = std::max(hi, lo);
            if (s.maxWidth.isFixed()) hi = std::max(lo, std::min(hi, s.maxWidth.v + pb));
            sizes[i] = {lo, hi};
            const TableCellInfo& info = *c->cell;
            if (info.colSpan == 1 && info.column < t.ncols) {
                Column& col = t.columns[size_t(info.column)];
                col.min = std::max(col.min, lo);
                col.max = std::max(col.max, hi);
                if (s.width.isFixed()) col.fixed = true;
                if (s.width.kind == Length::Percent) col.percent = std::max(col.percent, s.width.v);
                if (info.row == 0 && s.width.isFixed() && col.specified < 0)
                    col.specified = s.boxSizing == BoxSizing::BorderBox ? s.width.v : s.width.v + pb;
            }
        }
        for (Column& col : t.columns) col.max = std::max(col.max, col.min);
        for (size_t i = 0; i < t.cells.size(); i++) {
            const TableCellInfo& info = *t.cells[i]->cell;
            if (info.colSpan == 1) continue;
            int first = info.column, last = std::min(t.ncols, info.column + info.colSpan);
            float spanSpacing = t.spacingX * float(last - first - 1);
            float sumMin = 0, sumMax = 0;
            for (int k = first; k < last; k++) sumMin += t.columns[size_t(k)].min, sumMax += t.columns[size_t(k)].max;
            auto distribute = [&](float needed, float have, bool isMin) {
                if (needed <= have || last <= first) return;
                float extra = needed - have;
                // Prefer columns without a fixed width, in proportion to their max.
                float weight = 0;
                int flexible = 0;
                for (int k = first; k < last; k++)
                    if (!t.columns[size_t(k)].fixed) weight += t.columns[size_t(k)].max, flexible++;
                bool useFixed = flexible == 0;
                if (useFixed)
                    for (int k = first; k < last; k++) weight += t.columns[size_t(k)].max;
                int n = useFixed ? last - first : flexible;
                for (int k = first; k < last; k++) {
                    Column& col = t.columns[size_t(k)];
                    if (!useFixed && col.fixed) continue;
                    float share = weight > 0 ? extra * col.max / weight : extra / float(n);
                    if (isMin) col.min += share;
                    else col.max += share;
                }
            };
            distribute(sizes[i].min - spanSpacing, sumMin, true);
            for (int k = first; k < last; k++)
                t.columns[size_t(k)].max = std::max(t.columns[size_t(k)].max, t.columns[size_t(k)].min);
            sumMax = 0;
            for (int k = first; k < last; k++) sumMax += t.columns[size_t(k)].max;
            distribute(sizes[i].max - spanSpacing, sumMax, false);
            const ComputedStyle& s = *t.cells[i]->style;
            if (s.width.kind == Length::Percent) {
                float have = 0;
                for (int k = first; k < last; k++) have += t.columns[size_t(k)].percent;
                if (have < s.width.v)
                    for (int k = first; k < last; k++) t.columns[size_t(k)].percent += (s.width.v - have) / float(last - first);
            }
        }
        float spacing = t.spacingX * float(t.ncols + 1);
        t.minWidth = t.maxWidth = spacing;
        float percentTotal = 0;
        for (Column& col : t.columns) {
            t.minWidth += col.min;
            t.maxWidth += col.max;
            percentTotal += col.percent;
        }
        if (percentTotal > 100)     // scale excessive percentages down
            for (Column& col : t.columns) col.percent *= 100 / percentTotal;
    }
    float capMin = 0;
    for (Box* cap : t.captions) {
        float lo, hi;
        outerIntrinsic(cap, &lo, &hi);
        capMin = std::max(capMin, lo);
    }
    table->minContent = std::max(t.minWidth, capMin);
    table->maxContent = std::max(t.maxWidth, capMin);
    table->intrinsicValid = true;
}

void Layout::layoutTable(Box* table, const LayoutInput& in) {
    tableIntrinsic(table);
    TableData& t = static_cast<TableData&>(*table->data);
    const ComputedStyle& ts = *table->style;
    float cbW = in.availWidth;
    resolveEdges(table, cbW);
    if (t.collapse) {
        // The table's border takes part in the collapsed outer edges.
        for (int i = 0; i < 4; i++) table->padding[i] = 0;
    }
    // Collapsed borders: decide every cell edge.
    std::vector<std::vector<Box*>> grid;
    if (t.collapse) {
        grid.assign(t.rows.size(), std::vector<Box*>(size_t(t.ncols), nullptr));
        for (Box* c : t.cells) {
            const TableCellInfo& info = *c->cell;
            for (int r = info.row; r < info.row + info.rowSpan && r < int(t.rows.size()); r++)
                for (int k = info.column; k < info.column + info.colSpan && k < t.ncols; k++)
                    grid[size_t(r)][size_t(k)] = c;
        }
        float outer[4] = {};
        for (Box* c : t.cells) {
            TableCellInfo& info = *c->cell;
            info.collapsed = true;
            int r0 = info.row, r1 = std::min(int(t.rows.size()), info.row + info.rowSpan) - 1;
            int c0 = info.column, c1 = std::min(t.ncols, info.column + info.colSpan) - 1;
            auto neighbour = [&](int r, int k) -> Box* {
                if (r < 0 || k < 0 || r >= int(t.rows.size()) || k >= t.ncols) return nullptr;
                return grid[size_t(r)][size_t(k)];
            };
            // top right bottom left
            Box* others[4] = {neighbour(r0 - 1, c0), neighbour(r0, c1 + 1), neighbour(r1 + 1, c0), neighbour(r0, c0 - 1)};
            bool atEdge[4] = {r0 == 0, c1 == t.ncols - 1, r1 == int(t.rows.size()) - 1, c0 == 0};
            for (int side = 0; side < 4; side++) {
                Edge e = edgeOf(c, side);
                // Rows contribute their horizontal borders.
                if (side == 0 || side == 2) e = stronger(e, edgeOf(t.rows[size_t(side == 0 ? r0 : r1)], side));
                if (others[side]) e = stronger(e, edgeOf(others[side], (side + 2) % 4));
                else if (atEdge[side]) e = stronger(e, edgeOf(table, side));
                if (e.style == BorderStyle::Hidden || e.style == BorderStyle::None) e.width = 0;
                info.collapsedWidth[side] = e.width;
                info.collapsedStyle[side] = e.style;
                info.collapsedColor[side] = e.color;
                if (atEdge[side]) outer[side] = std::max(outer[side], e.width);
            }
        }
        for (int i = 0; i < 4; i++) {
            t.outerBorder[i] = outer[i] / 2;
            table->border[i] = t.cells.empty() ? table->border[i] : outer[i] / 2;
        }
    }
    float pbW = table->padding[1] + table->padding[3] + table->border[1] + table->border[3];
    float pbH = table->padding[0] + table->padding[2] + table->border[0] + table->border[2];
    float spacing = t.spacingX * float(t.ncols + 1);
    float fill = std::max(0.f, cbW - table->margin[1] - table->margin[3] - pbW);
    // Used width of the grid (content box of the table).
    bool widthAuto = ts.width.isAuto() || ts.width.kind >= Length::None;
    float target;
    float minGrid = std::max(t.minWidth, 0.f);
    if (in.forceWidth >= 0) {
        target = std::max(minGrid, in.forceWidth - pbW);
        widthAuto = false;
    } else if (!widthAuto) {
        float w = resolve(ts.width, cbW);
        // Tables use the border box for a specified width.
        w -= pbW;
        target = std::max(minGrid, w);
    } else {
        float want = t.maxWidth;
        // Percentage columns want a table in which their share fits.
        for (const Column& col : t.columns)
            if (col.percent > 0) want = std::max(want, std::min(1e7f, col.max * 100 / col.percent + spacing));
        target = std::max(minGrid, std::min(want, in.shrinkToFit ? std::max(fill, minGrid) : fill));
        if (ts.width.kind == Length::MinContent) target = minGrid;
        if (ts.width.kind == Length::MaxContent) target = std::max(minGrid, t.maxWidth);
    }
    if (ts.maxWidth.isFixed() || ts.maxWidth.hasPercent())
        target = std::max(minGrid, std::min(target, resolve(ts.maxWidth, cbW) - pbW));
    if (ts.minWidth.isFixed() || ts.minWidth.hasPercent()) target = std::max(target, resolve(ts.minWidth, cbW) - pbW);
    for (Box* cap : t.captions) {
        float lo, hi;
        outerIntrinsic(cap, &lo, &hi);
        target = std::max(target, lo);
    }
    // Distribute the width among the columns.
    float content = std::max(0.f, target - spacing);
    size_t n = t.columns.size();
    bool fixedLayout = ts.tableLayoutFixed && !widthAuto;
    if (fixedLayout) {
        float used = 0;
        int autoCols = 0;
        for (Column& col : t.columns) {
            if (col.specified >= 0) col.width = col.specified;
            else if (col.percent > 0) col.width = col.percent * content / 100;
            else {
                col.width = -1;
                autoCols++;
                continue;
            }
            used += col.width;
        }
        float rest = std::max(0.f, content - used);
        for (Column& col : t.columns)
            if (col.width < 0) col.width = rest / float(autoCols);
        if (autoCols == 0 && used > 0 && used < content)
            for (Column& col : t.columns) col.width *= content / used;
        float total = 0;
        for (Column& col : t.columns) total += col.width;
        target = std::max(target, total + spacing);
    } else if (n > 0) {
        // Percentage columns first.
        float percentUsed = 0, restMin = 0, restMax = 0;
        for (Column& col : t.columns) {
            if (col.percent > 0) {
                col.width = std::max(col.min, col.percent * content / 100);
                percentUsed += col.width;
            } else {
                restMin += col.min;
                restMax += col.max;
            }
        }
        if (percentUsed + restMin > content && percentUsed > 0) {
            // Not enough room: percentage columns give way down to their minimum.
            float over = percentUsed + restMin - content;
            float slack = 0;
            for (Column& col : t.columns)
                if (col.percent > 0) slack += col.width - col.min;
            float f = slack > 0 ? std::min(1.f, over / slack) : 0;
            percentUsed = 0;
            for (Column& col : t.columns)
                if (col.percent > 0) {
                    col.width -= (col.width - col.min) * f;
                    percentUsed += col.width;
                }
        }
        float rest = content - percentUsed;
        if (rest >= restMax) {
            float extra = rest - restMax;
            float autoWeight = 0, fixedWeight = 0;
            int autoCount = 0, fixedCount = 0;
            for (Column& col : t.columns) {
                if (col.percent > 0) continue;
                if (col.fixed) fixedWeight += col.max, fixedCount++;
                else autoWeight += col.max, autoCount++;
            }
            for (Column& col : t.columns) {
                if (col.percent > 0) continue;
                col.width = col.max;
                if (autoCount) {
                    if (!col.fixed) col.width += autoWeight > 0 ? extra * col.max / autoWeight : extra / float(autoCount);
                } else if (fixedCount) {
                    col.width += fixedWeight > 0 ? extra * col.max / fixedWeight : extra / float(fixedCount);
                }
            }
            if (!autoCount && !fixedCount && percentUsed > 0 && extra > 0)
                for (Column& col : t.columns) col.width += extra * col.width / percentUsed;
        } else if (rest > restMin) {
            float f = (rest - restMin) / (restMax - restMin);
            for (Column& col : t.columns)
                if (col.percent <= 0) col.width = col.min + (col.max - col.min) * f;
        } else {
            for (Column& col : t.columns)
                if (col.percent <= 0) col.width = col.min;
        }
        float total = 0;
        for (Column& col : t.columns) total += col.width;
        target = std::max(target, total + spacing);
    }
    table->w = target + pbW;
    // Column positions inside the table's border box.
    std::vector<float> colX(n + 1);
    float cx = table->contentLeft() + t.spacingX;
    for (size_t i = 0; i < n; i++) {
        colX[i] = cx;
        cx += t.columns[i].width + t.spacingX;
    }
    colX[n] = cx;
    // Captions above.
    float y = table->contentTop();
    float captionTop = 0;
    auto layoutCaption = [&](Box* cap, float atY) {
        LayoutInput ci;
        ci.availWidth = table->w;
        layoutBox(cap, ci);
        cap->x = cap->margin[3];
        cap->y = atY + cap->margin[0];
        return cap->marginBoxHeight();
    };
    y = 0;
    for (Box* cap : t.captions)
        if (!cap->style->captionBottom) y += layoutCaption(cap, y);
    captionTop = y;
    table->gridTop = captionTop;
    y += table->border[0] + table->padding[0];
    // Rows: lay out the cells at their column widths.
    size_t nrows = t.rows.size();
    std::vector<float> rowH(nrows, 0), rowBase(nrows, 0);
    struct CellLayout { float h; float baseline; bool baselineAligned; };
    std::vector<CellLayout> cl(t.cells.size());
    for (size_t i = 0; i < t.cells.size(); i++) {
        Box* c = t.cells[i];
        const TableCellInfo& info = *c->cell;
        int first = info.column, last = std::min(t.ncols, info.column + info.colSpan);
        if (first >= last) {
            c->w = c->h = 0;
            cl[i] = {0, 0, false};
            continue;
        }
        float w = colX[size_t(last - 1)] + t.columns[size_t(last - 1)].width - colX[size_t(first)];
        LayoutInput ci;
        ci.availWidth = w;
        ci.forceWidth = w;
        float half[4];
        if (t.collapse) {
            for (int s = 0; s < 4; s++) half[s] = info.collapsedWidth[s] / 2;
            ci.borderOverride = half;
        }
        layoutBox(c, ci);
        const ComputedStyle& s = *c->style;
        float h = c->h;
        // A specified height is a minimum for the row.
        if (s.height.isFixed()) {
            float pb = c->padding[0] + c->padding[2] + c->border[0] + c->border[2];
            h = std::max(h, s.boxSizing == BoxSizing::BorderBox ? s.height.v : s.height.v + pb);
        }
        bool base = s.verticalAlign == VAlign::Baseline && info.rowSpan == 1;
        float bl = c->hasBaseline ? c->baseline : c->contentTop();
        cl[i] = {h, bl, base};
        if (info.rowSpan == 1 && size_t(info.row) < nrows) {
            if (base) rowBase[size_t(info.row)] = std::max(rowBase[size_t(info.row)], bl);
        }
    }
    for (size_t i = 0; i < t.cells.size(); i++) {
        const TableCellInfo& info = *t.cells[i]->cell;
        if (info.rowSpan != 1 || size_t(info.row) >= nrows) continue;
        float h = cl[i].h;
        if (cl[i].baselineAligned) h += rowBase[size_t(info.row)] - cl[i].baseline;
        rowH[size_t(info.row)] = std::max(rowH[size_t(info.row)], h);
    }
    for (size_t r = 0; r < nrows; r++) {
        const ComputedStyle& rs = *t.rows[r]->style;
        if (rs.height.isFixed()) rowH[r] = std::max(rowH[r], rs.height.v);
    }
    // Cells that span rows enlarge the last of them when needed.
    for (size_t i = 0; i < t.cells.size(); i++) {
        const TableCellInfo& info = *t.cells[i]->cell;
        if (info.rowSpan <= 1) continue;
        size_t first = size_t(info.row), last = std::min(nrows, first + size_t(info.rowSpan));
        float have = t.spacingY * float(last - first - 1);
        for (size_t r = first; r < last; r++) have += rowH[r];
        if (cl[i].h > have && last > first) {
            float extra = (cl[i].h - have) / float(last - first);
            for (size_t r = first; r < last; r++) rowH[r] += extra;
        }
    }
    // A specified table height stretches the rows.
    float rowsTotal = t.spacingY * float(nrows + 1);
    for (float h : rowH) rowsTotal += h;
    float wantH = -1;
    if (in.forceHeight >= 0) wantH = in.forceHeight - pbH - captionTop;
    else if (ts.height.isFixed()) wantH = ts.height.v - pbH;
    else if (ts.height.hasPercent() && in.cbHeight >= 0) wantH = resolve(ts.height, in.cbHeight) - pbH;
    if (ts.minHeight.isFixed()) wantH = std::max(wantH, ts.minHeight.v - pbH);
    if (wantH > rowsTotal && nrows > 0) {
        float extra = wantH - rowsTotal;
        float base = rowsTotal - t.spacingY * float(nrows + 1);
        for (float& h : rowH) h += base > 0 ? extra * h / base : extra / float(nrows);
        rowsTotal = wantH;
    }
    // Positions.
    std::vector<float> rowY(nrows + 1);
    float ry = y + t.spacingY;
    for (size_t r = 0; r < nrows; r++) {
        rowY[r] = ry;
        ry += rowH[r] + t.spacingY;
    }
    rowY[nrows] = ry;
    float gridLeft = table->contentLeft() + t.spacingX;
    float gridWidth = std::max(0.f, target - 2 * t.spacingX);
    for (size_t r = 0; r < nrows; r++) {
        Box* row = t.rows[r];
        resolveEdges(row, 0);
        for (int i = 0; i < 4; i++) row->border[i] = 0;
        row->x = gridLeft;
        row->y = rowY[r];
        row->w = gridWidth;
        row->h = rowH[r];
        row->hasBaseline = true;
        row->baseline = row->lastBaseline = rowBase[r];
    }
    for (Box* g : t.groups) {
        resolveEdges(g, 0);
        for (int i = 0; i < 4; i++) g->border[i] = 0;
        float top = 1e30f, bottom = -1e30f;
        for (Box* r = g->firstChild; r; r = r->next)
            if (r->type == BoxType::TableRow) top = std::min(top, r->y), bottom = std::max(bottom, r->y + r->h);
        if (bottom < top) top = bottom = y;
        g->x = gridLeft;
        g->y = top;
        g->w = gridWidth;
        g->h = bottom - top;
        // Rows are positioned relative to their group.
        for (Box* r = g->firstChild; r; r = r->next)
            if (r->type == BoxType::TableRow) {
                r->x = 0;
                r->y -= top;
            }
    }
    for (size_t i = 0; i < t.cells.size(); i++) {
        Box* c = t.cells[i];
        const TableCellInfo& info = *c->cell;
        if (size_t(info.row) >= nrows || info.column >= t.ncols) continue;
        size_t first = size_t(info.row), last = std::min(nrows, first + size_t(info.rowSpan));
        float h = rowY[last - 1] + rowH[last - 1] - rowY[first];
        float contentH = c->h;
        float shift = 0;
        switch (c->style->verticalAlign) {
        case VAlign::Top: break;
        case VAlign::Bottom: shift = h - contentH; break;
        case VAlign::Middle: shift = (h - contentH) / 2; break;
        default:
            shift = cl[i].baselineAligned ? rowBase[first] - cl[i].baseline : 0;
            break;
        }
        shift = std::max(0.f, shift);
        if (shift != 0) {
            for (Box* k = c->firstChild; k; k = k->next)
                if (!isOutOfFlow(k)) k->y += shift;
            if (c->inlineContent) {
                for (LineBox& l : c->inlineContent->lines) l.y += shift;
                for (Fragment& f : c->inlineContent->fragments) f.y += shift;
            }
            c->baseline += shift;
            c->lastBaseline += shift;
        }
        bool resized = c->h != h;
        c->h = h;
        // Relative to the row box.
        Box* row = t.rows[first];
        float rowAbsX = row->x + (row->parent != table ? row->parent->x : 0);
        float rowAbsY = row->y + (row->parent != table ? row->parent->y : 0);
        c->x = colX[size_t(info.column)] - rowAbsX;
        c->y = rowY[first] - rowAbsY;
        if (resized && !c->positioned.empty()) layoutPositioned(c);
        applyRelative(c, c->w, -1);
    }
    // Columns and column groups get their geometry for backgrounds.
    {
        int colIndex = 0;
        float gridTopY = y + t.spacingY, gridH = std::max(0.f, ry - t.spacingY - gridTopY);
        auto place = [&](Box* col) {
            int span = spanAttr(col, "span", kMaxSpan);
            int first = std::min(colIndex, t.ncols), last = std::min(t.ncols, colIndex + span);
            colIndex += span;
            col->x = first < t.ncols ? colX[size_t(first)] : 0;
            col->y = gridTopY;
            col->w = last > first ? colX[size_t(last - 1)] + t.columns[size_t(last - 1)].width - col->x : 0;
            col->h = gridH;
        };
        for (Box* c = table->firstChild; c; c = c->next) {
            if (c->type == BoxType::TableColumn) place(c);
            else if (c->type == BoxType::TableColumnGroup) {
                int start = colIndex;
                bool any = false;
                for (Box* k = c->firstChild; k; k = k->next)
                    if (k->type == BoxType::TableColumn) {
                        place(k);
                        any = true;
                    }
                if (!any) place(c);
                else {
                    int first = std::min(start, t.ncols), last = std::min(t.ncols, colIndex);
                    c->x = first < t.ncols ? colX[size_t(first)] : 0;
                    c->y = gridTopY;
                    c->w = last > first ? colX[size_t(last - 1)] + t.columns[size_t(last - 1)].width - c->x : 0;
                    c->h = gridH;
                    for (Box* k = c->firstChild; k; k = k->next) k->x -= c->x, k->y -= c->y;
                }
            }
        }
    }
    float gridBottom = (nrows ? ry : y + (t.collapse ? 0 : 0)) + table->padding[2] + table->border[2];
    if (!nrows) {
        float emptyH = wantH > 0 ? wantH : 0;
        gridBottom = y + emptyH + table->padding[2] + table->border[2];
    }
    table->gridHeight = gridBottom - captionTop;
    float bottom = gridBottom;
    for (Box* cap : t.captions)
        if (cap->style->captionBottom) bottom += layoutCaption(cap, bottom);
    table->h = bottom;
    // Margins, baseline.
    bool inFlow = !isFloating(table) && !isOutOfFlow(table) && !table->inlineLevel;
    if (inFlow && in.forceWidth < 0) {
        float free = cbW - table->w - table->margin[1] - table->margin[3];
        bool la = ts.margin[3].isAuto(), ra = ts.margin[1].isAuto();
        if (free > 0) {
            if (la && ra) table->margin[3] = table->margin[1] = free / 2;
            else if (la) table->margin[3] = free;
            else if (ra) table->margin[1] = free;
        }
    }
    table->marginBottomPos = std::max(0.f, table->margin[2]);
    table->marginBottomNeg = std::min(0.f, table->margin[2]);
    table->selfCollapsing = false;
    table->hasBaseline = nrows > 0;
    if (nrows) table->baseline = table->lastBaseline = rowY[0] + rowBase[0];
    // Out-of-flow children of the table itself.
    for (Box* c = table->firstChild; c; c = c->next)
        if (isOutOfFlow(c)) {
            c->staticX = table->contentLeft();
            c->staticY = table->contentTop();
            registerPositioned(c);
        }
}

}  // namespace web
