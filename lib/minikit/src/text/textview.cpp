// TextView.
//
// Only visible lines are laid out.  RowIndex knows how many screen rows every
// line takes; a line that was never seen has an estimate, which is corrected
// when it scrolls into view (the text on screen does not move then).  A laid
// out line is a list of row starts; a row is drawn, hit-tested and measured
// with the same pieces (see nextPiece), so the caret agrees with the glyphs.
#include <minikit/window.h>

#include <cmath>
#include <cstdio>
#include <unordered_map>

#include "../lists/scroller.h"
#include "rows.h"
#include "unicode.h"

namespace mk {

namespace {
constexpr int kLongLine = 10000;        // bytes; longer lines are always wrapped
constexpr int kPiece = 160;             // bytes measured at once
constexpr size_t kMeasureAll = 100000;  // smaller texts are measured completely
constexpr float kNewlineMark = 6;       // width of a selected line break

struct Line {
    std::string text;
    std::vector<int> breaks{0};         // start of every row
    std::vector<TextView::Span> spans;
    float width = 0;                    // of the widest row
    bool isLong() const { return text.size() > static_cast<size_t>(kLongLine); }
    int rowStart(int row) const { return breaks[static_cast<size_t>(row)]; }
    int rowEnd(int row) const
    {
        size_t next = static_cast<size_t>(row) + 1;
        return next < breaks.size() ? breaks[next] : static_cast<int>(text.size());
    }
    int rowAt(int column) const
    {
        auto it = std::upper_bound(breaks.begin(), breaks.end(), column);
        return static_cast<int>(it - breaks.begin()) - 1;
    }
};
struct Piece {
    int start = 0, length = 0;
    float x = 0, width = 0;
    Color color = 0;
    bool bold = false, tab = false;
};
bool sameSpans(const std::vector<TextView::Span>& a, const std::vector<TextView::Span>& b)
{
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (a[i].start != b[i].start || a[i].length != b[i].length || a[i].color != b[i].color ||
            a[i].bold != b[i].bold)
            return false;
    return true;
}
bool ideographic(char32_t c)
{
    return (c >= 0x3040 && c < 0x3100) || (c >= 0x3400 && c < 0xA000) || (c >= 0xAC00 && c < 0xD7A4) ||
           (c >= 0xF900 && c < 0xFB00) || (c >= 0x20000 && c < 0x32000);
}
// May a row end between these characters?
bool breakable(char32_t before, char32_t after)
{
    if (before == ' ' || before == '\t' || before == 0x200B || before == 0x3000) return true;
    if (before == '-' || before == 0x2010 || before == 0x2013 || before == 0x2014 || before == '/')
        return utf::isWord(after) && !(after >= '0' && after <= '9');
    if (ideographic(before)) return ideographic(after) || after == '(';
    return ideographic(after) && !(before == '(' || before == 0x300C || before == 0x300E || before == 0xFF08);
}
}  // namespace

struct TextView::Impl {
    TextView* v;
    std::shared_ptr<int> alive = std::make_shared<int>(0);  // for answers of the clipboard
    int observer = 0;
    RowIndex rows;
    std::unordered_map<int, Line> cache;
    Scroller bar, barH;
    // What the layout was made for.
    Font font;
    float fontScale = theme().textScale, wrapWidth = -1, widest = 0;
    int tabWidth = 0;
    bool wrap = true, stale = true, complete = false;
    float rowHeight = 18, ascent = 14, spaceWidth = 4;
    gfx_font *regular = nullptr, *bold = nullptr;
    // Editing.
    float goalX = -1;                       // column kept while moving up and down
    bool upstream = false;                  // caret at the end of a wrapped row
    bool caretOn = false;
    bool quiet = false;                     // the edit is ours: we report it when the caret is set
    int blinkTimer = 0, scrollTimer = 0;
    std::string highlight;
    bool matchCase = false;
    // Mouse.
    enum Drag { None, Select, MaybeMove, Moving } drag = None;
    int clicks = 1;
    size_t wordStart = 0, wordEnd = 0;      // what the first click selected
    Point last;
    size_t dropAt = TextDocument::npos;
    bool droppedHere = false;

    explicit Impl(TextView* view) : v(view), bar(view), barH(view, Axis::Horizontal) {}
    TextDocument& doc() const { return *v->document_; }

    // --- Layout ----------------------------------------------------------------------
    void metrics()
    {
        const Font& f = v->font;
        gfx_font* face = f.face();
        if (!stale && face == regular && f.size == font.size && f.weight == font.weight &&
            fontScale == theme().textScale && tabWidth == v->tabWidth && wrap == v->wrap)
            return;
        font = f;
        fontScale = theme().textScale;
        tabWidth = std::max(1, v->tabWidth);
        wrap = v->wrap;
        regular = face;
        bold = f.with(Weight::Bold).face();
        gfx_font_metrics m = gfx_font_measure(face, f.size);
        rowHeight = std::max(1.0f, std::ceil(f.lineHeight()));
        ascent = std::round((rowHeight - m.ascent - m.descent) / 2 + m.ascent);
        spaceWidth = std::max(1.0f, gfx_text_width(face, f.size, " ", 1));
        wrapWidth = -1;
        stale = false;
    }
    float gutter() const
    {
        if (!v->lineNumbers) return 0;
        int digits = 3;
        for (int n = doc().lineCount(); n >= 1000; n /= 10) digits++;
        return std::ceil(static_cast<float>(digits) * numberFont().width("0")) + 20;
    }
    Font numberFont() const { return font.sized(std::max(8.0f, font.size - 1)); }
    float left() const { return gutter() + v->padding.left; }
    float textWidth() const { return std::max(20.0f, v->bounds().w - left() - v->padding.right); }

