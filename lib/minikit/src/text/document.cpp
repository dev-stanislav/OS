// TextDocument: a gap buffer with a gap-buffered line index.
//
// Edits near the previous one cost nothing but the edit itself; a jump moves
// the bytes and line entries in between, a few milliseconds even in files of
// tens of megabytes.  Line starts behind the gap are stored as distances from
// the end of the text, so an edit never has to renumber the following lines.
#include <minikit/text.h>

#include <cstdlib>
#include <cstring>

#include "unicode.h"

namespace mk {

struct TextDocument::Impl {
    // --- Bytes ---
    char* data = nullptr;
    size_t capacity = 0, gap = 0, gapEnd = 0;       // text = [0, gap) + [gapEnd, capacity)

    ~Impl() { free(data); }
    size_t length() const { return capacity - (gapEnd - gap); }
    void moveGap(size_t to)
    {
        if (to < gap) {
            size_t n = gap - to;
            memmove(data + gapEnd - n, data + to, n);
            gap -= n;
            gapEnd -= n;
        } else if (to > gap) {
            size_t n = to - gap;
            memmove(data + gap, data + gapEnd, n);
            gap += n;
            gapEnd += n;
        }
    }
    bool reserve(size_t extra)
    {
        if (gapEnd - gap >= extra) return true;
        size_t used = length(), spare = used / 8 + 1024;
        if (extra > SIZE_MAX / 2 - used - spare) return false;
        size_t size = used + extra + spare, tail = capacity - gapEnd;
        char* bigger = static_cast<char*>(malloc(size));
        if (!bigger) return false;
        if (gap) memcpy(bigger, data, gap);
        if (tail) memcpy(bigger + size - tail, data + gapEnd, tail);
        free(data);
        data = bigger;
        gapEnd = size - tail;
        capacity = size;
        return true;
    }
    void copy(size_t start, size_t end, char* out) const
    {
        if (start < gap) {
            size_t n = std::min(end, gap) - start;
            memcpy(out, data + start, n);
            out += n;
            start += n;
        }
        if (start < end) memcpy(out, data + (gapEnd - gap) + start, end - start);
    }

    // --- Lines ---
    std::vector<size_t> starts = std::vector<size_t>(16);
    size_t lineGap = 1, lineGapEnd = 16;            // entry 0 (offset 0) is never behind it
    int lines() const { return static_cast<int>(starts.size() - (lineGapEnd - lineGap)); }
    size_t lineStart(size_t line) const
    {
        return line < lineGap ? starts[line] : length() - starts[line + (lineGapEnd - lineGap)];
    }
    void moveLineGap(size_t to)
    {
        size_t total = length();
        while (lineGap > to) starts[--lineGapEnd] = total - starts[--lineGap];
        while (lineGap < to) starts[lineGap++] = total - starts[lineGapEnd++];
    }
    void reserveLines(size_t extra)
    {
        if (lineGapEnd - lineGap >= extra) return;
        size_t tail = starts.size() - lineGapEnd, size = starts.size() + extra + starts.size() / 4;
        std::vector<size_t> bigger(size);
        std::copy(starts.begin(), starts.begin() + static_cast<long>(lineGap), bigger.begin());
        std::copy(starts.end() - static_cast<long>(tail), starts.end(), bigger.end() - static_cast<long>(tail));
        starts.swap(bigger);
        lineGapEnd = size - tail;
    }
    int lineAt(size_t pos) const
    {
        size_t low = 0, high = static_cast<size_t>(lines());
        while (high - low > 1) {
            size_t mid = (low + high) / 2;
            if (lineStart(mid) <= pos) low = mid;
            else high = mid;
        }
        return static_cast<int>(low);
    }

    // --- Editing ---
    struct Edit {
        size_t start;
        std::string removed, inserted;
        uint32_t group;
        bool mergeable;
    };
    std::vector<Edit> edits;
    size_t applied = 0, saved = 0;                  // npos: that state is gone
    uint32_t group = 0;
    int depth = 0;
    bool sealed = false;                            // the next edit starts a new group
    uint64_t version = 1;
    std::vector<std::pair<int, EditCallback>> observers;
    int nextObserver = 1;

    // Changes the text without recording it.
    bool apply(size_t start, size_t end, std::string_view text)
    {
        size_t first = static_cast<size_t>(lineAt(start)), last = static_cast<size_t>(lineAt(end));
        if (text.size() > end - start && !reserve(text.size() - (end - start))) return false;
        moveLineGap(first + 1);
        lineGapEnd += last - first;
        // Remove what is on both sides of the gap without moving it when the
        // edit touches it (typing, backspace, delete).
        if (gap < start || gap > end) moveGap(end);
        gapEnd += end - gap;
        gap = start;
        if (!text.empty()) memcpy(data + gap, text.data(), text.size());
        gap += text.size();
        size_t count = 0;
        for (size_t i = 0; i < text.size(); i++) count += text[i] == '\n';
        reserveLines(count);
        for (size_t i = 0; count && i < text.size(); i++) {
            if (text[i] != '\n') continue;
            starts[lineGap++] = start + i + 1;
            count--;
        }
        version++;
        return true;
    }

