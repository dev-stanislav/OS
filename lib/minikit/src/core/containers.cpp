#include <minikit/containers.h>

#include <cmath>

#include "theme.h"

namespace mk {

namespace {

constexpr float unlimited = 1e6f;

// Containers are written once for both directions.
float mainOf(Size s, bool h) { return h ? s.w : s.h; }
float crossOf(Size s, bool h) { return h ? s.h : s.w; }
Size sized(float main, float cross, bool h) { return h ? Size{main, cross} : Size{cross, main}; }
float mainOf(const Insets& i, bool h) { return h ? i.width() : i.height(); }
float crossOf(const Insets& i, bool h) { return h ? i.height() : i.width(); }

struct Item {
    View* view;
    float main = 0, margin = 0, crossMargin = 0;
    float low = 0, high = 0;                    // limits of the main size
    bool fixed = false;                         // reached a limit in this round
};

// Main sizes of the visible children for the space `main` x `cross` (without
// padding).  With `fill`, growing children take all of it.
std::vector<Item> distribute(const Stack& s, float main, float cross, bool fill)
{
    const bool h = s.axis == Axis::Horizontal;
    std::vector<Item> items;
    float used = 0, grow = 0;
    for (const auto& c : s.children()) {
        if (!c->visible()) continue;
        Item it{c.get()};
        const Layout& l = c->layout;
        it.margin = mainOf(l.margin, h);
        it.crossMargin = crossOf(l.margin, h);
        Size n = c->measured(sized(main - it.margin, cross - it.crossMargin, h));
        it.main = mainOf(n, h);
        float fixedSize = h ? l.width : l.height;
        it.low = fixedSize >= 0 ? fixedSize : (h ? l.minWidth : l.minHeight);
        it.high = fixedSize >= 0 ? fixedSize : (h ? l.maxWidth : l.maxHeight);
        used += it.main + it.margin;
        grow += l.grow;
        items.push_back(it);
    }
    if (items.empty()) return items;
    used += s.spacing * static_cast<float>(items.size() - 1);
    float free = main - used;

    if (free > 0.01f && grow > 0 && fill) {
        // Children at their maximum give the rest back to the others.
        while (free > 0.01f) {
            float weight = 0;
            for (const Item& it : items)
                if (!it.fixed) weight += it.view->layout.grow;
            if (weight <= 0) break;
            float given = 0;
            for (Item& it : items) {
                if (it.fixed || it.view->layout.grow <= 0) continue;
                float extra = free * it.view->layout.grow / weight;
                if (it.main + extra >= it.high) extra = std::max(0.0f, it.high - it.main), it.fixed = true;
                it.main += extra;
                given += extra;
            }
            free -= given;
            if (given < 0.01f) break;
        }
    } else if (free < -0.01f) {
        // First those that ask for it, then those that grow, in a row also the
        // rest: a shortened label is better than a control outside the window.
        for (int round = 0; round < (h ? 3 : 2) && free < -0.01f; round++) {
            for (Item& it : items) it.fixed = false;
            auto weightOf = [round](const Item& it) {
                const Layout& l = it.view->layout;
                float w = round == 0 ? l.shrink : round == 1 ? l.grow : 1;
                return it.fixed ? 0 : w * std::max(it.main, 0.01f);
            };
            while (free < -0.01f) {
                float weight = 0;
                for (const Item& it : items) weight += weightOf(it);
                if (weight <= 0) break;
                float taken = 0;
                for (Item& it : items) {
                    float w = weightOf(it);
                    if (w <= 0) continue;
                    float less = -free * w / weight;
                    if (it.main - less <= it.low) less = std::max(0.0f, it.main - it.low), it.fixed = true;
                    it.main -= less;
                    taken += less;
                }
                free += taken;
                if (taken < 0.01f) break;
            }
        }
    }
    return items;
}

Align alignOf(const View* v, Align fallback)
{
    // Assigning layout.align is enough; alignSet is only needed for Stretch.
    return v->layout.alignSet || v->layout.align != Align::Stretch ? v->layout.align : fallback;
}

// Position and size of one axis.
void place(Align a, float space, float natural, float low, float high, float* offset, float* length)
{
    float size = a == Align::Stretch ? std::max(low, std::min(space, high)) : std::min(natural, space);
    *length = size;
    *offset = a == Align::Center ? (space - size) / 2 : a == Align::End ? space - size : 0;
}

}  // namespace

// --- Stack --------------------------------------------------------------------------
Size Stack::measure(Size available)
{
    const bool h = axis == Axis::Horizontal;
    float main = mainOf(available, h) - mainOf(padding, h);
    float cross = crossOf(available, h) - crossOf(padding, h);
    float mainUsed = 0, crossUsed = 0;
    std::vector<Item> items = distribute(*this, main, cross, false);
    for (const Item& it : items) {
        // Text that got less width than it wanted becomes higher.
        Size n = it.view->measured(sized(it.main, cross - it.crossMargin, h));
        crossUsed = std::max(crossUsed, crossOf(n, h) + it.crossMargin);
        mainUsed += it.main + it.margin;
    }
    if (!items.empty()) mainUsed += spacing * static_cast<float>(items.size() - 1);
    return sized(mainUsed + mainOf(padding, h), crossUsed + crossOf(padding, h), h);
}

void Stack::arrange()
{
    const bool h = axis == Axis::Horizontal;
    Rect inner = bounds().inset(padding);
    float main = h ? inner.w : inner.h, cross = h ? inner.h : inner.w;
    std::vector<Item> items = distribute(*this, main, cross, true);
    float used = items.empty() ? 0 : spacing * static_cast<float>(items.size() - 1);
    for (const Item& it : items) used += it.main + it.margin;
    float at = 0;
    if (main > used) at = justify == Align::Center ? (main - used) / 2 : justify == Align::End ? main - used : 0;
    for (const Item& it : items) {
        const Layout& l = it.view->layout;
        float space = cross - it.crossMargin, offset, length;
        float natural = crossOf(it.view->measured(sized(it.main, space, h)), h);
        float fixedSize = h ? l.height : l.width;
        float low = fixedSize >= 0 ? fixedSize : 0;
        float high = fixedSize >= 0 ? fixedSize : (h ? l.maxHeight : l.maxWidth);
        place(alignOf(it.view, align), space, natural, low, high, &offset, &length);
        if (h) it.view->setFrame({inner.x + at + l.margin.left, inner.y + l.margin.top + offset, it.main, length});
        else it.view->setFrame({inner.x + l.margin.left + offset, inner.y + at + l.margin.top, length, it.main});
        at += it.main + it.margin + spacing;
    }
}

void Stack::paint(Painter& p)
{
    if (background) p.fill(bounds(), radius, background);
}

// --- Small ones -------------------------------------------------------------------------
Spacer::Spacer(float fixed)
{
    if (fixed >= 0) layout.width = layout.height = fixed;
    else layout.grow = 1;
}

Size Separator::measure(Size)
{
    float pixel = 1 / layoutScale;
    return {pixel, pixel};
}
void Separator::paint(Painter& p)
{
    if (axis == Axis::Horizontal) p.hline(0, 0, bounds().w, theme().separator);
    else p.vline(0, 0, bounds().h, theme().separator);
}

Size ZStack::measure(Size available) { return View::measure(available); }
void ZStack::arrange()
{
    for (const auto& c : children()) {
        if (!c->visible()) continue;
        const Layout& l = c->layout;
        Rect in = bounds().inset(l.margin);
        Size n = c->measured({in.w, in.h});
        Align a = alignOf(c.get(), Align::Stretch);
        Rect r;
        place(a, in.w, n.w, l.width >= 0 ? l.width : 0, l.width >= 0 ? l.width : l.maxWidth, &r.x, &r.w);
        place(a, in.h, n.h, l.height >= 0 ? l.height : 0, l.height >= 0 ? l.height : l.maxHeight, &r.y, &r.h);
        c->setFrame(r.offset(in.x, in.y));
    }
}

// --- Grid ------------------------------------------------------------------------------------
template <class F>
static float gridRows(const Grid& g, float width, F place)
{
    int columns = std::max(1, g.columns);
    float cell = std::max(0.0f, (width - g.spacing * static_cast<float>(columns - 1)) / static_cast<float>(columns));
    std::vector<View*> row;
    float y = 0;
    bool first = true;
    auto flush = [&] {
        if (row.empty()) return;
        if (!first) y += g.spacing;
        first = false;
        float height = 0;
        for (View* v : row)
            height = std::max(height, v->measured({cell - v->layout.margin.width(), unlimited}).h +
                                          v->layout.margin.height());
        for (size_t i = 0; i < row.size(); i++)
            place(row[i], Rect{static_cast<float>(i) * (cell + g.spacing), y, cell, height});
        y += height;
        row.clear();
    };
    for (const auto& c : g.children()) {
        if (!c->visible()) continue;
        row.push_back(c.get());
        if (static_cast<int>(row.size()) == columns) flush();
    }
    flush();
    return y;
}
Size Grid::measure(Size available)
{
    float width = available.w - padding.width();
    if (available.w >= unlimited / 2) {
        // Unlimited: the widest child decides.
        float cell = 0;
        for (const auto& c : children())
            if (c->visible()) cell = std::max(cell, c->measured({unlimited, unlimited}).w + c->layout.margin.width());
        width = cell * static_cast<float>(columns) + spacing * static_cast<float>(columns - 1);
    }
    float height = gridRows(*this, width, [](View*, Rect) {});
    return {width + padding.width(), height + padding.height()};
}
void Grid::arrange()
{
    gridRows(*this, bounds().w - padding.width(), [this](View* v, Rect r) {
        r = r.offset(padding.left, padding.top).inset(v->layout.margin);
        Align a = alignOf(v, Align::Stretch);
        if (a != Align::Stretch) {
            Size n = v->measured({r.w, r.h});
            float x, y, w, h;
            place(a, r.w, n.w, 0, unlimited, &x, &w);
            place(a, r.h, n.h, 0, unlimited, &y, &h);
            r = {r.x + x, r.y + y, w, h};
        }
        v->setFrame(r);
    });
}

// --- Flow --------------------------------------------------------------------------------------
template <class F>
static Size flowLines(const Flow& f, float width, F place)
{
    struct Placed { View* view; Rect r; };
    std::vector<Placed> line;
    float x = 0, y = 0, lineHeight = 0, widest = 0;
    auto flush = [&] {
        for (Placed& p : line) {        // centred in the line, like words
            p.r.y = y + (lineHeight - p.r.h) / 2;
            place(p.view, p.r);
        }
        if (!line.empty()) widest = std::max(widest, x - f.spacing);
        line.clear();
    };
    for (const auto& c : f.children()) {
        if (!c->visible()) continue;
        const Insets& m = c->layout.margin;
        Size n = c->measured({width - m.width(), unlimited});
        n = {n.w + m.width(), n.h + m.height()};
        if (!line.empty() && x + n.w > width + 0.01f) {
            flush();
            y += lineHeight + f.spacing;
            x = lineHeight = 0;
        }
        line.push_back({c.get(), {x, 0, n.w, n.h}});
        x += n.w + f.spacing;
        lineHeight = std::max(lineHeight, n.h);
    }
    flush();
    return {widest, y + lineHeight};
}
Size Flow::measure(Size available)
{
    return flowLines(*this, available.w, [](View*, Rect) {});
}
void Flow::arrange()
{
    flowLines(*this, bounds().w, [](View* v, Rect r) { v->setFrame(r.inset(v->layout.margin)); });
}

// --- Card ----------------------------------------------------------------------------------------
namespace {

constexpr float cardPadding = 14, rowMinimum = 44;

// Label, detail and icon at the left, the control at the right.
class CardRow : public View {
public:
    CardRow(std::string label, std::string detail, Icon icon)
        : label_(std::move(label)), detail_(std::move(detail)), icon_(std::move(icon)) {}
    Size measure(Size available) override
    {
        const Theme& t = theme();
        View* c = control();
        float indent = cardPadding + (icon_ ? 24 + 10 : 0);
        Size control = c && c->visible() ? c->measured({available.w - indent - cardPadding, unlimited}) : Size{};
        float width = available.w >= unlimited / 2 ? 480 : available.w;
        textWidth_ = std::max(60.0f, width - indent - cardPadding - (control.w > 0 ? control.w + 16 : 0));
        float text = label_.empty() ? 0 : t.body.lineHeight();
        if (!detail_.empty()) text += 2 + textSize(detail_, t.caption, textWidth_).h;
        float labelWidth = std::max(t.body.width(label_), detail_.empty() ? 0 : std::min(300.0f, t.caption.width(detail_)));
        return {std::max(indent + labelWidth + 16 + control.w + cardPadding, available.w >= unlimited / 2 ? 0 : available.w),
                std::max(rowMinimum, std::max(control.h + 14, text + 18))};
    }
    void arrange() override
    {
        View* c = control();
        if (!c) return;
        float indent = cardPadding + (icon_ ? 24 + 10 : 0);
        Size n = c->measured({bounds().w - indent - cardPadding, bounds().h});
        float labelWidth = label_.empty() ? 0 : std::min(theme().body.width(label_) + 16, bounds().w * 0.4f);
        float space = bounds().w - indent - cardPadding - labelWidth;
        float w = c->layout.grow > 0 ? space : std::min(n.w, space);
        c->setFrame({bounds().w - cardPadding - w, (bounds().h - n.h) / 2, w, n.h});
        textWidth_ = std::max(60.0f, bounds().w - indent - cardPadding - w - 16);
    }
    void paint(Painter& p) override
    {
        const Theme& t = theme();
        float x = cardPadding;
        if (icon_) {
            p.icon(icon_, {x, (bounds().h - 24) / 2, 24, 24}, t.textSecondary);
            x += 24 + 10;
        }
        bool on = enabled();
        Color main = on ? t.text : t.textDisabled, second = on ? t.textSecondary : t.textDisabled;
        if (detail_.empty()) {
            p.text(label_, {x, 0, textWidth_, bounds().h}, t.body, main);
            return;
        }
        float title = t.body.lineHeight(), small = textSize(detail_, t.caption, textWidth_).h;
        float y = (bounds().h - title - 2 - small) / 2;
        p.text(label_, {x, y, textWidth_, title}, t.body, main);
        p.textBox(detail_, {x, y + title + 2, textWidth_, small + 1}, t.caption, second);
    }
    std::string accessibleText() const override { return label_; }
private:
    View* control() const { return children().empty() ? nullptr : children()[0].get(); }
    std::string label_, detail_;
    Icon icon_;
    float textWidth_ = 200;
};

}  // namespace

Card::Card(std::string heading, std::string footer)
    : Stack(Axis::Vertical, 0), heading(std::move(heading)), footer(std::move(footer)) {}

View* Card::addRow(std::string label, std::unique_ptr<View> control, std::string detail, Icon icon)
{
    auto row = std::make_unique<CardRow>(std::move(label), std::move(detail), std::move(icon));
    if (control) row->addView(std::move(control));
    return addView(std::move(row));
}

static float cardTop(const Card& c)
{
    return c.heading.empty() ? 0 : theme().bodyStrong.lineHeight() + 8;
}
static float cardBottom(const Card& c, float width)
{
    if (c.footer.empty()) return 0;
    return 6 + textSize(c.footer, theme().caption, std::max(40.0f, width - 2 * cardPadding)).h;
}
Size Card::measure(Size available)
{
    float top = cardTop(*this), bottom = cardBottom(*this, available.w);
    Size s = Stack::measure({available.w, available.h - top - bottom});
    return {s.w, s.h + top + bottom};
}
void Card::arrange()
{
    // The stack lays out inside its padding; the heading and footer are outside
    // of the card and must not become part of the public value.
    Insets own = padding;
    padding.top += cardTop(*this);
    padding.bottom += cardBottom(*this, bounds().w);
    Stack::arrange();
    padding = own;
}
void Card::paint(Painter& p)
{
    const Theme& t = theme();
    float top = cardTop(*this), bottom = cardBottom(*this, bounds().w);
    Rect card = {0, top, bounds().w, bounds().h - top - bottom};
    if (!heading.empty())
        p.text(heading, {2, 0, bounds().w - 4, t.bodyStrong.lineHeight()}, t.bodyStrong, t.text);
    if (!footer.empty())
        p.textBox(footer, {cardPadding, card.bottom() + 6, bounds().w - 2 * cardPadding, bottom}, t.caption,
                  t.textSecondary);
    if (card.empty()) return;
    p.fill(card, t.cardRadius, background ? background : t.card);
    p.stroke(card, t.cardRadius, 1, t.separator);
    bool first = true;
    for (const auto& c : children()) {
        if (!c->visible()) continue;
        if (!first) p.hline(cardPadding, c->frame().y, bounds().w - cardPadding - 1 / layoutScale, t.separator);
        first = false;
    }
}

// --- Split view ------------------------------------------------------------------------------------
SplitView::SplitView(Axis axis, float firstSize) : axis(axis), firstSize(firstSize) {}

float SplitView::first() const
{
    if (collapsed) return 0;
    float total = axis == Axis::Horizontal ? bounds().w : bounds().h;
    // A window that is too small takes from the second pane first.
    return std::max(std::min(minFirst, total), std::min(firstSize, total - minSecond - 1 / layoutScale));
}
Size SplitView::measure(Size available)
{
    const bool h = axis == Axis::Horizontal;
    Size s;
    for (size_t i = 0; i < children().size() && i < 2; i++) {
        if (i == 0 && collapsed) continue;
        Size n = children()[i]->measured(available);
        float main = i == 0 ? firstSize : std::max(minSecond, mainOf(n, h));
        s = sized(mainOf(s, h) + main, std::max(crossOf(s, h), crossOf(n, h)), h);
    }
    return s;
}
void SplitView::arrange()
{
    const bool h = axis == Axis::Horizontal;
    float at = first(), line = collapsed ? 0 : 1 / layoutScale;
    if (!children().empty()) {
        View* a = children()[0].get();
        a->setVisible(!collapsed);
        if (!collapsed) a->setFrame(h ? Rect{0, 0, at, bounds().h} : Rect{0, 0, bounds().w, at});
    }
    if (children().size() > 1)
        children()[1]->setFrame(h ? Rect{at + line, 0, bounds().w - at - line, bounds().h}
                                  : Rect{0, at + line, bounds().w, bounds().h - at - line});
}
void SplitView::paintOver(Painter& p)
{
    if (collapsed) return;
    if (axis == Axis::Horizontal) p.vline(first(), 0, bounds().h, theme().separator);
    else p.hline(0, first(), bounds().w, theme().separator);
}
bool SplitView::interceptsAt(Point p) const
{
    float at = axis == Axis::Horizontal ? p.x : p.y;
    return !collapsed && std::fabs(at - first()) <= 4;
}
Cursor SplitView::cursorAt(Point p)
{
    if (!interceptsAt(p)) return cursor;
    return axis == Axis::Horizontal ? Cursor::ResizeEW : Cursor::ResizeNS;
}
bool SplitView::mouseDown(const MouseEvent& e)
{
    if (e.button != 1 || !interceptsAt(e.pos)) return false;
    grab_ = (axis == Axis::Horizontal ? e.pos.x : e.pos.y) - first();
    return true;
}
void SplitView::mouseDrag(const MouseEvent& e)
{
    float total = axis == Axis::Horizontal ? bounds().w : bounds().h;
    float at = (axis == Axis::Horizontal ? e.pos.x : e.pos.y) - grab_;
    at = std::max(minFirst, std::min(at, total - minSecond));
    if (at == firstSize) return;
    firstSize = at;
    relayout();
    invalidate();
    if (onResize) onResize(firstSize);
}

// --- Pages ---------------------------------------------------------------------------------------------
View* Pages::addView(std::unique_ptr<View> child, int index)
{
    View* v = View::addView(std::move(child), index);
    show(current_);
    return v;
}
void Pages::show(int index)
{
    if (children().empty()) {
        current_ = 0;
        return;
    }
    current_ = std::max(0, std::min(index, static_cast<int>(children().size()) - 1));
    for (size_t i = 0; i < children().size(); i++) children()[i]->setVisible(static_cast<int>(i) == current_);
}
Size Pages::measure(Size available)
{
    // Only the visible page: a window sized by its content fits the current one.
    return View::measure(available);
}
void Pages::arrange() { View::arrange(); }

}  // namespace mk