    const TextView::Span* spanAt(const Line& line, int pos, int* border) const
    {
        auto it = std::upper_bound(line.spans.begin(), line.spans.end(), pos,
                                   [](int p, const TextView::Span& s) { return p < s.start; });
        if (it != line.spans.end()) *border = std::min(*border, it->start);
        if (it == line.spans.begin()) return nullptr;
        --it;
        if (pos >= it->start + it->length) return nullptr;
        *border = std::min(*border, it->start + it->length);
        return &*it;
    }
    // The text from `pos` that is drawn at once: up to a tab, the border of a
    // colour, or kPiece bytes.
    Piece nextPiece(const Line& line, int pos, int end, float x) const
    {
        Piece p;
        p.start = pos;
        p.x = x;
        if (line.text[static_cast<size_t>(pos)] == '\t') {
            float stop = spaceWidth * static_cast<float>(tabWidth);
            p.length = 1;
            p.tab = true;
            p.width = (std::floor((x + spaceWidth * 0.5f) / stop) + 1) * stop - x;
            return p;
        }
        int border = end;
        if (const TextView::Span* s = spanAt(line, pos, &border)) {
            p.color = s->color;
            p.bold = s->bold;
        }
        if (border - pos > kPiece) {
            border = static_cast<int>(utf::graphemeStart(line.text, static_cast<size_t>(pos + kPiece)));
            if (border <= pos) border = static_cast<int>(utf::nextGrapheme(line.text, static_cast<size_t>(pos)));
        }
        size_t tab = std::string_view(line.text).substr(0, static_cast<size_t>(border)).find('\t', static_cast<size_t>(pos));
        if (tab != std::string::npos) border = static_cast<int>(tab);
        p.length = border - pos;
        p.width = gfx_text_width(p.bold ? bold : regular, font.size, line.text.data() + pos, p.length);
        return p;
    }
    // Columns between characters inside a piece.
    float pieceX(const Line& line, const Piece& p, int column) const
    {
        if (column <= p.start) return p.x;
        if (column >= p.start + p.length) return p.x + p.width;
        return p.x + gfx_text_x_at(p.bold ? bold : regular, font.size, line.text.data() + p.start, p.length,
                                   column - p.start);
    }
    int pieceColumn(const Line& line, const Piece& p, float x) const    // nearest to x
    {
        if (p.tab) return x < p.x + p.width / 2 ? p.start : p.start + 1;
        int k = p.start + gfx_text_index_at(p.bold ? bold : regular, font.size, line.text.data() + p.start,
                                            p.length, x - p.x);
        size_t low = utf::graphemeStart(line.text, static_cast<size_t>(k));
        if (static_cast<int>(low) == k) return k;
        int high = static_cast<int>(utf::nextGrapheme(line.text, low));
        return x - pieceX(line, p, static_cast<int>(low)) < pieceX(line, p, high) - x ? static_cast<int>(low) : high;
    }
    // Finds the end of the row that starts at `start`.
    int breakRow(const Line& line, int start, float limit, float* width) const
    {
        const std::string& s = line.text;
        int size = static_cast<int>(s.size()), pos = start;
        float x = 0;
        while (pos < size) {
            Piece p = nextPiece(line, pos, size, x);
            if (x + p.width <= limit + 0.01f) {
                x += p.width;
                pos += p.length;
                continue;
            }
            int k = p.start;
            if (!p.tab) {
                k = pieceColumn(line, p, limit);
                while (k > p.start && pieceX(line, p, k) > limit)
                    k = static_cast<int>(utf::prevGrapheme(s, static_cast<size_t>(k)));
            }
            *width = pieceX(line, p, k);
            // Spaces hang over the edge; the next row starts with a word.
            int after = k;
            while (after < size && s[static_cast<size_t>(after)] == ' ') after++;
            if (after > k && after > start) return after;
            for (int b = k; b > start;) {
                size_t before = utf::charStart(s, static_cast<size_t>(b) - 1), next = static_cast<size_t>(b);
                size_t q = before;
                if (breakable(utf::decode(s, &q), utf::decode(s, &next))) return b;
                b = static_cast<int>(before);
            }
            return k > start ? k : static_cast<int>(utf::nextGrapheme(s, static_cast<size_t>(start)));
        }
        *width = x;
        return size;
    }
    float limitFor(const Line& line) const { return wrap || line.isLong() ? wrapWidth : 1e9f; }
    void breakLine(Line& line) const
    {
        line.breaks.assign(1, 0);
        line.width = 0;
        float limit = limitFor(line), w = 0;
        int size = static_cast<int>(line.text.size());
        for (int pos = 0; pos < size;) {
            pos = breakRow(line, pos, limit, &w);
            line.width = std::max(line.width, w);
            if (pos < size) line.breaks.push_back(pos);
        }
    }
    // Repeats the rows from the edit on until they fall into step with the old ones.
    void rebreakLong(Line& line, int start, int removed, int inserted) const
    {
        std::vector<int> old;
        old.swap(line.breaks);
        size_t keep = static_cast<size_t>(std::upper_bound(old.begin(), old.end(), start) - old.begin());
        keep = keep > 2 ? keep - 2 : 1;                 // a shorter word may fit the row before
        line.breaks.assign(old.begin(), old.begin() + static_cast<long>(keep));
        size_t match = keep;
        float limit = limitFor(line), w = 0;
        int size = static_cast<int>(line.text.size()), delta = inserted - removed;
        for (int pos = line.breaks.back(); pos < size;) {
            pos = breakRow(line, pos, limit, &w);
            if (pos >= size) break;
            while (match < old.size() && old[match] + delta < pos) match++;
            if (pos >= start + inserted && match < old.size() && old[match] >= start + removed &&
                old[match] + delta == pos) {
                for (; match < old.size(); match++) line.breaks.push_back(old[match] + delta);
                break;
            }
            line.breaks.push_back(pos);
        }
    }
    int estimate(size_t length) const
    {
        if (!wrap && length <= static_cast<size_t>(kLongLine)) return 1;
        float average = font.mono ? spaceWidth : font.size * 0.5f;
        return 1 + static_cast<int>(static_cast<double>(length) * average / std::max(20.0f, wrapWidth));
    }
    void measured(int number, int count)        // keeps the text on screen in place
    {
        bool above = static_cast<double>(rows.before(number)) * rowHeight < bar.offset() - v->padding.top;
        int change = rows.set(number, count, true);
        if (!change) return;
        geometry();
        if (above) bar.setOffset(bar.offset() + static_cast<double>(change) * rowHeight);
    }
    Line& line(int number)
    {
        auto it = cache.find(number);
        if (it != cache.end()) return it->second;
        if (cache.size() > 600) {
            for (auto i = cache.begin(); i != cache.end();) i = i->second.isLong() ? std::next(i) : cache.erase(i);
        }
        Line& l = cache[number];
        l.text = doc().lineText(number);
        // In a fixed-width font colours do not change the breaks.
        if (v->highlighter && !font.mono && !l.isLong()) highlightLine(number, l, l.spans);
        breakLine(l);
        measured(number, static_cast<int>(l.breaks.size()));
        if (!wrap && l.width > widest) widest = l.width, geometry();
        return l;
    }
    void highlightLine(int number, const Line& l, std::vector<Span>& spans) const
    {
        spans.clear();
        v->highlighter(number, l.text, spans);
        int at = 0, size = static_cast<int>(l.text.size());
        std::stable_sort(spans.begin(), spans.end(), [](const Span& a, const Span& b) { return a.start < b.start; });
        for (Span& s : spans) {                 // clip and separate whatever came back
            int end = std::min(size, std::max(0, s.start) + std::max(0, s.length));
            s.start = std::max(s.start, at);
            s.length = std::max(0, end - s.start);
            at = std::max(at, s.start + s.length);
        }
        spans.erase(std::remove_if(spans.begin(), spans.end(), [](const Span& s) { return s.length <= 0; }),
                    spans.end());
    }
    void geometry()
    {
        Rect area = v->bounds();
        bar.setGeometry(static_cast<double>(rows.total()) * rowHeight + v->padding.height(), area);
        float g = gutter();
        barH.setGeometry(wrap ? 0 : widest + v->padding.width() + 4, {area.x + g, area.y, area.w - g, area.h});
    }
    // Brings the layout up to date; called before anything that uses it.
    void ensure()
    {
        if (v->bounds().empty()) return;
        metrics();
        float width = textWidth();
        if (width != wrapWidth || rows.lines() != doc().lineCount()) {
            // Keep the first visible line where it is.
            double top = bar.offset() - v->padding.top;
            int anchor = wrapWidth > 0 && rows.lines() ? rows.lineAt(static_cast<int64_t>(top / rowHeight)) : 0;
            double rest = top - static_cast<double>(rows.before(anchor)) * rowHeight;
            bool anchored = wrapWidth > 0 && top > 0;
            wrapWidth = width;
            widest = 0;
            cache.clear();
            TextDocument& d = doc();
            rows.assign(d.lineCount(), [&](int i) { return estimate(d.lineEnd(i) - d.lineStart(i)); });
            complete = false;
            geometry();
            if (anchored) {
                line(anchor);
                bar.setOffset(static_cast<double>(rows.before(anchor)) * rowHeight + v->padding.top +
                              std::min(rest, static_cast<double>(rows.rows(anchor)) * rowHeight));
            }
        }
        if (!complete && doc().length() <= kMeasureAll) {
            for (int i = 0; i < rows.lines(); i++) {
                if (rows.exact(i)) continue;
                Line l;
                l.text = doc().lineText(i);
                breakLine(l);
                rows.set(i, static_cast<int>(l.breaks.size()), true);
                widest = std::max(widest, l.width);
            }
            complete = true;
        }
        geometry();
        // Every visible line must be exact before positions can be trusted.
        for (int pass = 0; pass < 4; pass++) {
            double before = bar.offset();
            int64_t total = rows.total();
            for (int n = firstLine(); n < rows.lines() && lineY(n) < v->bounds().h; n++) line(n);
            if (bar.offset() == before && rows.total() == total) break;
        }
    }
    int firstLine() const
    {
        return rows.lineAt(static_cast<int64_t>(std::max(0.0, bar.offset() - v->padding.top) / rowHeight));
    }
    float rowY(int64_t row) const
    {
        return static_cast<float>(static_cast<double>(row) * rowHeight - bar.offset()) + v->padding.top;
    }
    float lineY(int number) const { return rowY(rows.before(number)); }