    // --- Searching ---
    struct Needle {
        std::string bytes;
        std::vector<char32_t> chars;                // folded, for caseless search
        bool matchCase, wholeWord;
        bool firstByte[256];
    };
    Needle prepare(std::string_view text, const FindOptions& o) const
    {
        Needle n;
        n.bytes = std::string(text);
        n.matchCase = o.matchCase;
        n.wholeWord = o.wholeWord;
        for (size_t i = 0; !o.matchCase && i < text.size();) n.chars.push_back(utf::fold(utf::decode(text, &i)));
        for (int b = 0; b < 256; b++) {
            unsigned char c = static_cast<unsigned char>(b);
            // Folding never turns a non-ASCII character into an ASCII one.
            n.firstByte[b] = o.matchCase ? c == static_cast<unsigned char>(text[0])
                             : n.chars[0] < 0x80 ? utf::fold(c) == n.chars[0]
                                                 : c >= 0x80;
        }
        return n;
    }
    // The text must be contiguous (gap at the end).  Returns the end or npos.
    size_t matchAt(const Needle& n, std::string_view s, size_t pos) const
    {
        size_t end = pos;
        if (n.matchCase) {
            if (s.size() - pos < n.bytes.size() || memcmp(s.data() + pos, n.bytes.data(), n.bytes.size()))
                return npos;
            end += n.bytes.size();
        } else {
            for (char32_t c : n.chars)
                if (end >= s.size() || utf::fold(utf::decode(s, &end)) != c) return npos;
        }
        if (n.wholeWord) {
            size_t p = pos;
            if (pos > 0 && utf::isWord(utf::decode(s, &p))) {
                p = utf::charStart(s, pos - 1);
                if (utf::isWord(utf::decode(s, &p))) return npos;
            }
            p = utf::charStart(s, end - 1);
            if (end < s.size() && utf::isWord(utf::decode(s, &p))) {
                p = end;
                if (utf::isWord(utf::decode(s, &p))) return npos;
            }
        }
        return end;
    }
};

TextDocument::TextDocument() : impl_(std::make_unique<Impl>()) {}
TextDocument::~TextDocument() = default;

int TextDocument::observe(EditCallback callback)
{
    impl_->observers.emplace_back(impl_->nextObserver, std::move(callback));
    return impl_->nextObserver++;
}
void TextDocument::unobserve(int id)
{
    auto& all = impl_->observers;
    all.erase(std::remove_if(all.begin(), all.end(), [id](const auto& o) { return o.first == id; }), all.end());
}
void TextDocument::notify(size_t start, size_t removed, size_t inserted)
{
    // Views first: the application may ask them about the new text.
    for (size_t i = 0; i < impl_->observers.size(); i++) impl_->observers[i].second(start, removed, inserted);
    if (onEdit) onEdit(start, removed, inserted);
}

void TextDocument::setText(std::string_view text)
{
    Impl& d = *impl_;
    size_t old = d.length();
    if (!d.apply(0, old, text)) return;
    d.edits.clear();
    d.applied = d.saved = 0;
    d.sealed = false;
    notify(0, old, text.size());
}
std::string TextDocument::text() const { return text(0, length()); }
std::string TextDocument::text(size_t start, size_t end) const
{
    end = std::min(end, length());
    if (start >= end) return {};
    std::string out(end - start, '\0');
    impl_->copy(start, end, out.data());
    return out;
}
size_t TextDocument::length() const { return impl_->length(); }
int TextDocument::lineCount() const { return impl_->lines(); }
size_t TextDocument::lineStart(int line) const
{
    if (line <= 0) return 0;
    return line < impl_->lines() ? impl_->lineStart(static_cast<size_t>(line)) : length();
}
size_t TextDocument::lineEnd(int line) const
{
    line = std::max(line, 0);
    return line + 1 < impl_->lines() ? impl_->lineStart(static_cast<size_t>(line) + 1) - 1 : length();
}
int TextDocument::lineAt(size_t position) const { return impl_->lineAt(std::min(position, length())); }
std::string TextDocument::lineText(int line) const { return text(lineStart(line), lineEnd(line)); }

void TextDocument::replace(size_t start, size_t end, std::string_view text, bool mergeable)
{
    Impl& d = *impl_;
    end = std::min(end, length());
    start = std::min(start, end);
    if (start == end && text.empty()) {             // documented: separates undo steps
        d.sealed = true;
        return;
    }
    Impl::Edit edit{start, this->text(start, end), std::string(text), d.group, mergeable};
    if (!d.apply(start, end, edit.inserted)) return;

    if (d.applied < d.edits.size()) {               // a new edit after undo drops the redo part
        d.edits.resize(d.applied);
        if (d.saved != npos && d.saved > d.applied) d.saved = npos;
    }
    bool merged = false;
    if (mergeable && !d.sealed && d.applied > 0 && d.applied != d.saved && edit.inserted != "\n") {
        Impl::Edit& last = d.edits.back();
        bool sameGroup = d.depth == 0 || last.group == d.group;
        if (last.mergeable && sameGroup && last.inserted.size() + last.removed.size() < 2000) {
            if (edit.removed.empty() && start == last.start + last.inserted.size() && !last.inserted.empty()) {
                // A step is about a word: stop in front of the next one.
                char a = last.inserted.back(), b = edit.inserted[0];
                if (a != '\n' && !(a == ' ' && b != ' ')) {
                    last.inserted += edit.inserted;
                    merged = true;
                }
            } else if (edit.inserted.empty() && last.inserted.empty()) {
                if (end == last.start) {            // backspace
                    last.removed.insert(0, edit.removed);
                    last.start = start;
                    merged = true;
                } else if (start == last.start) {   // delete
                    last.removed += edit.removed;
                    merged = true;
                }
            }
        }
    }
    if (!merged) {
        if (d.depth == 0) edit.group = ++d.group;
        d.edits.push_back(std::move(edit));
        d.applied++;
    }
    d.sealed = false;
    notify(start, end - start, text.size());
}
void TextDocument::beginGroup()
{
    if (impl_->depth++ == 0) impl_->group++;
}
void TextDocument::endGroup()
{
    if (impl_->depth > 0 && --impl_->depth == 0) impl_->sealed = true;
}
bool TextDocument::canUndo() const { return impl_->applied > 0; }
bool TextDocument::canRedo() const { return impl_->applied < impl_->edits.size(); }

size_t TextDocument::undo()
{
    Impl& d = *impl_;
    size_t caret = npos;
    uint32_t group = d.applied ? d.edits[d.applied - 1].group : 0;
    while (d.applied > 0 && d.edits[d.applied - 1].group == group) {
        Impl::Edit& e = d.edits[d.applied - 1];
        if (!d.apply(e.start, e.start + e.inserted.size(), e.removed)) break;
        d.applied--;
        caret = e.start + e.removed.size();
        notify(e.start, e.inserted.size(), e.removed.size());
    }
    d.sealed = true;
    return caret;
}
size_t TextDocument::redo()
{
    Impl& d = *impl_;
    size_t caret = npos;
    uint32_t group = canRedo() ? d.edits[d.applied].group : 0;
    while (d.applied < d.edits.size() && d.edits[d.applied].group == group) {
        Impl::Edit& e = d.edits[d.applied];
        if (!d.apply(e.start, e.start + e.removed.size(), e.inserted)) break;
        d.applied++;
        caret = e.start + e.inserted.size();
        notify(e.start, e.removed.size(), e.inserted.size());
    }
    d.sealed = true;
    return caret;
}
bool TextDocument::modified() const { return impl_->applied != impl_->saved; }
void TextDocument::markSaved() { impl_->saved = impl_->applied; }
uint64_t TextDocument::version() const { return impl_->version; }

size_t TextDocument::find(std::string_view needle, size_t from, FindOptions o) const
{
    if (needle.empty()) return npos;
    impl_->moveGap(length());                       // contiguous; the text stays the same
    std::string_view s(impl_->data, length());
    from = std::min(from, s.size());
    Impl::Needle n = impl_->prepare(needle, o);

    auto forwards = [&](size_t start, size_t stop) {    // match starting in [start, stop)
        for (size_t p = start; p < stop; p++) {
            if (o.matchCase) {
                const void* hit = memchr(s.data() + p, n.bytes[0], stop - p);
                if (!hit) return npos;
                p = static_cast<size_t>(static_cast<const char*>(hit) - s.data());
            } else {
                while (p < stop && !n.firstByte[static_cast<unsigned char>(s[p])]) p++;
                if (p >= stop) return npos;
            }
            if (impl_->matchAt(n, s, p) != npos) return p;
        }
        return npos;
    };
    auto backwards = [&](size_t start, size_t limit) {  // starts at or after, ends by limit
        for (size_t p = limit; p-- > start;) {
            if (!n.firstByte[static_cast<unsigned char>(s[p])]) continue;
            size_t end = impl_->matchAt(n, s, p);
            if (end != npos && end <= limit) return p;
        }
        return npos;
    };
    size_t hit;
    if (o.backwards) {
        hit = backwards(0, from);
        if (hit == npos && o.wrap) hit = backwards(0, s.size());
    } else {
        hit = forwards(from, s.size());
        if (hit == npos && o.wrap) hit = forwards(0, from);
    }
    return hit;
}

}  // namespace mk
