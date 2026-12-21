#include <cmath>

#include "../controls/support.h"
#include "../text/unicode.h"
#include "interaction.h"

namespace mk {

// --- Collection ------------------------------------------------------------------------
Collection::Collection()
{
    focusable = true;
    clips = true;
}

void Collection::setSelection(std::set<int> items)
{
    for (auto it = items.begin(); it != items.end();) it = *it < 0 || *it >= itemCount() ? items.erase(it) : std::next(it);
    if (selectionMode == Selection::None) items.clear();
    if (selectionMode == Selection::Single && items.size() > 1) items.erase(std::next(items.begin()), items.end());
    if (!items.empty() && !items.count(current_)) current_ = anchor_ = *items.begin();
    apply(std::move(items));
}
void Collection::apply(std::set<int> items)
{
    if (items == selected_) return;
    selected_.swap(items);
    invalidate();
    if (onSelect) onSelect();
}
void Collection::clearSelection() { setSelection({}); }
void Collection::select(int index, bool extend, bool toggle)
{
    if (index < 0 || index >= itemCount()) return;
    current_ = index;
    invalidate();
    if (selectionMode == Selection::None) return;
    std::set<int> items;
    if (selectionMode == Selection::Multiple && extend && anchor_ >= 0 && anchor_ < itemCount()) {
        if (toggle) items = selected_;
        for (int i = std::min(anchor_, index); i <= std::max(anchor_, index); i++) items.insert(items.end(), i);
    } else if (selectionMode == Selection::Multiple && toggle) {
        items = selected_;
        if (!items.erase(index)) items.insert(index);
        anchor_ = index;
    } else {
        items.insert(index);
        anchor_ = index;
    }
    apply(std::move(items));
}

void Collection::editItem(int index, const std::string& text, bool stem, std::function<void(bool, const std::string&)> done)
{
    if (index < 0 || index >= itemCount()) return;
    if (editor_) editor_->onSubmit(editor_->text());    // finish the previous one
    scrollToItem(index);
    editIndex_ = index;
    editor_ = add<TextField>(text);
    editor_->plain = true;
    editor_->name = "item-editor";
    // Exactly one answer, whatever ends the editing first.
    auto finish = [this, field = editor_, done = std::move(done)](bool ok) {
        if (editor_ != field) return;
        std::string result = field->text();
        editor_ = nullptr;
        editIndex_ = -1;
        auto answer = done;                             // the field takes `done` with it
        if (field->focused()) focus();
        field->removeFromParent();
        invalidate();
        if (answer) answer(ok, result);
    };
    editor_->onSubmit = [finish](const std::string&) { finish(true); };
    editor_->onCancel = [finish] { finish(false); };
    editor_->onEnd = [this, finish] {
        // Another window in front is no answer.
        if (!window() || window()->isActive()) finish(true);
    };
    placeEditor();
    editor_->focus();
    if (stem) editor_->selectStem();
    else editor_->selectAll();
}
void Collection::placeEditor()
{
    if (!editor_) return;
    Rect r = editRect(editIndex_);
    float h = editor_->measured(bounds().w > 0 ? Size{r.w, r.h} : Size{}).h;
    editor_->setFrame({r.x, r.y + std::round((r.h - h) / 2), r.w, h});
}

// --- CollectionInput ------------------------------------------------------------------------
static constexpr float kDragDistance = 5;

CollectionInput::~CollectionInput()
{
    if (timer_) stopTimer(timer_);
}
int CollectionInput::nearest(int index, int direction) const
{
    int n = c->itemCount();
    for (int i = index; i >= 0 && i < n; i += direction)
        if (ok(i)) return i;
    return -1;
}
void CollectionInput::prune()
{
    int n = c->itemCount();
    auto& s = c->selected_;
    s.erase(s.lower_bound(n), s.end());
    if (c->current_ >= n) c->current_ = n - 1;
    if (c->anchor_ >= n) c->anchor_ = n - 1;
    if (c->hot_ >= n) c->hot_ = -1;
    if (pressed_ >= n) pressed_ = -1;
}
void CollectionInput::scrolled()
{
    c->placeEditor();
    if (c->hot_ >= 0 && !timer_) c->hot_ = c->hovered() && c->bounds().contains(last_) ? c->itemAt(last_) : -1;
    c->invalidate();
}

bool CollectionInput::mouseDown(const MouseEvent& e)
{
    if (e.button != 1) return false;
    if (bar.mouseDown(e.pos)) return true;
    c->focus();
    int item = c->itemAt(e.pos);
    last_ = e.pos;
    pressed_ = -1;
    collapse_ = false;
    bool multiple = c->selectionMode == Selection::Multiple;
    if (item < 0) {
        bool keep = multiple && (e.mods.ctrl || e.mods.shift);
        if (!keep && c->selectionMode != Selection::None && rubberBand) c->clearSelection();
        if (rubberBand && multiple) {
            banding_ = true;
            start_ = {e.pos.x, e.pos.y + static_cast<float>(bar.offset())};
            bandBase_ = keep ? c->selected_ : std::set<int>();
        }
        return true;
    }
    if (!ok(item)) return true;
    pressed_ = item;
    if (multiple && (e.mods.ctrl || e.mods.shift)) {
        c->select(item, e.mods.shift, e.mods.ctrl);
    } else if (selected(item)) {
        c->current_ = item;
        collapse_ = c->selected_.size() > 1;            // it may be a drag of all of them
        c->invalidate();
        if (e.clicks == 2 && c->onActivate) {
            collapse_ = false;
            pressed_ = -1;
            c->onActivate(item);
        }
    } else {
        c->select(item);
        if (e.clicks == 2 && c->onActivate) {
            pressed_ = -1;
            c->onActivate(item);
        }
    }
    return true;
}
void CollectionInput::mouseDrag(const MouseEvent& e)
{
    if (bar.dragging()) return bar.drag(e.pos);
    if (banding_) {
        last_ = e.pos;
        updateBand();
        setTimer(e.pos.y < 0 || e.pos.y > c->bounds().h);
        return;
    }
    if (pressed_ < 0 || !c->dragData) return;
    if (std::fabs(e.pos.x - last_.x) + std::fabs(e.pos.y - last_.y) < kDragDistance) return;
    startDragging(e.pos);
}
void CollectionInput::mouseUp(const MouseEvent& e)
{
    bar.mouseUp();
    setTimer(false);
    if (banding_) {
        banding_ = false;
        c->invalidate();
    }
    int item = pressed_;
    pressed_ = -1;
    if (collapse_ && item >= 0 && c->bounds().contains(e.pos)) c->select(item);
    collapse_ = false;
}
void CollectionInput::mouseMove(const MouseEvent& e)
{
    bar.mouseMove(e.pos);
    last_ = e.pos;
    int hot = bar.contains(e.pos) ? -1 : c->itemAt(e.pos);
    if (hot == c->hot_) return;
    for (int i : {c->hot_, hot})
        if (i >= 0 && i < c->itemCount()) c->invalidate(c->itemRect(i));
    c->hot_ = hot;
}
void CollectionInput::mouseLeave()
{
    bar.mouseLeave();
    c->hot_ = -1;
    c->invalidate();
}
bool CollectionInput::scroll(const ScrollEvent& e)
{
    if (!bar.wheel(e.dy)) return false;
    last_ = e.pos;
    scrolled();
    if (banding_) updateBand();
    return true;
}

// --- Keyboard ---------------------------------------------------------------------------------
void CollectionInput::go(int index, const KeyEvent& e)
{
    if (index < 0) return;
    bool multiple = c->selectionMode == Selection::Multiple;
    if (multiple && e.mods.ctrl && !e.mods.shift) {     // moves without selecting; Space toggles
        c->current_ = index;
        c->invalidate();
    } else {
        c->select(index, e.mods.shift);
    }
    c->scrollToItem(index);
}
bool CollectionInput::type(const std::string& text)
{
    uint64_t now = EventLoop::get().now();
    if (now - typedAt_ > 1000) typed_.clear();
    typedAt_ = now;
    typed_ += text;
    // The same letter again: the next item with it.
    bool repeated = true;
    size_t first = utf::nextGrapheme(typed_, 0);
    for (size_t i = first; i < typed_.size(); i += first)
        repeated &= std::string_view(typed_).substr(i, first) == std::string_view(typed_).substr(0, first);
    std::string key = repeated ? typed_.substr(0, first) : typed_;
    int n = c->itemCount(), from = std::max(0, c->current_ + (repeated ? 1 : 0));
    const auto& name = c->searchText ? c->searchText : title;
    if (!name || n == 0) return false;
    key = utf::folded(key);
    for (int i = 0; i < n; i++) {
        int at = (from + i) % n;
        if (!ok(at) || utf::folded(name(at)).compare(0, key.size(), key) != 0) continue;
        c->select(at);
        c->scrollToItem(at);
        break;
    }
    return true;
}
bool CollectionInput::keyDown(const KeyEvent& e)
{
    if (c->onKey && c->onKey(e)) return true;
    if (e.mods.super || e.mods.alt) return false;
    int n = c->itemCount(), at = c->current_;
    bool multiple = c->selectionMode == Selection::Multiple;
    if (e.mods.ctrl && !e.mods.shift && e.base == 'a' && multiple) {
        std::set<int> all;
        for (int i = 0; i < n; i++)
            if (ok(i)) all.insert(all.end(), i);
        c->setSelection(std::move(all));
        return true;
    }
    bool vertical = e.code == KEY_UP || e.code == KEY_DOWN, horizontal = e.code == KEY_LEFT || e.code == KEY_RIGHT;
    if (vertical || (horizontal && neighbour)) {
        if (n == 0) return true;
        int to;
        if (at < 0) to = nearest(0, 1);
        else if (neighbour) to = neighbour(at, e.code);
        else to = nearest(at + (e.code == KEY_UP ? -1 : 1), e.code == KEY_UP ? -1 : 1);
        go(to >= 0 ? to : at, e);
        return true;
    }
    int page = std::max(1, pageItems ? pageItems() : 10);
    switch (e.code) {
    case KEY_HOME: go(nearest(0, 1), e); return true;
    case KEY_END: go(nearest(n - 1, -1), e); return true;
    case KEY_PAGEUP: {
        int to = nearest(std::max(0, at - page), -1);
        go(to >= 0 ? to : nearest(0, 1), e);
        return true;
    }
    case KEY_PAGEDOWN: {
        int to = nearest(std::min(n - 1, at + page), 1);
        go(to >= 0 ? to : nearest(n - 1, -1), e);
        return true;
    }
    case KEY_ENTER: case KEY_KPENTER:
        if (!e.mods.none() || e.repeat || at < 0 || !ok(at) || !c->onActivate) return false;
        c->onActivate(at);
        return true;
    case KEY_SPACE:
        if (!typed_.empty() && EventLoop::get().now() - typedAt_ < 1000 && e.mods.none()) break;    // part of a name
        if (at < 0 || !ok(at)) return false;
        if (multiple && e.mods.ctrl) c->select(at, false, true);
        else if (!selected(at)) c->select(at);
        else return false;
        return true;
    }
    if (e.mods.ctrl || e.text.empty() || static_cast<unsigned char>(e.text[0]) < 0x20 || e.text[0] == 0x7F) return false;
    return type(e.text);
}

// --- Menus, drag and drop -------------------------------------------------------------------------
bool CollectionInput::contextMenuAt(Point p)
{
    int item;
    if (c->focusRingVisible() && c->current_ >= 0) {    // the menu key: at the current item
        item = c->current_;
        c->scrollToItem(item);
        Rect r = c->itemRect(item);
        p = {r.x + std::min(40.0f, r.w / 2), r.center().y};
    } else {
        item = c->itemAt(p);
        c->focus();
    }
    if (item >= 0 && !ok(item)) item = -1;
    if (item >= 0 && !selected(item)) c->select(item);
    if (item < 0 && rubberBand) c->clearSelection();
    if (!c->itemMenu) return false;
    Menu menu = c->itemMenu(item);
    if (menu.empty()) return true;
    menu.popup(c, p);
    return true;
}
void CollectionInput::startDragging(Point p)
{
    int item = pressed_;
    pressed_ = -1;
    collapse_ = false;
    std::set<int> items = c->selected_;
    if (!items.count(item)) items = {item};
    DataBundle data = c->dragData(items);
    if (data.items.empty()) return;

    // Icon and name of the item, with the number of the others.
    const Theme& t = theme();
    std::string label = title ? title(item) : "";
    if (items.size() > 1) label = base::trn("%d item|%d items", static_cast<int64_t>(items.size()));
    float scale = c->window() ? c->window()->scale() : 1;
    Icon icon = picture ? picture(item) : Icon();
    float left = icon ? 34 : 10, w = std::min(260.0f, left + std::ceil(t.body.width(label)) + 12), h = 30;
    gfx_surface* s = gfx_surface_create(static_cast<int>(std::ceil(w * scale)), static_cast<int>(std::ceil(h * scale)));
    if (s) {
        gfx_canvas canvas;
        gfx_canvas_init(&canvas, s);
        gfx_scale_by(&canvas, scale, scale);
        Painter painter(&canvas);
        painter.fill({0, 0, w, h}, 7, gfx_with_alpha(t.menu, 0.92f));
        painter.stroke({0, 0, w, h}, 7, 1, t.separatorStrong);
        if (icon) painter.icon(icon, {8, 5, 20, 20}, t.textSecondary);
        painter.text(label, {left, 0, w - left - 10, h}, t.body, t.text);
        gfx_canvas_finish(&canvas);
    }
    ViewRef self(c);
    Collection* owner = c;
    c->startDrag(data, Image(s), {16, h / 2}, c->dragActions, [self, owner](int action) {
        if (self && owner->onDragged) owner->onDragged(action);
    });
}
int CollectionInput::dragOver(const DragEvent& e)
{
    if (!c->onDrop) return DropNone;
    int item = c->itemAt(e.pos), action = DropNone;
    if (item >= 0 && c->canDrop) action = c->canDrop(item, e);
    if (!action) {                                      // refused by the item: between the items
        item = -1;
        action = c->canDrop ? c->canDrop(-1, e) : (e.offered & DropCopy ? DropCopy : e.offered & DropMove);
    }
    int target = action ? item : -2;
    if (target != c->dropTarget_) c->invalidate();
    c->dropTarget_ = target;
    last_ = e.pos;
    dropping_ = true;
    setTimer(e.pos.y < 24 || e.pos.y > c->bounds().h - 24);
    return action;
}
void CollectionInput::dragLeave()
{
    dropping_ = false;
    setTimer(false);
    c->dropTarget_ = -2;
    c->invalidate();
}
int CollectionInput::dropped(const DragEvent& e)
{
    int action = dragOver(e), target = c->dropTarget_;
    dragLeave();
    return action && target > -2 && c->onDrop ? c->onDrop(target, e) : static_cast<int>(DropNone);
}

// --- Rubber band ---------------------------------------------------------------------------------------
Rect CollectionInput::band() const
{
    if (!banding_) return {};
    float y0 = start_.y - static_cast<float>(bar.offset());
    return {std::min(start_.x, last_.x), std::min(y0, last_.y), std::fabs(last_.x - start_.x), std::fabs(last_.y - y0)};
}
void CollectionInput::updateBand()
{
    Rect r = band().offset(0, static_cast<float>(bar.offset()));
    std::set<int> items = bandBase_;
    int n = c->itemCount();
    for (int i = 0; i < n; i++)
        if (ok(i) && inBand && inBand(i, r) && !items.insert(i).second && bandBase_.count(i)) items.erase(i);
    c->setSelection(std::move(items));
    c->invalidate();
}
void CollectionInput::setTimer(bool on)
{
    if (on == (timer_ != 0)) return;
    if (on) {
        timer_ = startTimer(30, true, [this] { autoScroll(); });
    } else {
        stopTimer(timer_);
        timer_ = 0;
    }
}
void CollectionInput::autoScroll()
{
    float h = c->bounds().h, by = 0;
    if (banding_) by = last_.y < 0 ? last_.y : last_.y > h ? last_.y - h : 0;
    else if (dropping_) by = last_.y < 24 ? last_.y - 24 : last_.y > h - 24 ? last_.y - h + 24 : 0;
    if (by == 0 || !bar.scrollTo(bar.offset() + std::clamp(by * 0.4f, -40.0f, 40.0f))) return;
    scrolled();
    if (banding_) updateBand();
}

// --- Drawing ---------------------------------------------------------------------------------------------
void CollectionInput::paintOver(Painter& p)
{
    const Theme& t = theme();
    Rect r = band();
    if (!r.empty()) {
        p.fill(r, 3, gfx_with_alpha(t.accent, 0.16f));
        p.stroke(r, 3, 1, gfx_with_alpha(t.accent, 0.7f));
    }
    if (c->dropTarget_ == -1) p.stroke(c->bounds(), 0, 2, t.focusRing);
    bar.paint(p);
}
Color CollectionInput::paintRow(Painter& p, int index, Rect r, float radius, bool activeWithoutFocus)
{
    const Theme& t = theme();
    bool strong = c->focused() || c->editing() || (activeWithoutFocus && c->window() && c->window()->isActive());
    Color ink = t.text;
    if (selected(index)) {
        p.fill(r, radius, strong ? t.selection : t.selectionInactive);
        if (strong) ink = t.selectionText;
    } else if (index == c->hot_ && ok(index)) {
        p.fill(r, radius, t.rowHover);
    }
    // The current item when it is not simply the selected one.
    if (index == c->current_ && c->focusRingVisible() && !(selected(index) && c->selected_.size() == 1))
        p.stroke(r, radius, 2, selected(index) && strong ? t.selectionText : t.focusRing);
    if (index == c->dropTarget_) {
        p.fill(r, radius, gfx_with_alpha(t.accent, 0.14f));
        p.stroke(r, radius, 2, t.focusRing);
    }
    return ink;
}

}  // namespace mk