    // --- Positions ----------------------------------------------------------------------
    struct Place {
        int line = 0, row = 0;                  // row inside the line
        float x = 0;                            // from the left edge of the text
    };
    Place place(size_t pos, bool atRowEnd)
    {
        Place p;
        p.line = doc().lineAt(pos);
        Line& l = line(p.line);
        int column = static_cast<int>(pos - doc().lineStart(p.line));
        p.row = l.rowAt(column);
        if (atRowEnd && p.row > 0 && l.rowStart(p.row) == column) p.row--;
        p.x = columnX(l, p.row, column);
        return p;
    }
    float columnX(const Line& l, int row, int column) const
    {
        float x = 0;
        int end = l.rowEnd(row);
        for (int pos = l.rowStart(row); pos < end && pos < column;) {
            Piece p = nextPiece(l, pos, end, x);
            if (column < pos + p.length) return pieceX(l, p, column);
            x += p.width;
            pos += p.length;
        }
        return x;
    }
    // The caret position nearest to x in a row.
    size_t columnAt(int number, int row, float x, bool* atRowEnd)
    {
        Line& l = line(number);
        row = std::clamp(row, 0, static_cast<int>(l.breaks.size()) - 1);
        int end = l.rowEnd(row), column = end;
        float at = 0;
        for (int pos = l.rowStart(row); pos < end;) {
            Piece p = nextPiece(l, pos, end, at);
            if (x < at + p.width) {
                column = x <= at ? pos : pieceColumn(l, p, x);
                break;
            }
            at += p.width;
            pos += p.length;
        }
        *atRowEnd = column == end && row + 1 < static_cast<int>(l.breaks.size());
        return doc().lineStart(number) + static_cast<size_t>(column);
    }
    size_t positionAt(Point p, bool* atRowEnd)
    {
        double y = p.y - v->padding.top + bar.offset();
        *atRowEnd = false;
        if (y < 0) y = 0;
        int64_t row = static_cast<int64_t>(y / rowHeight);
        if (row >= rows.total()) row = rows.total() - 1;
        int number = rows.lineAt(row);
        return columnAt(number, static_cast<int>(row - rows.before(number)), p.x - left() + static_cast<float>(barH.offset()),
                        atRowEnd);
    }
    Rect caret()
    {
        Place p = place(v->caret_, upstream);
        float x = left() + p.x - static_cast<float>(barH.offset());
        return {std::round(x * 2) / 2 - 0.5f, rowY(rows.before(p.line) + p.row), 1.5f, rowHeight};
    }

