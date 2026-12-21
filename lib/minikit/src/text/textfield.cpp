// TextField, SearchField.
#include "../controls/support.h"
#include "unicode.h"

namespace mk {

namespace {
constexpr float kPadding = 9, kPlainPadding = 3;
constexpr const char* kDot = "\xE2\x80\xA2";            // U+2022
constexpr size_t kUndoLimit = 200;
size_t size(int n) { return static_cast<size_t>(n); }
}  // namespace

TextField::TextField(std::string text, std::string placeholder)
    : placeholder(std::move(placeholder)), text_(utf::clean(text, utf::Breaks::Space))
{
    focusable = true;
    caret_ = anchor_ = static_cast<int>(text_.size());
}
TextField::~TextField()
{
    if (blinkTimer_) stopTimer(blinkTimer_);
}

// --- What is drawn ---------------------------------------------------------------
std::string TextField::shown() const
{
    if (!secure) return text_;
    std::string dots;
    for (size_t i = 0; i < text_.size(); i = utf::nextGrapheme(text_, i)) dots += kDot;
    return dots;
}
int TextField::toShown(int offset) const
{
    if (!secure) return offset;
    int dots = 0;
    for (size_t i = 0; i < size(offset); i = utf::nextGrapheme(text_, i)) dots++;
    return dots * 3;
}
int TextField::fromShown(int offset) const
{
    if (!secure) return static_cast<int>(utf::graphemeStart(text_, size(offset)));
    size_t i = 0;
    for (int dots = offset / 3; dots > 0; dots--) i = utf::nextGrapheme(text_, i);
    return static_cast<int>(i);
}
float TextField::fieldHeight() const
{
    return plain ? std::ceil(font.lineHeight()) + 4 : std::max(theme().controlHeight, std::ceil(font.lineHeight()) + 8);
}
Rect TextField::fieldRect() const
{
    Rect b = bounds();
    if (!plain && !error.empty() && b.h >= fieldHeight() + theme().caption.lineHeight()) b.h = fieldHeight();
    return b;
}
Rect TextField::clearRect() const
{
    if (!clearButton || text_.empty() || !enabled()) return {};
    Rect b = fieldRect();
    return {b.right() - b.h, b.y, b.h, b.h};
}
Rect TextField::textRect() const
{
    Rect b = fieldRect();
    float left = plain ? kPlainPadding : kPadding, right = left;
    if (icon) left += 16 + 7;
    if (clearButton) right = b.h;               // reserved, so that the text does not jump
    return {b.x + left, b.y, std::max(0.0f, b.w - left - right), b.h};
}
Rect TextField::caretRect() const
{
    Rect r = textRect();
    std::string s = shown();
    float x = gfx_text_x_at(font.face(), font.size, s.data(), static_cast<int>(s.size()), toShown(caret_));
    float h = std::min(r.h - 4, std::ceil(font.lineHeight()) - 2);
    return {std::round((r.x + x - scroll_) * 2) / 2 - 0.5f, std::round(r.y + (r.h - h) / 2), 1.5f, h};
}
int TextField::offsetAt(float x) const
{
    std::string s = shown();
    int at = gfx_text_index_at(font.face(), font.size, s.data(), static_cast<int>(s.size()), x - textRect().x + scroll_);
    if (at >= static_cast<int>(s.size())) return static_cast<int>(text_.size());
    return fromShown(at);
}
void TextField::showCaret()
{
    float w = textRect().w;
    if (w <= 0) return;
    std::string s = shown();
    int n = static_cast<int>(s.size());
    float all = gfx_text_width(font.face(), font.size, s.data(), n) + 2;
    float x = gfx_text_x_at(font.face(), font.size, s.data(), n, toShown(caret_));
    if (x - scroll_ > w - 2) scroll_ = x - w + 2 + std::min(24.0f, w / 4);
    if (x - scroll_ < 0) scroll_ = x - std::min(24.0f, w / 4);
    scroll_ = std::round(std::clamp(scroll_, 0.0f, std::max(0.0f, all - w)));
}
void TextField::restartBlink()
{
    if (blinkTimer_) stopTimer(blinkTimer_);
    blinkTimer_ = 0;
    caretOn_ = focused();
    if (!caretOn_) return;
    blinkTimer_ = startTimer(530, true, [this] {
        caretOn_ = focused() && !caretOn_;
        if (!focused()) {
            stopTimer(blinkTimer_);
            blinkTimer_ = 0;
        }
        Rect r = caretRect();
        invalidate({r.x - 1, r.y, r.w + 2, r.h});
    });
}

Size TextField::measure(Size available)
{
    float h = fieldHeight();
    if (!plain && !error.empty()) h += 4 + theme().caption.lineHeight();
    return {std::min(available.w, 200.0f), h};
}
void TextField::paint(Painter& p)
{
    const Theme& t = theme();
    Rect b = fieldRect(), r = textRect();
    if (plain) {
        if (focused()) {                        // inline editing over a row
            p.fill(b, 4, t.field);
            p.stroke(b, 4, 2, t.focusRing);
        }
    } else if (toolbar && enabled() && !focused() && error.empty()) {
        p.fill(b, t.radius, t.hover);
    } else {
        drawField(p, *this, b, !error.empty());
    }
    if (b.h < bounds().h && !error.empty())
        p.text(error, {1, bounds().h - t.caption.lineHeight(), b.w - 2, t.caption.lineHeight()}, t.caption, t.danger);
    bool active = enabled();
    if (icon)
        p.icon(icon, {r.x - 23, std::round((b.h - 16) / 2), 16, 16}, active ? t.textSecondary : t.textDisabled);
    std::string s = shown();
    // The same line as Painter::text() uses: capitals in the middle.
    float baseline = b.y + (b.h + gfx_font_measure(font.face(), font.size).cap_height) / 2;
    p.save();
    p.clip({r.x - 2, r.y, r.w + 4, r.h});
    if (s.empty() && !placeholder.empty())
        p.text(placeholder, r, font, active ? t.textTertiary : t.textDisabled);
    if (caret_ != anchor_ && (focused() || !plain)) {
        gfx_font* f = font.face();
        int n = static_cast<int>(s.size());
        float a = gfx_text_x_at(f, font.size, s.data(), n, toShown(selectionStart()));
        float e = gfx_text_x_at(f, font.size, s.data(), n, toShown(selectionEnd()));
        Rect c = caretRect();
        if (focused()) p.fill({r.x + a - scroll_, c.y, e - a, c.h}, 2, t.textSelection);
    }
    if (!s.empty()) p.textAt(s, {r.x - scroll_, baseline}, font, active ? t.text : t.textDisabled);
    if (caretOn_ && focused()) p.fill(caretRect(), t.accentText);
    p.restore();
    Rect c = clearRect();
    if (!c.empty())
        p.icon("symbols/close-circle", c.centered({15, 15}), clearHot_ ? t.text : t.textTertiary);
}

// --- Changing the text --------------------------------------------------------------
void TextField::setText(std::string text)
{
    text = utf::clean(text, utf::Breaks::Space);
    if (text == text_) return;
    text_ = std::move(text);
    caret_ = anchor_ = static_cast<int>(text_.size());
    scroll_ = 0;
    undo_.clear();
    redo_.clear();
    lastStep_ = Step::None;
    showCaret();
    invalidate();
}
void TextField::moveTo(int caret, bool extend)
{
    caret_ = std::clamp(caret, 0, static_cast<int>(text_.size()));
    if (!extend) anchor_ = caret_;
    lastStep_ = Step::None;
    showCaret();
    restartBlink();
    invalidate();
}
void TextField::selectAll()
{
    anchor_ = 0;
    moveTo(static_cast<int>(text_.size()), true);
}
void TextField::select(int start, int end)
{
    int n = static_cast<int>(text_.size());
    anchor_ = static_cast<int>(utf::graphemeStart(text_, size(std::clamp(start, 0, n))));
    moveTo(static_cast<int>(utf::graphemeStart(text_, size(std::clamp(end, 0, n)))), true);
}
void TextField::selectStem()
{
    size_t dot = text_.rfind('.');
    select(0, static_cast<int>(dot == std::string::npos || dot == 0 ? text_.size() : dot));
}
bool TextField::change(int start, int end, std::string_view inserted, Step step)
{
    std::string add = utf::clean(inserted, utf::Breaks::Space);
    if (!add.empty() && accepts && !accepts(add)) return false;
    if (maxLength > 0 && !add.empty()) {
        std::string rest = text_.substr(0, size(start)) + text_.substr(size(end));
        int room = std::max(0, maxLength - utf::length(rest));
        size_t keep = 0;
        while (room-- > 0 && keep < add.size()) utf::decode(add, &keep);
        add.resize(keep);
    }
    if (start == end && add.empty()) return false;
    // A run of typing or deleting is one step; a word is the longest one.
    bool word = step == Step::Typing && add != " " && start > 0 && text_[size(start) - 1] == ' ';
    if (step == Step::Other || step != lastStep_ || word || undo_.empty() || caret_ != anchor_) {
        undo_.push_back({text_, caret_, anchor_});
        if (undo_.size() > kUndoLimit) undo_.erase(undo_.begin());
    }
    redo_.clear();
    text_.replace(size(start), size(end - start), add);
    caret_ = anchor_ = start + static_cast<int>(add.size());
    lastStep_ = step;
    showCaret();
    restartBlink();
    invalidate();
    if (onChange) onChange(text_);
    return true;
}
void TextField::insert(std::string_view text) { change(selectionStart(), selectionEnd(), text, Step::Other); }
void TextField::restore(std::vector<State>& from, std::vector<State>& to)
{
    if (from.empty()) return;
    to.push_back({text_, caret_, anchor_});
    State s = std::move(from.back());
    from.pop_back();
    text_ = std::move(s.text);
    anchor_ = s.anchor;
    moveTo(s.caret, true);
    if (onChange) onChange(text_);
}
void TextField::undo() { restore(undo_, redo_); }
void TextField::redo() { restore(redo_, undo_); }
void TextField::copy()
{
    if (!secure && caret_ != anchor_)
        clipboard::setText(text_.substr(size(selectionStart()), size(selectionEnd() - selectionStart())));
}
void TextField::cut()
{
    if (secure || caret_ == anchor_) return;
    copy();
    insert({});
}
void TextField::paste()
{
    clipboard::getText([this, alive = std::weak_ptr<int>(alive_)](std::string text) {
        if (alive.expired() || !enabled()) return;
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
        if (!text.empty()) insert(text);
    });
}

// --- Input ------------------------------------------------------------------------------
bool TextField::mouseDown(const MouseEvent& e)
{
    if (e.button != 1) return false;
    if (clearRect().contains(e.pos)) {
        clearPressed_ = true;
        return true;
    }
    focus();
    int at = offsetAt(e.pos.x), n = static_cast<int>(text_.size());
    clicks_ = (e.clicks - 1) % 3 + 1;
    if (clicks_ == 1) {
        moveTo(at, e.mods.shift);
    } else if (clicks_ == 2 && !secure) {
        size_t a, b;
        utf::wordAt(text_, size(at), &a, &b);
        wordStart_ = static_cast<int>(a);
        wordEnd_ = static_cast<int>(b);
        select(wordStart_, wordEnd_);
    } else {
        wordStart_ = 0;
        wordEnd_ = n;
        selectAll();
    }
    return true;
}
void TextField::mouseDrag(const MouseEvent& e)
{
    if (clearPressed_ || clicks_ == 0) return;
    int at = offsetAt(e.pos.x);
    if (clicks_ == 1) {
        moveTo(at, true);
    } else if (clicks_ == 2 && !secure) {
        size_t a, b;
        utf::wordAt(text_, size(at), &a, &b);
        if (static_cast<int>(a) < wordStart_) {
            anchor_ = wordEnd_;
            moveTo(static_cast<int>(a), true);
        } else {
            anchor_ = wordStart_;
            moveTo(std::max(wordEnd_, static_cast<int>(b)), true);
        }
    }
}
void TextField::mouseUp(const MouseEvent& e)
{
    clicks_ = 0;
    if (!clearPressed_) return;
    clearPressed_ = false;
    if (!clearRect().contains(e.pos)) return;
    focus();
    selectAll();
    insert({});
}
void TextField::mouseMove(const MouseEvent& e)
{
    bool hot = clearRect().contains(e.pos);
    if (hot != clearHot_) invalidate();
    clearHot_ = hot;
}
void TextField::mouseLeave()
{
    clearHot_ = false;
    invalidate();
}
Cursor TextField::cursorAt(Point p)
{
    return enabled() && !clearRect().contains(p) ? Cursor::Text : Cursor::Arrow;
}

bool TextField::keyDown(const KeyEvent& e)
{
    if (onKey && onKey(e)) return true;
    Mods m = e.mods;
    bool ctrl = m.ctrl && !m.alt && !m.super, plain = !m.ctrl && !m.alt && !m.super, shift = m.shift;
    int n = static_cast<int>(text_.size());
    if (ctrl) {
        switch (e.base) {
        case 'a': if (shift) return false; selectAll(); return true;
        case 'c': if (shift) return false; copy(); return true;
        case 'x': if (shift) return false; cut(); return true;
        case 'v': paste(); return true;
        case 'z': shift ? redo() : undo(); return true;
        case 'y': if (shift) return false; redo(); return true;
        }
    }
    if (plain || ctrl) {
        // Words are not revealed in passwords: Ctrl goes to the ends.
        auto before = [&] {
            if (ctrl) return secure ? 0 : static_cast<int>(utf::prevWord(text_, size(caret_)));
            return static_cast<int>(utf::prevGrapheme(text_, size(caret_)));
        };
        auto after = [&] {
            if (ctrl) return secure ? n : static_cast<int>(utf::nextWord(text_, size(caret_)));
            return static_cast<int>(utf::nextGrapheme(text_, size(caret_)));
        };
        bool selection = caret_ != anchor_;
        switch (e.code) {
        case KEY_LEFT: moveTo(selection && !shift && !ctrl ? selectionStart() : before(), shift); return true;
        case KEY_RIGHT: moveTo(selection && !shift && !ctrl ? selectionEnd() : after(), shift); return true;
        case KEY_HOME: moveTo(0, shift); return true;
        case KEY_END: moveTo(n, shift); return true;
        case KEY_BACKSPACE:
            if (selection) change(selectionStart(), selectionEnd(), {}, Step::Other);
            else change(before(), caret_, {}, ctrl ? Step::Other : Step::Deleting);
            return true;
        case KEY_DELETE:
            if (shift && selection) cut();
            else if (selection) change(selectionStart(), selectionEnd(), {}, Step::Other);
            else change(caret_, after(), {}, ctrl ? Step::Other : Step::Deleting);
            return true;
        case KEY_INSERT:
            if (shift) paste();
            else if (ctrl) copy();
            return true;
        case KEY_ENTER:
        case KEY_KPENTER:
            if (ctrl || !onSubmit) return false;    // the default button of the dialog
            onSubmit(text_);
            return true;
        case KEY_ESC:
            if (!plain || !onCancel) return false;
            onCancel();
            return true;
        case KEY_TAB:
            return false;
        }
    }
    bool types = plain || (m.ctrl && m.alt);        // AltGr
    if (!types || e.text.empty() || static_cast<unsigned char>(e.text[0]) < 0x20 || e.text[0] == 0x7F) return false;
    change(selectionStart(), selectionEnd(), e.text, Step::Typing);
    return true;
}
bool TextField::contextMenuAt(Point p)
{
    if (contextMenu) return View::contextMenuAt(p);
    if (!enabled()) return false;
    if (focusRingVisible()) p = {caretRect().x, bounds().h};      // with the menu key
    if (!focused()) focus();
    int at = offsetAt(p.x);
    if (at < selectionStart() || at > selectionEnd()) moveTo(at, false);
    bool selection = caret_ != anchor_;
    std::vector<MenuItem> items;
    auto item = [&](const char* title, std::function<void()> action, const char* key, const char* icon, bool enabled) {
        items.emplace_back(tr(title), std::move(action), Shortcut(key), Icon(icon));
        items.back().enabled = enabled;
    };
    item("Undo", [this] { undo(); }, "Ctrl+Z", "symbols/undo", canUndo());
    item("Redo", [this] { redo(); }, "Ctrl+Shift+Z", "symbols/redo", canRedo());
    items.push_back(MenuItem::line());
    item("Cut", [this] { cut(); }, "Ctrl+X", "symbols/cut", selection && !secure);
    item("Copy", [this] { copy(); }, "Ctrl+C", "symbols/copy", selection && !secure);
    item("Paste", [this] { paste(); }, "Ctrl+V", "symbols/paste", clipboard::has("text/plain"));
    items.push_back(MenuItem::line());
    item("Select All", [this] { selectAll(); }, "Ctrl+A", "symbols/select-all", !text_.empty());
    Menu(std::move(items)).popup(this, p);
    return true;
}
void TextField::focusChanged(bool focused)
{
    restartBlink();
    invalidate();
    lastStep_ = Step::None;
    if (!focused && onEnd) onEnd();
}
void TextField::setError(std::string reason)
{
    if (reason == error) return;
    error = tooltip = std::move(reason);
    relayout();
    invalidate();
}
void TextField::themeChanged()
{
    font.size *= theme().textScale / fontScale_;
    fontScale_ = theme().textScale;
    View::themeChanged();
}
std::string TextField::accessibleText() const
{
    if (!name.empty()) return name;
    return text_.empty() || secure ? placeholder : text_;
}

SearchField::SearchField(std::string placeholder, std::function<void(const std::string&)> changed)
    : TextField("", std::move(placeholder))
{
    icon = "symbols/search";
    clearButton = true;
    onChange = std::move(changed);
    onKey = [this](const KeyEvent& e) {             // Escape clears first
        if (!e.is(KEY_ESC) || text().empty()) return false;
        selectAll();
        insert({});
        return true;
    };
}

}  // namespace mk