    // --- Changes ------------------------------------------------------------------------
    void edited(size_t start, size_t removed, size_t inserted)
    {
        TextDocument& d = doc();
        auto adjust = [&](size_t& p) {
            if (p >= start + removed) p = p - removed + inserted;
            else if (p > start) p = start + inserted;
        };
        size_t oldCaret = v->caret_, oldAnchor = v->anchor_;
        adjust(v->caret_);
        adjust(v->anchor_);
        if (rows.lines() > 0 && wrapWidth > 0 && !stale) {
            int first = d.lineAt(start), added = d.lineAt(start + inserted) - first;
            int gone = added - (d.lineCount() - rows.lines());
            if (first + gone < rows.lines()) {
                auto estimated = [&](int i) {
                    int n = first + 1 + i;
                    return estimate(d.lineEnd(n) - d.lineStart(n));
                };
                rows.erase(first + 1, gone);
                rows.insert(first + 1, added, estimated);
                rows.set(first, estimate(d.lineEnd(first) - d.lineStart(first)), false);
                updateCache(first, gone, added, start, removed, inserted);
                complete = complete && added == 0;
            } else {
                rows.assign(0, [](int) { return 1; });  // out of step: start over in ensure()
            }
        }
        goalX = -1;
        upstream = false;
        v->invalidate();
        if (quiet) return;
        ensure();
        if (v->onChange) v->onChange();
        if ((v->caret_ != oldCaret || v->anchor_ != oldAnchor) && v->onSelectionChange) v->onSelectionChange();
    }
    void updateCache(int first, int gone, int added, size_t start, size_t removed, size_t inserted)
    {
        TextDocument& d = doc();
        auto it = cache.find(first);
        if (it != cache.end() && it->second.isLong() && !gone && !added) {
            Line& l = it->second;
            int column = static_cast<int>(start - d.lineStart(first));
            l.text.replace(static_cast<size_t>(column), removed, d.text(start, start + inserted));
            if (l.isLong()) {
                rebreakLong(l, column, static_cast<int>(removed), static_cast<int>(inserted));
                rows.set(first, static_cast<int>(l.breaks.size()), true);
                return;
            }
        }
        cache.erase(first);
        if (!gone && !added) return;
        std::unordered_map<int, Line> moved;
        for (auto& [n, l] : cache) {
            if (n < first) moved.emplace(n, std::move(l));
            else if (n > first + gone) moved.emplace(n - gone + added, std::move(l));
        }
        cache.swap(moved);
    }
    // Runs an edit, puts the caret where `change` says and tells the application once.
    template <class F>
    void perform(F&& change)
    {
        uint64_t version = doc().version();
        size_t a = v->anchor_, c = v->caret_;
        quiet = true;
        v->caret_ = v->anchor_ = change();
        quiet = false;
        if (doc().version() == version) {
            v->anchor_ = a;
            v->caret_ = c;
            return;
        }
        ensure();
        reveal();
        restartBlink();
        if (v->onChange) v->onChange();
        if ((v->caret_ != c || v->anchor_ != a) && v->onSelectionChange) v->onSelectionChange();
    }
    void edit(size_t start, size_t end, std::string_view text, bool mergeable, size_t caretAt)
    {
        perform([&] {
            doc().replace(start, end, text, mergeable);
            return caretAt;
        });
    }
    void moveTo(size_t anchor, size_t caretAt, bool atRowEnd, bool scroll = true)
    {
        size_t length = doc().length();
        anchor = std::min(anchor, length);
        caretAt = std::min(caretAt, length);
        bool changed = anchor != v->anchor_ || caretAt != v->caret_;
        if (changed && doc().canUndo()) doc().replace(0, 0, {});    // typing elsewhere is a new step
        v->anchor_ = anchor;
        v->caret_ = caretAt;
        upstream = atRowEnd;
        goalX = -1;
        ensure();
        if (scroll) reveal();
        restartBlink();
        v->invalidate();
        if (changed && v->onSelectionChange) v->onSelectionChange();
    }
    void reveal()
    {
        if (v->bounds().empty()) return;
        // Measuring a line far away can move it, so look twice.
        for (int pass = 0; pass < 3; pass++) {
            Rect r = caret();
            double offset = bar.offset();
            float space = std::min(v->padding.top, 6.0f);
            if (r.h + 2 * space > v->bounds().h) space = 0;
            if (r.y < space) offset += r.y - space;
            else if (r.bottom() > v->bounds().h - space) offset += r.bottom() - v->bounds().h + space;
            if (pass == 0 && std::fabs(offset - bar.offset()) > 2 * v->bounds().h)
                offset += (r.y < 0 ? -0.4 : 0.4) * v->bounds().h;   // a jump: show the surroundings
            bool moved = std::fabs(offset - bar.offset()) > 0.5;
            if (moved) bar.scrollTo(std::round(offset));
            ensure();
            if (!moved) break;
        }
        Rect r = caret();
        float from = gutter() + 8, to = v->bounds().w - 16;
        if (barH.limit() > 0) {
            if (r.x < from) barH.scrollTo(std::floor(barH.offset() + r.x - from - 40));
            else if (r.x > to) barH.scrollTo(std::ceil(barH.offset() + r.x - to + 40));
        }
    }
    void restartBlink()
    {
        if (blinkTimer) stopTimer(blinkTimer);
        blinkTimer = 0;
        caretOn = v->focused() && !v->readOnly;
        if (!caretOn) return;
        blinkTimer = startTimer(530, true, [this] {
            if (v->focused() && !v->readOnly) {
                caretOn = !caretOn;
            } else {
                caretOn = false;
                stopTimer(blinkTimer);
                blinkTimer = 0;
            }
            invalidateCaret();
        });
    }
    void invalidateCaret()
    {
        Rect r = caret();
        v->invalidate({r.x - 1, r.y, r.w + 2, r.h});
    }

    // --- Movement ------------------------------------------------------------------------
    // Text around a position, enough for characters and words.
    size_t nextIn(size_t pos, size_t (*step)(std::string_view, size_t), size_t window) const
    {
        std::string s = doc().text(pos, pos + window);
        return pos + step(s, 0);
    }
    size_t previousIn(size_t pos, size_t (*step)(std::string_view, size_t), size_t window) const
    {
        size_t start = pos > window ? pos - window : 0;
        std::string s = doc().text(start, pos);
        size_t shift = 0;                       // do not start inside a character
        while (start > 0 && shift < 3 && shift < s.size() && (s[shift] & 0xC0) == 0x80) shift++;
        return start + shift + step(std::string_view(s).substr(shift), s.size() - shift);
    }
    size_t right(size_t p) const { return nextIn(p, utf::nextGrapheme, 256); }
    size_t leftOf(size_t p) const { return previousIn(p, utf::prevGrapheme, 256); }
    size_t wordRight(size_t p) const { return nextIn(p, utf::nextWord, 4096); }
    size_t wordLeft(size_t p) const { return previousIn(p, utf::prevWord, 4096); }

    void moveRows(int64_t count, bool extend)
    {
        Place p = place(v->caret_, upstream);
        float x = goalX >= 0 ? goalX : p.x;
        int64_t row = rows.before(p.line) + p.row + count;
        size_t target;
        bool atRowEnd = false;
        if (row < 0) {
            target = 0;
        } else if (row >= rows.total()) {
            target = doc().length();
        } else {
            int number = rows.lineAt(row);
            int64_t inside = row - rows.before(number);
            // An unseen line may turn out taller; its last row is the nearest one above.
            int known = rows.rows(number);
            line(number);
            if (count < 0 && !(inside < known - 1)) inside = rows.rows(number) - 1;
            target = columnAt(number, static_cast<int>(inside), x, &atRowEnd);
        }
        moveTo(extend ? v->anchor_ : target, target, atRowEnd);
        goalX = x;
    }
    void rowEdge(bool end, bool extend)
    {
        Place p = place(v->caret_, upstream);
        Line& l = line(p.line);
        size_t start = doc().lineStart(p.line);
        int column = static_cast<int>(v->caret_ - start), target;
        if (end) {
            target = l.rowEnd(p.row);
        } else {
            target = l.rowStart(p.row);
            if (p.row == 0) {                   // first the indentation, then the edge
                int indent = 0;
                while (indent < l.rowEnd(0) && (l.text[static_cast<size_t>(indent)] == ' ' ||
                                                l.text[static_cast<size_t>(indent)] == '\t'))
                    indent++;
                if (column != indent) target = indent;
            }
        }
        size_t to = start + static_cast<size_t>(target);
        moveTo(extend ? v->anchor_ : to, to, end && p.row + 1 < static_cast<int>(l.breaks.size()));
    }

    // --- Editing commands ------------------------------------------------------------------
    bool hasSelection() const { return v->caret_ != v->anchor_; }
    void type(std::string_view text)
    {
        size_t a = v->selectionStart(), b = v->selectionEnd();
        edit(a, b, text, true, a + text.size());
    }
    void erase(size_t from, size_t to)
    {
        if (hasSelection()) from = v->selectionStart(), to = v->selectionEnd();
        if (from < to) edit(from, to, {}, true, from);
    }
    void newline()
    {
        std::string indent;
        if (v->autoIndent) {
            size_t a = v->selectionStart(), start = doc().lineStart(doc().lineAt(a));
            std::string before = doc().text(start, std::min(a, start + 400));
            size_t n = 0;
            while (n < before.size() && (before[n] == ' ' || before[n] == '\t')) n++;
            indent = before.substr(0, n);
        }
        type("\n" + indent);
    }
    // Moves the selected lines by one tab stop.
    void indentLines(bool back)
    {
        TextDocument& d = doc();
        size_t a = v->selectionStart(), b = v->selectionEnd();
        int first = d.lineAt(a), last = d.lineAt(b);
        if (last > first && b == d.lineStart(last)) last--;
        size_t start = d.lineStart(first), end = d.lineEnd(last);
        std::string old = d.text(start, end), out;
        out.reserve(old.size() + 4 * static_cast<size_t>(last - first + 1));
        std::string unit = v->insertSpaces ? std::string(static_cast<size_t>(tabWidth), ' ') : "\t";
        size_t firstChange = 0;
        for (size_t p = 0; p <= old.size();) {
            size_t e = std::min(old.find('\n', p), old.size()), from = p;
            if (back) {
                int n = 0;
                while (from < e && n < tabWidth && old[from] == ' ') from++, n++;
                if (n == 0 && from < e && old[from] == '\t') from++;
                if (p == 0) firstChange = from;
            } else if (e > p) {
                out += unit;
                if (p == 0) firstChange = unit.size();
            }
            out.append(old, from, e - from);
            if (e < old.size()) out += '\n';
            p = e + 1;
        }
        if (out == old) return;
        bool collapsed = a == b;
        size_t column = a - start;
        size_t to = back ? start + (column > firstChange ? column - firstChange : 0) : a + firstChange;
        edit(start, end, out, false, collapsed ? to : start + out.size());
        if (!collapsed) moveTo(start, start + out.size(), false);
    }
    void moveLines(int direction)
    {
        TextDocument& d = doc();
        int first = d.lineAt(v->selectionStart()), last = d.lineAt(v->selectionEnd());
        if (last > first && v->selectionEnd() == d.lineStart(last)) last--;
        int other = direction < 0 ? first - 1 : last + 1;
        if (other < 0 || other >= d.lineCount()) return;
        std::string block = d.text(d.lineStart(first), d.lineEnd(last)), neighbour = d.lineText(other);
        size_t anchor = v->anchor_, caretAt = v->caret_, shift = neighbour.size() + 1;
        size_t start = d.lineStart(std::min(first, other)), end = d.lineEnd(std::max(last, other));
        edit(start, end, direction < 0 ? block + "\n" + neighbour : neighbour + "\n" + block, false, caretAt);
        if (direction < 0) moveTo(anchor - shift, caretAt - shift, false);
        else moveTo(anchor + shift, caretAt + shift, false);
    }

    // --- Mouse ----------------------------------------------------------------------------------
    void unitAt(size_t pos, size_t* start, size_t* end) const
    {
        TextDocument& d = doc();
        int number = d.lineAt(pos);
        size_t from = d.lineStart(number), to = d.lineEnd(number);
        if (clicks == 2) {
            size_t a = std::max(from, pos > 4096 ? pos - 4096 : 0), b = std::min(to, pos + 4096), s, e;
            utf::wordAt(d.text(a, b), pos - a, &s, &e);
            *start = a + s;
            *end = a + e;
        } else {
            *start = from;
            *end = number + 1 < d.lineCount() ? to + 1 : to;
        }
    }
    void selectTo(Point p)
    {
        bool atRowEnd;
        size_t pos = positionAt(p, &atRowEnd);
        if (clicks == 1) {
            moveTo(v->anchor_, pos, atRowEnd, false);
            return;
        }
        size_t a, b;
        unitAt(pos, &a, &b);
        if (a < wordStart) moveTo(wordEnd, a, false, false);
        else moveTo(wordStart, std::max(b, wordEnd), false, false);
    }
    void autoScroll()
    {
        float h = v->bounds().h, w = v->bounds().w;
        float dy = last.y < 0 ? last.y : last.y > h ? last.y - h : 0;
        float dx = last.x < gutter() ? last.x - gutter() : last.x > w ? last.x - w : 0;
        bool moved = dy != 0 && bar.scrollTo(bar.offset() + std::clamp(dy * 0.5f, -120.0f, 120.0f));
        moved |= dx != 0 && barH.scrollTo(barH.offset() + std::clamp(dx * 0.5f, -80.0f, 80.0f));
        if (moved) {
            ensure();
            selectTo(last);
        }
    }
    void stopAutoScroll()
    {
        if (scrollTimer) stopTimer(scrollTimer);
        scrollTimer = 0;
    }

    // --- Drawing -----------------------------------------------------------------------------------
    void fillRange(Painter& p, const Line& l, int row, float y, int from, int to, Color color, bool newlineMark)
    {
        int a = std::max(from, l.rowStart(row)), b = std::min(to, l.rowEnd(row));
        float x0 = left() - static_cast<float>(barH.offset());
        if (a > b || (a == b && !newlineMark)) return;
        float start = columnX(l, row, a), end = columnX(l, row, b) + (newlineMark ? kNewlineMark : 0);
        if (wrap) end = std::min(end, wrapWidth + kNewlineMark);
        p.fill({x0 + start, y, end - start, rowHeight}, color);
    }
    void paintRow(Painter& p, int number, const Line& l, int row, float y)
    {
        const Theme& t = theme();
        size_t lineStart = doc().lineStart(number);
        size_t a = v->selectionStart(), b = v->selectionEnd(), end = lineStart + l.text.size();
        if (!highlight.empty() && !l.isLong()) {
            std::string folded = matchCase ? l.text : utf::folded(l.text);
            std::string needle = matchCase ? highlight : utf::folded(highlight);
            // Offsets stay valid only while folding keeps the lengths.
            if (folded.size() == l.text.size())
                for (size_t k = folded.find(needle); k != std::string::npos; k = folded.find(needle, k + needle.size())) {
                    fillRange(p, l, row, y, static_cast<int>(k), static_cast<int>(k + needle.size()),
                              gfx_with_alpha(t.warning, t.dark ? 0.35f : 0.30f), false);
                }
        }
        if (a < b && a <= end && b > lineStart) {
            int from = a > lineStart ? static_cast<int>(a - lineStart) : 0;
            int to = static_cast<int>(std::min(b, end) - lineStart);
            bool mark = b > end && row + 1 == static_cast<int>(l.breaks.size());
            Color c = v->focused() || drag == Select ? t.textSelection : t.selectionInactive;
            fillRange(p, l, row, y, from, to, c, mark);
        }
        float x0 = left() - static_cast<float>(barH.offset()), x = 0;
        Color normal = v->enabled() ? t.text : t.textDisabled;
        gfx_rect clip = gfx_clip_bounds(p.canvas());
        for (int pos = l.rowStart(row), stop = l.rowEnd(row); pos < stop;) {
            Piece piece = nextPiece(l, pos, stop, x);
            Rect r{x0 + x, y, piece.width, rowHeight};
            if (!piece.tab && !gfx_rect_empty(clip) && p.visible({r.x - 4, r.y, r.w + 8, r.h}))
                gfx_draw_text(p.canvas(), piece.bold ? bold : regular, font.size, r.x, y + ascent,
                              l.text.data() + pos, piece.length,
                              piece.color && v->enabled() ? piece.color : normal);
            x += piece.width;
            pos += piece.length;
            if (!wrap && x0 + x > v->bounds().w) break;
        }
    }
    void paint(Painter& p)
    {
        const Theme& t = theme();
        Rect area = v->bounds();
        ensure();
        p.fill(area, v->background ? v->background : t.content);
        float g = gutter();
        int current = v->focused() ? doc().lineAt(v->caret_) : -1;
        p.save();
        p.clip(area);
        if (doc().length() == 0 && !v->placeholder.empty())
            p.textBox(v->placeholder, {left(), v->padding.top + (rowHeight - font.lineHeight()) / 2, textWidth(), area.h}, font,
                      t.textTertiary);
        if (v->highlightLine && current >= 0 && !hasSelection()) {
            Rect r{0, lineY(current), area.w, static_cast<float>(rows.rows(current)) * rowHeight};
            p.fill(r, gfx_with_alpha(t.text, 0.045f));
        }
        for (int n = firstLine(); n < rows.lines(); n++) {
            float y = lineY(n);
            if (y >= area.h) break;
            int count = rows.rows(n);
            if (!p.visible({0, y, area.w, static_cast<float>(count) * rowHeight})) continue;
            Line& l = line(n);
            if (v->highlighter && !l.isLong()) {
                std::vector<Span> spans;
                highlightLine(n, l, spans);
                if (!sameSpans(spans, l.spans)) {
                    l.spans.swap(spans);
                    if (!font.mono) breakLine(l);
                    if (static_cast<int>(l.breaks.size()) != count) {   // bold words are wider
                        measured(n, static_cast<int>(l.breaks.size()));
                        v->invalidate();
                    }
                }
            }
            p.save();
            if (g > 0 && !wrap) p.clip({g, 0, area.w - g, area.h});
            int from = std::max(0, static_cast<int>(-y / rowHeight));
            for (int row = from; row < static_cast<int>(l.breaks.size()); row++) {
                float ry = y + static_cast<float>(row) * rowHeight;
                if (ry >= area.h) break;
                if (p.visible({0, ry, area.w, rowHeight})) paintRow(p, n, l, row, ry);
            }
            p.restore();
            if (g > 0) {
                char number[16];
                snprintf(number, sizeof(number), "%d", n + 1);
                p.text(number, {0, y, g - 10, rowHeight}, numberFont(), n == current ? t.textSecondary : t.textTertiary,
                       TextAlign::Right);
            }
        }
        if (dropAt != TextDocument::npos) {
            Place at = place(dropAt, false);
            p.fill({std::round(left() + at.x - static_cast<float>(barH.offset())) - 1, rowY(rows.before(at.line) + at.row), 2,
                    rowHeight}, t.accent);
        } else if (caretOn && v->focused() && !v->readOnly) {
            Rect c = caret();
            if (c.x >= g - 1) p.fill(c, t.accentText);
        }
        p.restore();
    }
};

TextView::TextView(std::shared_ptr<TextDocument> document)
    : document_(document ? std::move(document) : std::make_shared<TextDocument>()), impl_(std::make_unique<Impl>(this))
{
    focusable = true;
    clips = true;
    impl_->observer = document_->observe([this](size_t start, size_t removed, size_t inserted) {
        impl_->edited(start, removed, inserted);
    });
    impl_->bar.onScroll = impl_->barH.onScroll = [this] {
        impl_->ensure();
        invalidate();
    };
}
TextView::~TextView()
{
    document_->unobserve(impl_->observer);
    if (impl_->blinkTimer) stopTimer(impl_->blinkTimer);
    impl_->stopAutoScroll();
}

void TextView::setText(std::string_view text)
{
    impl_->quiet = true;
    document_->setText(text);
    impl_->quiet = false;
    impl_->bar.setOffset(0);
    impl_->barH.setOffset(0);
    caret_ = anchor_ = 0;
    impl_->ensure();
    relayout();
    invalidate();
}
void TextView::select(size_t anchor, size_t caret) { impl_->moveTo(anchor, caret, false); }
std::string TextView::selectedText() const { return document_->text(selectionStart(), selectionEnd()); }
void TextView::insert(std::string_view text)
{
    size_t a = selectionStart();
    impl_->edit(a, selectionEnd(), text, false, a + text.size());
}
void TextView::copy()
{
    if (impl_->hasSelection()) clipboard::setText(selectedText());
}
void TextView::cut()
{
    if (!impl_->hasSelection() || readOnly) return;
    copy();
    insert({});
}
void TextView::paste()
{
    if (readOnly) return;
    clipboard::getText([this, alive = std::weak_ptr<int>(impl_->alive)](std::string text) {
        if (!alive.expired() && !text.empty()) insert(utf::clean(text, utf::Breaks::Keep));
    });
}
void TextView::undo()
{
    if (readOnly || !document_->canUndo()) return;
    impl_->perform([this] { return document_->undo(); });
}
void TextView::redo()
{
    if (readOnly || !document_->canRedo()) return;
    impl_->perform([this] { return document_->redo(); });
}
void TextView::selectAll() { impl_->moveTo(0, document_->length(), false, false); }

bool TextView::findNext(const std::string& needle, TextDocument::FindOptions options)
{
    size_t at = document_->find(needle, options.backwards ? selectionStart() : selectionEnd(), options);
    if (at == TextDocument::npos) return false;
    // Folded matches may be longer or shorter than the needle.
    size_t end = at;
    std::string found = document_->text(at, at + needle.size() * 4);
    for (int n = utf::length(needle); n > 0; n--) {
        size_t i = end - at;
        if (i >= found.size()) break;
        utf::decode(found, &i);
        end = at + i;
    }
    impl_->moveTo(at, end, false);
    return true;
}
int TextView::replaceAll(const std::string& needle, const std::string& replacement, TextDocument::FindOptions options,
                         size_t maxBytes)
{
    options.backwards = options.wrap = false;
    int count = 0, characters = utf::length(needle);
    size_t first = 0, copied = 0, from = 0;
    std::string out;                    // everything from the first to the last match
    for (;;) {
        size_t at = document_->find(needle, from, options);
        if (at == TextDocument::npos) break;
        size_t end = 0;
        std::string found = document_->text(at, at + needle.size() * 4);
        for (int n = characters; n > 0 && end < found.size(); n--) utf::decode(found, &end);
        if (count++ == 0) first = at;
        size_t gap = count == 1 ? 0 : at - copied;
        if (first > maxBytes || gap > maxBytes - first - out.size() ||
            replacement.size() > maxBytes - first - out.size() - gap) return -1;
        if (gap) out += document_->text(copied, at);
        out += replacement;
        copied = from = at + end;
    }
    if (count && document_->length() - copied > maxBytes - first - out.size()) return -1;
    if (count) impl_->edit(first, copied, out, false, first + out.size());
    return count;
}
void TextView::setHighlight(const std::string& needle, bool matchCase)
{
    impl_->matchCase = matchCase;
    impl_->highlight = needle;
    invalidate();
}
void TextView::scrollToLine(int line)
{
    impl_->ensure();
    line = std::clamp(line, 0, document_->lineCount() - 1);
    for (int pass = 0; pass < 2; pass++) {
        impl_->bar.scrollTo(static_cast<double>(impl_->rows.before(line)) * impl_->rowHeight);
        impl_->ensure();
    }
    invalidate();
}

Size TextView::measure(Size available)
{
    impl_->metrics();
    Size s{std::min(available.w, 320.0f), std::min(available.h, 5 * impl_->rowHeight + padding.height())};
    if (document_->length() > kMeasureAll) {
        s.h = std::max(s.h, available.h < 1e5f ? available.h : 600);
        return s;
    }
    // As high as the text at this width, for texts that scroll with their page.
    Impl trial(this);
    trial.metrics();
    trial.wrapWidth = std::max(20.0f, s.w - impl_->left() - padding.right);
    int rows = 0;
    for (int i = 0; i < document_->lineCount(); i++) {
        Line l;
        l.text = document_->lineText(i);
        trial.breakLine(l);
        rows += static_cast<int>(l.breaks.size());
    }
    s.h = std::min(available.h, std::max(s.h, static_cast<float>(rows) * impl_->rowHeight + padding.height()));
    return s;
}
void TextView::arrange()
{
    impl_->ensure();
}
void TextView::themeChanged()
{
    font.size *= theme().textScale / impl_->fontScale;
    impl_->stale = true;
    View::themeChanged();
}
void TextView::paint(Painter& p) { impl_->paint(p); }
void TextView::paintOver(Painter& p)
{
    impl_->bar.paint(p);
    impl_->barH.paint(p);
}
Rect TextView::caretRect() const { return impl_->caret(); }

bool TextView::mouseDown(const MouseEvent& e)
{
    if (e.button != 1) return false;
    Impl& d = *impl_;
    if (d.bar.mouseDown(e.pos) || d.barH.mouseDown(e.pos)) return true;
    focus();
    d.ensure();
    bool atRowEnd;
    size_t pos = d.positionAt(e.pos, &atRowEnd);
    d.last = e.pos;
    d.clicks = e.pos.x < d.gutter() ? 3 : (e.clicks - 1) % 3 + 1;
    if (d.clicks == 1 && !e.mods.shift && d.hasSelection() && pos >= selectionStart() && pos < selectionEnd()) {
        d.drag = Impl::MaybeMove;               // press on the selection: drag it, or click
        return true;
    }
    d.drag = Impl::Select;
    if (d.clicks == 1) {
        d.moveTo(e.mods.shift ? anchor_ : pos, pos, atRowEnd, false);
    } else {
        d.unitAt(pos, &d.wordStart, &d.wordEnd);
        d.moveTo(d.wordStart, d.wordEnd, false, false);
    }
    return true;
}
void TextView::mouseDrag(const MouseEvent& e)
{
    Impl& d = *impl_;
    if (d.bar.dragging()) return d.bar.drag(e.pos);
    if (d.barH.dragging()) return d.barH.drag(e.pos);
    if (d.drag == Impl::MaybeMove) {
        if (std::fabs(e.pos.x - d.last.x) + std::fabs(e.pos.y - d.last.y) < 5) return;
        d.drag = Impl::Moving;
        d.droppedHere = false;
        std::string text = selectedText();
        // A small picture of the beginning of the text.
        std::string label = utf::clean(std::string_view(text).substr(0, utf::graphemeStart(text, 60)), utf::Breaks::Space);
        Font f = theme().body;
        float scale = window() ? window()->scale() : 1, w = std::min(240.0f, f.width(label) + 16), h = f.lineHeight() + 8;
        gfx_surface* s = gfx_surface_create(static_cast<int>(std::ceil(w * scale)), static_cast<int>(std::ceil(h * scale)));
        if (s) {
            gfx_canvas canvas;
            gfx_canvas_init(&canvas, s);
            gfx_scale_by(&canvas, scale, scale);
            Painter p(&canvas);
            p.fill({0, 0, w, h}, 6, theme().tooltip);
            p.text(label, {8, 0, w - 16, h}, f, 0xFFF7F5F1);
            gfx_canvas_finish(&canvas);
        }
        startDrag(DataBundle::text(text), Image(s), {8, h / 2}, readOnly ? DropCopy : DropCopy | DropMove,
                  [this](int action) {
                      if (action == DropMove && !impl_->droppedHere && !readOnly) insert({});
                      impl_->drag = Impl::None;
                  });
        return;
    }
    if (d.drag != Impl::Select) return;
    d.last = e.pos;
    d.selectTo(e.pos);
    Rect inner{d.gutter(), 0, bounds().w - d.gutter(), bounds().h};
    if (inner.contains(e.pos)) d.stopAutoScroll();
    else if (!d.scrollTimer) d.scrollTimer = startTimer(30, true, [this] { impl_->autoScroll(); });
}
void TextView::mouseUp(const MouseEvent& e)
{
    Impl& d = *impl_;
    d.bar.mouseUp();
    d.barH.mouseUp();
    d.stopAutoScroll();
    if (d.drag == Impl::MaybeMove) {
        bool atRowEnd;
        size_t pos = d.positionAt(e.pos, &atRowEnd);
        d.moveTo(pos, pos, atRowEnd);
    }
    if (d.drag != Impl::Moving) d.drag = Impl::None;
    invalidate();
}
void TextView::mouseMove(const MouseEvent& e)
{
    impl_->bar.mouseMove(e.pos);
    impl_->barH.mouseMove(e.pos);
}
void TextView::mouseLeave()
{
    impl_->bar.mouseLeave();
    impl_->barH.mouseLeave();
}
bool TextView::scroll(const ScrollEvent& e)
{
    impl_->ensure();
    float dx = e.dx, dy = e.dy;
    if (e.mods.shift && dx == 0) std::swap(dx, dy);
    bool moved = impl_->bar.wheel(dy);
    moved |= impl_->barH.wheel(dx);
    if (moved) {
        impl_->ensure();
        invalidate();
    }
    return moved;
}

bool TextView::keyDown(const KeyEvent& e)
{
    Impl& d = *impl_;
    TextDocument& text = *document_;
    Mods m = e.mods;
    bool ctrl = m.ctrl && !m.alt && !m.super, plain = !m.ctrl && !m.alt && !m.super, shift = m.shift;
    d.ensure();
    if (ctrl) {
        switch (e.base) {
        case 'a': if (shift) break; selectAll(); return true;
        case 'c': if (shift) break; copy(); return true;
        case 'x': if (shift || readOnly) break; cut(); return true;
        case 'v': if (readOnly) break; paste(); return true;
        case 'z': if (readOnly) break; shift ? redo() : undo(); return true;
        case 'y': if (shift || readOnly) break; redo(); return true;
        }
    }
    if (!plain && !ctrl && !(m.alt && !m.ctrl && !m.super && !shift)) {
        // AltGr arrives as Ctrl+Alt on some layouts; it types.
        if (!(m.ctrl && m.alt) || e.text.empty()) return false;
    }
    float page = std::max(1.0f, std::floor((bounds().h - padding.height()) / d.rowHeight) - 1);
    if (readOnly && !shift && (plain || ctrl)) {        // a viewer scrolls, there is no caret
        double to = d.bar.offset();
        switch (e.code) {
        case KEY_UP: to -= 2 * d.rowHeight; break;
        case KEY_DOWN: to += 2 * d.rowHeight; break;
        case KEY_PAGEUP: to -= page * d.rowHeight; break;
        case KEY_PAGEDOWN: case KEY_SPACE: to += page * d.rowHeight; break;
        case KEY_HOME: to = 0; break;
        case KEY_END: to = d.bar.content(); break;
        default: return false;
        }
        if (d.bar.scrollTo(to)) {
            d.ensure();
            invalidate();
        }
        return true;
    }
    size_t start = selectionStart(), end = selectionEnd();
    auto go = [&](size_t to) { d.moveTo(shift ? anchor_ : to, to, false); };
    if (m.alt && !m.ctrl) {
        if ((e.code == KEY_UP || e.code == KEY_DOWN) && !readOnly) {
            d.moveLines(e.code == KEY_UP ? -1 : 1);
            return true;
        }
        return false;
    }
    switch (e.code) {
    case KEY_LEFT:
        if (ctrl) go(d.wordLeft(caret_));
        else go(!shift && d.hasSelection() ? start : d.leftOf(caret_));
        return true;
    case KEY_RIGHT:
        if (ctrl) go(d.wordRight(caret_));
        else go(!shift && d.hasSelection() ? end : d.right(caret_));
        return true;
    case KEY_UP:
    case KEY_DOWN: {
        int direction = e.code == KEY_UP ? -1 : 1;
        if (ctrl) {                                     // the view moves, the caret stays
            if (d.bar.scrollTo(d.bar.offset() + direction * d.rowHeight)) {
                d.ensure();
                invalidate();
            }
        } else {
            d.moveRows(direction, shift);
        }
        return true;
    }
    case KEY_PAGEUP:
    case KEY_PAGEDOWN: {
        float by = e.code == KEY_PAGEUP ? -page : page;
        d.bar.scrollTo(d.bar.offset() + by * d.rowHeight);
        d.ensure();
        d.moveRows(static_cast<int64_t>(by), shift);
        return true;
    }
    case KEY_HOME:
        if (ctrl) go(0);
        else d.rowEdge(false, shift);
        return true;
    case KEY_END:
        if (ctrl) go(text.length());
        else d.rowEdge(true, shift);
        return true;
    }
    if (readOnly) return false;
    switch (e.code) {
    case KEY_BACKSPACE: d.erase(ctrl ? d.wordLeft(caret_) : d.leftOf(caret_), caret_); return true;
    case KEY_DELETE:
        if (shift && d.hasSelection()) cut();
        else d.erase(caret_, ctrl ? d.wordRight(caret_) : d.right(caret_));
        return true;
    case KEY_INSERT:
        if (shift) paste();
        else if (ctrl) copy();
        return true;
    case KEY_ENTER:
    case KEY_KPENTER:
        if (ctrl) return false;                         // often "send" or "run"
        d.newline();
        return true;
    case KEY_TAB:
        if (ctrl) return false;
        if (shift || text.lineAt(start) != text.lineAt(end)) {
            d.indentLines(shift);
        } else if (insertSpaces) {
            int column = static_cast<int>(utf::length(text.text(text.lineStart(text.lineAt(start)), start)));
            d.type(std::string(static_cast<size_t>(d.tabWidth - column % d.tabWidth), ' '));
        } else {
            d.type("\t");
        }
        return true;
    }
    if (ctrl || e.text.empty() || static_cast<unsigned char>(e.text[0]) < 0x20 || e.text[0] == 0x7F) return false;
    d.type(e.text);
    return true;
}

bool TextView::contextMenuAt(Point p)
{
    if (contextMenu) return View::contextMenuAt(p);
    Impl& d = *impl_;
    d.ensure();
    if (focusRingVisible()) p = {d.caret().x, d.caret().bottom()};     // with the menu key
    focus();
    bool atRowEnd;
    size_t pos = d.positionAt(p, &atRowEnd);
    if (pos < selectionStart() || pos > selectionEnd()) d.moveTo(pos, pos, atRowEnd);
    bool selection = d.hasSelection();
    std::vector<MenuItem> items;
    auto item = [&](const char* title, std::function<void()> action, const char* key, const char* icon, bool enabled) {
        items.emplace_back(tr(title), std::move(action), Shortcut(key), Icon(icon));
        items.back().enabled = enabled;
    };
    if (!readOnly) {
        item("Undo", [this] { undo(); }, "Ctrl+Z", "symbols/undo", document_->canUndo());
        item("Redo", [this] { redo(); }, "Ctrl+Shift+Z", "symbols/redo", document_->canRedo());
        items.push_back(MenuItem::line());
        item("Cut", [this] { cut(); }, "Ctrl+X", "symbols/cut", selection);
    }
    item("Copy", [this] { copy(); }, "Ctrl+C", "symbols/copy", selection);
    if (!readOnly) item("Paste", [this] { paste(); }, "Ctrl+V", "symbols/paste", clipboard::has("text/plain"));
    items.push_back(MenuItem::line());
    item("Select All", [this] { selectAll(); }, "Ctrl+A", "symbols/select-all", document_->length() > 0);
    Menu(std::move(items)).popup(this, p);
    return true;
}
void TextView::focusChanged(bool focused)
{
    impl_->restartBlink();
    invalidate();
}
Cursor TextView::cursorAt(Point p)
{
    if (impl_->bar.contains(p) || impl_->barH.contains(p) || p.x < impl_->gutter()) return Cursor::Arrow;
    return Cursor::Text;
}

int TextView::dragOver(const DragEvent& e)
{
    if (readOnly || !e.data || !e.data->has("text/plain")) return DropNone;
    bool atRowEnd;
    impl_->ensure();
    impl_->dropAt = impl_->positionAt(e.pos, &atRowEnd);
    invalidate();
    bool own = impl_->drag == Impl::Moving;
    if (own && !e.mods.ctrl && (e.offered & DropMove)) return DropMove;
    return e.offered & DropCopy ? DropCopy : e.offered & DropMove;
}
void TextView::dragLeave()
{
    impl_->dropAt = TextDocument::npos;
    invalidate();
}
int TextView::dropped(const DragEvent& e)
{
    int action = dragOver(e);
    size_t at = impl_->dropAt;
    dragLeave();
    const std::string* data = e.data ? e.data->get("text/plain") : nullptr;
    if (action == DropNone || !data || at == TextDocument::npos) return DropNone;
    std::string text = utf::clean(*data, utf::Breaks::Keep);
    if (impl_->drag == Impl::Moving && action == DropMove) {
        impl_->droppedHere = true;              // done here in one step, not by the source
        size_t a = selectionStart(), b = selectionEnd();
        if (at >= a && at <= b) return DropNone;
        impl_->perform([&] {
            document_->beginGroup();
            document_->replace(at, at, text);
            if (at < a) a += text.size(), b += text.size();
            else at -= b - a;
            document_->replace(a, b, {});
            document_->endGroup();
            return at;
        });
    } else {
        impl_->edit(at, at, text, false, at + text.size());
    }
    focus();
    impl_->moveTo(at, at + text.size(), false);
    return action;
}

}  // namespace mk
