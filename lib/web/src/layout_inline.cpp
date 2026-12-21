// Inline formatting: white space processing, line breaking, vertical and
// horizontal alignment of line boxes.
#include "layout_impl.h"

namespace web {

namespace {

float lineHeightOf(const ComputedStyle& s, const Font& f) {
    switch (s.lineHeight.kind) {
    case Length::Px: return s.lineHeight.v;
    case Length::None: return s.lineHeight.v * s.fontSize;      // a number
    default: return f.normalLineHeight();
    }
}

bool isCjk(uint32_t c) {
    return (c >= 0x2E80 && c <= 0x9FFF) || (c >= 0xAC00 && c <= 0xD7AF) || (c >= 0xF900 && c <= 0xFAFF) ||
           (c >= 0xFF00 && c <= 0xFFEF && !(c >= 0xFF61 && c <= 0xFF9F)) || (c >= 0x20000 && c <= 0x3FFFF);
}
bool isWordChar(uint32_t c) { return c >= 0x80 ? c != 0xA0 && c != 0x2014 : isAlnum(char(c)); }

struct TextState {      // carried from one text node to the next in a run
    bool prevSpace = true;
    bool prevWord = false;
    int column = 0;
};

// White space collapsing, text-transform and removal of invisible break
// characters; the result is what gets measured and painted.
void prepareText(Box* t, TextState& st) {
    const ComputedStyle& s = *t->style;
    std::string generated;
    const std::string* source;
    if (t->node && t->node->isText()) {
        source = &static_cast<Text*>(t->node)->data;
    } else {
        generated = t->text;
        source = &generated;
    }
    bool keepSpaces = s.preservesSpaces(), keepNewlines = s.preservesNewlines();
    std::string out;
    out.reserve(source->size());
    t->softBreaks.clear();
    const char* p = source->data();
    const char* end = p + source->size();
    while (p < end) {
        unsigned char c = static_cast<unsigned char>(*p);
        if (c == '\n' && keepNewlines) {
            // Spaces before a preserved line feed are removed when collapsing.
            if (!keepSpaces)
                while (!out.empty() && out.back() == ' ') out.pop_back();
            out += '\n';
            st.prevSpace = true;
            st.prevWord = false;
            st.column = 0;
            p++;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') {
            if (keepSpaces) {
                if (c == '\t') {
                    int tab = std::max(1, int(s.tabSize));
                    int n = tab - st.column % tab;
                    out.append(size_t(n), ' ');
                    st.column += n;
                } else {
                    out += ' ';
                    st.column++;
                }
            } else if (!st.prevSpace) {
                out += ' ';
                st.prevSpace = true;
            }
            st.prevWord = false;
            p++;
            continue;
        }
        int n;
        uint32_t cp = decodeUtf8(p, end, &n);
        p += n;
        if (cp == 0xAD || cp == 0x200B) {       // soft hyphen, zero width space
            t->softBreaks.push_back(uint32_t(out.size()) << 1 | (cp == 0xAD ? 1 : 0));
            continue;
        }
        if (cp == 0x200C || cp == 0x200D || cp == 0xFEFF || cp == 0x200E || cp == 0x200F ||
            (cp >= 0x202A && cp <= 0x202E) || cp == 0x2060)
            continue;                           // joiners and direction marks have no glyph
        switch (s.textTransform) {
        case TextTransform::Uppercase:
            if (cp == 0xDF) { out += "SS"; cp = 0; }
            else cp = upperCodepoint(cp);
            break;
        case TextTransform::Lowercase: cp = lowerCodepoint(cp); break;
        case TextTransform::Capitalize:
            if (!st.prevWord) cp = upperCodepoint(cp);
            break;
        default: break;
        }
        if (cp) appendUtf8(out, cp);
        st.prevSpace = false;
        st.prevWord = isWordChar(cp) || cp == '\'' || cp == 0x2019;
        st.column++;
    }
    t->text = std::move(out);
    t->font = FontCache::get(s);
    t->textReady = true;
}

struct Segment {
    uint32_t end;           // one past the segment (including trailing spaces and a line feed)
    uint32_t spaceStart;    // where the trailing spaces begin
    bool newline = false;   // ends with a preserved line feed
    bool softHyphen = false;
    bool breakAfter = false;
};

// The next unbreakable piece of text starting at `p`.
Segment nextSegment(const Box* t, uint32_t p, size_t* softIndex) {
    const std::string& text = t->text;
    const ComputedStyle& s = *t->style;
    uint32_t n = uint32_t(text.size());
    bool breakAll = s.wordBreak == WordBreak::BreakAll;
    Segment seg;
    uint32_t i = p;
    while (*softIndex < t->softBreaks.size() && (t->softBreaks[*softIndex] >> 1) <= p) ++*softIndex;
    uint32_t nextSoft = *softIndex < t->softBreaks.size() ? t->softBreaks[*softIndex] >> 1 : n + 1;
    uint32_t prev = 0;
    while (i < n) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == ' ' || c == '\n') break;
        if (i > p && i == nextSoft) {
            seg.softHyphen = (t->softBreaks[*softIndex] & 1) != 0;
            seg.end = seg.spaceStart = i;
            seg.breakAfter = true;
            return seg;
        }
        int len = 1;
        uint32_t cp = c;
        if (c >= 0x80) cp = decodeUtf8(text.data() + i, text.data() + n, &len);
        if (i > p && (isCjk(cp) || breakAll)) {
            seg.end = seg.spaceStart = i;
            seg.breakAfter = true;
            return seg;
        }
        i += uint32_t(len);
        if (isCjk(cp) && i < n && text[i] != ' ' && text[i] != '\n') {
            seg.end = seg.spaceStart = i;
            seg.breakAfter = true;
            return seg;
        }
        if (i < n && (cp == '-' || cp == 0x2010 || cp == '/' ) && i - uint32_t(len) > p) {
            unsigned char next = static_cast<unsigned char>(text[i]);
            bool nextLetter = next >= 0x80 || isAlpha(char(next));
            bool prevOk = prev >= 0x80 || isAlnum(char(prev));
            if (nextLetter && prevOk) {
                seg.end = seg.spaceStart = i;
                seg.breakAfter = true;
                return seg;
            }
        }
        if (cp == 0x2014 && i < n) {    // em dash
            seg.end = seg.spaceStart = i;
            seg.breakAfter = true;
            return seg;
        }
        prev = cp;
    }
    seg.spaceStart = i;
    while (i < n && text[i] == ' ') i++;
    if (i < n && text[i] == '\n') {
        seg.newline = true;
        i++;
    }
    seg.end = i;
    seg.breakAfter = seg.spaceStart < seg.end;      // a break is possible after spaces
    return seg;
}

void collect(Layout& layout, Box* b, std::vector<InlineItem>& items, TextState& st, int depth) {
    if (b->type == BoxType::Marker) return;
    if (isOutOfFlow(b)) {
        items.push_back({InlineItem::Positioned, b});
        return;
    }
    if (isFloating(b)) {
        items.push_back({InlineItem::Float, b});
        return;
    }
    switch (b->type) {
    case BoxType::Text:
        if (!b->textReady) prepareText(b, st);
        else {
            // Keep the state as if the text had just been processed.
            if (!b->text.empty()) {
                st.prevSpace = b->text.back() == ' ' || b->text.back() == '\n';
                st.prevWord = !st.prevSpace;
            }
        }
        items.push_back({InlineItem::Text, b});
        return;
    case BoxType::LineBreak:
        items.push_back({InlineItem::Break, b});
        st = TextState();
        return;
    case BoxType::Inline: {
        Element* e = b->element();
        if (e && e->is(T_wbr) && !b->isPseudo) {
            items.push_back({InlineItem::Wbr, b});
            return;
        }
        items.push_back({InlineItem::Open, b});
        if (depth < kMaxBoxDepth)
            for (Box* c = b->firstChild; c; c = c->next) collect(layout, c, items, st, depth + 1);
        items.push_back({InlineItem::Close, b});
        return;
    }
    default:
        if (b->inlineLevel) {
            items.push_back({InlineItem::Atomic, b});
            st.prevSpace = false;
            st.prevWord = false;
        } else {
            items.push_back({InlineItem::Block, b});
            st = TextState();
        }
        return;
    }
}

struct OpenInline {
    Box* box;
    uint32_t fragment;
    float shift;        // baseline raised by this much relative to the line's baseline
    Font font;
    bool top = false, bottom = false;
};

float verticalShift(const ComputedStyle& s, const Font& own, const Font& parent, float lineHeight) {
    switch (s.verticalAlign) {
    case VAlign::Sub: return -(parent.size / 5 + 1);
    case VAlign::Super: return parent.size / 3 + 1;
    case VAlign::Length:
        if (s.verticalAlignLength.kind == Length::Percent) return s.verticalAlignLength.v * lineHeight / 100;
        return s.verticalAlignLength.kind == Length::Px ? s.verticalAlignLength.v : 0;
    case VAlign::Middle:        // the box's middle sits half an x-height above the baseline
        return parent.xHeight / 2 - (own.ascent - own.descent) / 2;
    case VAlign::TextTop: return parent.ascent - own.ascent;
    case VAlign::TextBottom: return -(parent.descent - own.descent);
    default: return 0;
    }
}

struct LineBuilder {
    Layout& L;
    Box* container;
    InlineContent& content;
    FloatContext* floats;
    float bfcX, bfcY;           // container border box origin in the float context
    const ComputedStyle& cs;
    Font strut;
    float strutLineHeight;
    float contentLeft, contentWidth;
    bool wraps;

    // current line
    float y = 0;                // top of the line, container border box coordinates
    float x = 0;                // advance within the line
    float left = 0, avail = 0;  // band between floats
    uint32_t firstFragment = 0;
    float trailingSpace = 0;
    bool hasContent = false;    // text or atomic boxes
    bool hasAnything = false;   // also inline box edges
    std::vector<OpenInline> open;
    std::vector<float> shifts;  // per fragment of the current line
    std::vector<uint8_t> edgeAlign;     // per fragment: 1 = top, 2 = bottom

    // last break opportunity on the current line
    struct Snapshot {
        bool valid = false;
        uint32_t item = 0, offset = 0, fragments = 0;
        float x = 0, trailingSpace = 0;
        bool softHyphen = false;
        size_t softIndex = 0;
        std::vector<OpenInline> open;
        uint32_t lastTextLength = 0;
        float lastTextWidth = 0;
    } snap;

    float runTop = 0;
    bool firstLine = true;
    std::vector<bool> placed;   // floats and positioned boxes already handled

    void computeBand(float lineHeight) {
        float l = bfcX + contentLeft, r = bfcX + contentLeft + contentWidth;
        if (floats) floats->band(bfcY + y, lineHeight, &l, &r);
        left = l - bfcX - contentLeft;
        avail = std::max(0.f, r - l);
    }

    void startLine() {
        x = 0;
        trailingSpace = 0;
        hasContent = hasAnything = false;
        firstFragment = uint32_t(content.fragments.size());
        shifts.clear();
        edgeAlign.clear();
        snap.valid = false;
        computeBand(strutLineHeight);
        if (firstLine) {
            float indent = L.resolve(cs.textIndent, contentWidth);
            x = indent;
        }
        // Inline boxes that continue from the previous line.
        for (OpenInline& o : open) {
            Fragment f{};
            f.box = o.box;
            f.x = x;
            f.first = false;
            f.last = false;
            o.fragment = uint32_t(content.fragments.size());
            content.fragments.push_back(f);
            shifts.push_back(o.shift);
            edgeAlign.push_back(uint8_t(o.top ? 1 : o.bottom ? 2 : 0));
        }
    }

    void takeSnapshot(uint32_t item, uint32_t offset, bool softHyphen, size_t softIndex) {
        if (!wraps) return;
        snap.valid = true;
        snap.item = item;
        snap.offset = offset;
        snap.fragments = uint32_t(content.fragments.size());
        snap.x = x;
        snap.trailingSpace = trailingSpace;
        snap.softHyphen = softHyphen;
        snap.softIndex = softIndex;
        snap.open = open;
        const Fragment* last = content.fragments.size() > firstFragment ? &content.fragments.back() : nullptr;
        snap.lastTextLength = last ? last->length : 0;
        snap.lastTextWidth = last ? last->w : 0;
    }

    // Goes back to the last break opportunity.
    void rewind(uint32_t* item, uint32_t* offset, size_t* softIndex) {
        content.fragments.resize(snap.fragments);
        shifts.resize(snap.fragments - firstFragment);
        edgeAlign.resize(snap.fragments - firstFragment);
        if (!content.fragments.empty() && content.fragments.size() > firstFragment) {
            Fragment& last = content.fragments.back();
            if (last.box->type == BoxType::Text) {
                last.length = snap.lastTextLength;
                last.w = snap.lastTextWidth;
                if (snap.softHyphen) {
                    last.hyphen = true;
                    last.w += FontCache::width(last.box->font, "-", 1);
                }
            }
        }
        x = snap.x;
        trailingSpace = snap.trailingSpace;
        open = snap.open;
        *item = snap.item;
        *offset = snap.offset;
        *softIndex = snap.softIndex;
        snap.valid = false;
    }

    Fragment& addFragment(Box* box, float w) {
        Fragment f{};
        f.box = box;
        f.x = x;
        f.w = w;
        content.fragments.push_back(f);
        shifts.push_back(open.empty() ? 0 : open.back().shift);
        edgeAlign.push_back(uint8_t(open.empty() ? 0 : open.back().top ? 1 : open.back().bottom ? 2 : 0));
        return content.fragments.back();
    }

    void addText(Box* t, uint32_t start, uint32_t end, float w) {
        if (end <= start) return;
        Fragment* last = content.fragments.size() > firstFragment ? &content.fragments.back() : nullptr;
        if (last && last->box == t && last->start + last->length == start && !last->hyphen) {
            last->length += end - start;
            last->w += w;
        } else {
            Fragment& f = addFragment(t, w);
            f.start = start;
            f.length = end - start;
        }
        x += w;
        hasAnything = true;
    }

    void finishLine(bool forced, bool lastLine) {
        // Close the fragments of inline boxes that go on in the next line.
        for (OpenInline& o : open) {
            Fragment& f = content.fragments[o.fragment];
            f.w = x - f.x;
            f.last = false;
        }
        uint32_t count = uint32_t(content.fragments.size()) - firstFragment;
        if (!hasAnything && !forced) {
            content.fragments.resize(firstFragment);
            return;
        }
        // Vertical metrics.
        float halfLeading = std::floor((strutLineHeight - (strut.ascent + strut.descent)) / 2);
        float ascent = strut.ascent + halfLeading;
        float descent = strutLineHeight - ascent;
        if (!hasContent && !forced) {
            // Only empty inline boxes: a line without height keeps them placed.
            bool visibleEdges = false;
            for (uint32_t i = 0; i < count; i++) visibleEdges = visibleEdges || content.fragments[firstFragment + i].w > 0;
            if (!visibleEdges) ascent = descent = 0;
        }
        float tallestEdgeAligned = 0;
        struct Metric { float a, d; };
        std::vector<Metric> metrics(count);
        for (uint32_t i = 0; i < count; i++) {
            Fragment& f = content.fragments[firstFragment + i];
            Box* b = f.box;
            float a, d;
            if (b->type == BoxType::Text || b->type == BoxType::Inline) {
                Font font = b->type == BoxType::Text ? b->font : FontCache::get(*b->style);
                float lh = lineHeightOf(*b->style, font);
                float half = std::floor((lh - (font.ascent + font.descent)) / 2);
                a = font.ascent + half;
                d = lh - a;
                if (b->type == BoxType::Inline && f.w == 0 && !b->firstChild) a = d = 0;
            } else {
                // Atomic inline: margin box on the line.
                const ComputedStyle& s = *b->style;
                float h = b->marginBoxHeight();
                Font parentFont = b->parent && b->parent->type == BoxType::Inline ? FontCache::get(*b->parent->style) : strut;
                bool useBaseline = b->hasBaseline && (b->type != BoxType::Block || !s.clipsOverflow());
                float base = useBaseline ? b->margin[0] + b->lastBaseline : h;
                switch (s.verticalAlign) {
                case VAlign::Middle:
                    a = h / 2 + parentFont.xHeight / 2;
                    d = h - a;
                    break;
                case VAlign::TextTop:
                    a = parentFont.ascent;
                    d = h - a;
                    break;
                case VAlign::TextBottom:
                    d = parentFont.descent;
                    a = h - d;
                    break;
                case VAlign::Top:
                    edgeAlign[i] = 1;
                    a = 0, d = h;
                    break;
                case VAlign::Bottom:
                    edgeAlign[i] = 2;
                    a = h, d = 0;
                    break;
                default:
                    a = base;
                    d = h - base;
                    shifts[i] += verticalShift(s, parentFont, parentFont, strutLineHeight);
                    break;
                }
            }
            metrics[i] = {a, d};
            if (edgeAlign[i]) {
                tallestEdgeAligned = std::max(tallestEdgeAligned, a + d);
                continue;
            }
            ascent = std::max(ascent, a + shifts[i]);
            descent = std::max(descent, d - shifts[i]);
        }
        float lineH = ascent + descent;
        if (tallestEdgeAligned > lineH) {
            descent += tallestEdgeAligned - lineH;
            lineH = tallestEdgeAligned;
        }
        // Horizontal alignment.
        float used = x - trailingSpace;
        float extra = std::max(0.f, avail - used);
        TextAlign align = cs.textAlign;
        float offset = 0;
        bool rtl = cs.rtl;
        switch (align) {
        case TextAlign::Start: offset = rtl ? extra : 0; break;
        case TextAlign::End: offset = rtl ? 0 : extra; break;
        case TextAlign::Right: case TextAlign::BlockRight: offset = extra; break;
        case TextAlign::Center: case TextAlign::BlockCenter: offset = extra / 2; break;
        case TextAlign::Justify:
            if (!forced && !lastLine && extra > 0) {
                // Count the spaces between words (not the hanging one at the end).
                int spaces = 0;
                for (uint32_t i = 0; i < count; i++) {
                    Fragment& f = content.fragments[firstFragment + i];
                    if (f.box->type != BoxType::Text) continue;
                    const std::string& text = f.box->text;
                    for (uint32_t k = f.start; k < f.start + f.length; k++) spaces += text[k] == ' ';
                }
                // The trailing space of the last text does not stretch.
                for (uint32_t i = count; i-- > 0;) {
                    Fragment& f = content.fragments[firstFragment + i];
                    if (f.box->type != BoxType::Text) continue;
                    if (trailingSpace > 0 && f.length && f.box->text[f.start + f.length - 1] == ' ') spaces--;
                    break;
                }
                if (spaces > 0 && extra < avail * 0.5f) {
                    float per = extra / float(spaces);
                    float shift = 0;
                    for (uint32_t i = 0; i < count; i++) {
                        Fragment& f = content.fragments[firstFragment + i];
                        f.x += shift;
                        if (f.box->type == BoxType::Text) {
                            int inside = 0;
                            const std::string& text = f.box->text;
                            for (uint32_t k = f.start; k < f.start + f.length; k++) inside += text[k] == ' ';
                            f.spacing = per;
                            f.w += per * float(inside);
                            shift += per * float(inside);
                        } else if (f.box->type == BoxType::Inline) {
                            // Stretched by the text inside: fixed below.
                        }
                    }
                }
            }
            break;
        default: break;
        }
        float lineLeft = contentLeft + left + offset;
        float baselineY = y + ascent;
        for (uint32_t i = 0; i < count; i++) {
            Fragment& f = content.fragments[firstFragment + i];
            Box* b = f.box;
            f.x += lineLeft;
            float top;
            if (edgeAlign[i] == 1) top = y;
            else if (edgeAlign[i] == 2) top = y + lineH - (metrics[i].a + metrics[i].d);
            else top = baselineY - shifts[i] - metrics[i].a;
            if (b->type == BoxType::Text || b->type == BoxType::Inline) {
                Font font = b->type == BoxType::Text ? b->font : FontCache::get(*b->style);
                float lh = lineHeightOf(*b->style, font);
                float half = std::floor((lh - (font.ascent + font.descent)) / 2);
                f.y = top + half;
                f.h = font.ascent + font.descent;
                f.baseline = font.ascent;
                if (b->type == BoxType::Inline) {
                    // The box around the content area includes padding and borders.
                    const ComputedStyle& s = *b->style;
                    float pt = std::max(0.f, L.resolve(s.padding[0], contentWidth)) + s.usedBorder(0);
                    float pb = std::max(0.f, L.resolve(s.padding[2], contentWidth)) + s.usedBorder(2);
                    f.y -= pt;
                    f.h += pt + pb;
                    f.baseline += pt;
                }
            } else {
                b->x = f.x + b->margin[3];
                b->y = top + b->margin[0];
                f.x = b->x;
                f.y = b->y;
                f.w = b->w;
                f.h = b->h;
                L.applyRelative(b, contentWidth, -1);
            }
        }
        // Inline box fragments span their (possibly justified) content.
        for (uint32_t i = 0; i < count; i++) {
            Fragment& f = content.fragments[firstFragment + i];
            if (f.box->type != BoxType::Inline || cs.textAlign != TextAlign::Justify) continue;
            float right = f.x + f.w;
            for (uint32_t k = i + 1; k < count; k++) {
                Fragment& g = content.fragments[firstFragment + k];
                bool inside = false;
                for (Box* p = g.box->parent; p && p != container; p = p->parent) inside = inside || p == f.box;
                if (inside) right = std::max(right, g.x + g.w);
            }
            f.w = right - f.x;
        }
        // text-overflow: ellipsis
        if (cs.textOverflowEllipsis && cs.overflowX != Overflow::Visible && used > avail + 0.5f) {
            float limit = contentLeft + left + avail;
            for (uint32_t i = 0; i < count; i++) {
                Fragment& f = content.fragments[firstFragment + i];
                if (f.box->type != BoxType::Text || f.x + f.w <= limit) continue;
                const Font& font = f.box->font;
                float ellipsisW = FontCache::width(font, "\xE2\x80\xA6", 3);
                float room = limit - f.x - ellipsisW;
                const std::string& text = f.box->text;
                uint32_t k = f.start, endText = f.start + f.length;
                float w = 0;
                while (k < endText) {
                    uint32_t len = uint32_t(utf8Length(static_cast<unsigned char>(text[k])));
                    float cw = FontCache::width(font, text.data() + f.start, k + len - f.start);
                    if (cw > room) break;
                    w = cw;
                    k += len;
                }
                f.length = k - f.start;
                f.w = w + ellipsisW;
                f.ellipsis = true;
                // Drop what follows on this line.
                for (uint32_t d = i + 1; d < count; d++) {
                    Fragment& g = content.fragments[firstFragment + d];
                    if (g.box->type == BoxType::Text) g.length = 0, g.w = 0;
                }
                break;
            }
        }
        LineBox line{};
        line.x = contentLeft + left;
        line.y = y;
        line.w = avail;
        line.h = lineH;
        line.baseline = ascent;
        line.firstFragment = firstFragment;
        line.fragmentCount = count;
        line.forcedBreak = forced;
        content.lines.push_back(line);
        y += lineH;
        firstLine = false;
    }
};

}  // namespace

void collectInlineItems(Layout& layout, Box* container, Box* first, InlineRun* run) {
    if (!container->inlineContent) container->inlineContent = std::make_unique<InlineContent>();
    InlineContent& content = *container->inlineContent;
    run->first = first;
    run->itemBegin = uint32_t(content.items.size());
    TextState st;
    for (Box* c = first; c && (c->inlineLevel || isFloating(c) || isOutOfFlow(c)); c = c->next) {
        if (c->type == BoxType::Marker) continue;
        collect(layout, c, content.items, st, 0);
    }
    run->itemEnd = uint32_t(content.items.size());
}

static const InlineRun& runFor(Layout& layout, Box* container, Box* first) {
    if (!container->inlineContent) container->inlineContent = std::make_unique<InlineContent>();
    for (const InlineRun& r : container->inlineContent->runs)
        if (r.first == first) return r;
    InlineRun run;
    collectInlineItems(layout, container, first, &run);
    container->inlineContent->runs.push_back(run);
    return container->inlineContent->runs.back();
}

static Box* afterRun(Box* first) {
    Box* c = first;
    while (c && (c->inlineLevel || isFloating(c) || isOutOfFlow(c) || c->type == BoxType::Marker)) c = c->next;
    return c;
}

float Layout::layoutInlineRun(Box* container, Box* first, Box** next, float top, FloatContext* floats,
                              float bfcX, float bfcY, bool firstRun) {
    InlineRun run = runFor(*this, container, first);
    *next = afterRun(first);
    InlineContent& content = *container->inlineContent;
    const ComputedStyle& cs = *container->style;
    Font strut = FontCache::get(cs);
    LineBuilder lb{*this, container, content, floats, bfcX, bfcY, cs, strut, lineHeightOf(cs, strut),
                   container->contentLeft(), container->contentWidth(), cs.wraps()};
    lb.y = top;
    lb.runTop = top;
    lb.firstLine = firstRun;
    lb.placed.assign(run.itemEnd - run.itemBegin, false);
    lb.startLine();
    const float eps = 0.01f;
    uint32_t i = run.itemBegin, p = 0;
    size_t softIndex = 0;
    size_t guard = 0;
    while (i < run.itemEnd) {
        if (++guard > 50000000) break;
        const InlineItem& item = content.items[i];
        Box* b = item.box;
        switch (item.type) {
        case InlineItem::Text: {
            if (p >= b->text.size()) {
                i++;
                p = 0;
                softIndex = 0;
                continue;
            }
            const ComputedStyle& s = *b->style;
            bool wraps = s.wraps();
            bool collapses = !s.preservesSpaces();
            Segment seg = nextSegment(b, p, &softIndex);
            // A collapsible space at the start of a line disappears.
            if (collapses && !lb.hasContent && seg.spaceStart == p && !seg.newline) {
                p = seg.end;
                continue;
            }
            uint32_t textEnd = seg.newline ? seg.end - 1 : seg.end;
            float wordW = FontCache::width(b->font, b->text.data() + p, seg.spaceStart - p);
            float spaceW = textEnd > seg.spaceStart
                               ? FontCache::width(b->font, b->text.data() + seg.spaceStart, textEnd - seg.spaceStart)
                               : 0;
            if (wraps && wordW > 0 && lb.x + wordW > lb.avail + eps) {
                if (lb.snap.valid) {
                    lb.rewind(&i, &p, &softIndex);
                    lb.finishLine(false, false);
                    lb.startLine();
                    continue;
                }
                // Nothing to break at: first try below the floats.
                if (!lb.hasContent && floats) {
                    float nextY = floats->nextBottom(bfcY + lb.y);
                    float l = bfcX + lb.contentLeft, r = l + lb.contentWidth;
                    floats->band(bfcY + lb.y, lb.strutLineHeight, &l, &r);
                    if (nextY > bfcY + lb.y && r - l < lb.contentWidth - eps) {
                        content.fragments.resize(lb.firstFragment);
                        lb.y = nextY - bfcY;
                        lb.startLine();
                        continue;
                    }
                }
                bool anywhere = s.overflowWrap != OverflowWrap::Normal || s.wordBreak == WordBreak::BreakWord ||
                                s.wordBreak == WordBreak::BreakAll;
                if (anywhere) {
                    // Take as many characters as fit (at least one on an empty line).
                    uint32_t k = p;
                    float w = 0;
                    while (k < seg.spaceStart) {
                        uint32_t len = uint32_t(utf8Length(static_cast<unsigned char>(b->text[k])));
                        float cw = FontCache::width(b->font, b->text.data() + p, k + len - p);
                        if (lb.x + cw > lb.avail + eps && (k > p || lb.hasContent)) break;
                        w = cw;
                        k += len;
                    }
                    if (k > p) {
                        lb.addText(b, p, k, w);
                        lb.hasContent = true;
                        lb.trailingSpace = 0;
                        p = k;
                    }
                    if (k < seg.spaceStart || lb.x > lb.avail) {
                        lb.finishLine(false, false);
                        lb.startLine();
                    }
                    continue;
                }
            }
            lb.addText(b, p, textEnd, wordW + spaceW);
            if (wordW > 0 || !collapses) lb.hasContent = true;
            lb.trailingSpace = spaceW;
            p = seg.end;
            if (seg.newline) {
                lb.hasAnything = true;
                lb.finishLine(true, false);
                lb.startLine();
            } else if (seg.breakAfter && wraps) {
                lb.takeSnapshot(i, p, seg.softHyphen, softIndex);
            }
            continue;
        }
        case InlineItem::Open: {
            const ComputedStyle& s = *b->style;
            float cw = lb.contentWidth;
            float ml = s.margin[3].isAuto() ? 0 : resolve(s.margin[3], cw);
            float edge = std::max(0.f, resolve(s.padding[3], cw)) + s.usedBorder(3);
            OpenInline o;
            o.box = b;
            o.font = FontCache::get(s);
            const Font& parentFont = lb.open.empty() ? lb.strut : lb.open.back().font;
            float parentShift = lb.open.empty() ? 0 : lb.open.back().shift;
            o.shift = parentShift + verticalShift(s, o.font, parentFont, lineHeightOf(s, o.font));
            o.top = s.verticalAlign == VAlign::Top || (!lb.open.empty() && lb.open.back().top);
            o.bottom = s.verticalAlign == VAlign::Bottom || (!lb.open.empty() && lb.open.back().bottom);
            lb.x += ml;
            Fragment f{};
            f.box = b;
            f.x = lb.x;
            o.fragment = uint32_t(content.fragments.size());
            content.fragments.push_back(f);
            lb.shifts.push_back(o.shift);
            lb.edgeAlign.push_back(uint8_t(o.top ? 1 : o.bottom ? 2 : 0));
            lb.open.push_back(o);
            lb.x += edge;
            if (edge > 0 || ml != 0) lb.hasAnything = true;
            i++;
            continue;
        }
        case InlineItem::Close: {
            const ComputedStyle& s = *b->style;
            float cw = lb.contentWidth;
            float mr = s.margin[1].isAuto() ? 0 : resolve(s.margin[1], cw);
            float edge = std::max(0.f, resolve(s.padding[1], cw)) + s.usedBorder(1);
            lb.x += edge;
            if (!lb.open.empty()) {
                Fragment& f = content.fragments[lb.open.back().fragment];
                f.w = lb.x - f.x;
                f.last = true;
                lb.open.pop_back();
            }
            lb.x += mr;
            if (edge > 0 || mr != 0) lb.hasAnything = true;
            // An element with an id or a name is a scroll target even when empty.
            lb.hasAnything = lb.hasAnything || lb.hasContent;
            i++;
            continue;
        }
        case InlineItem::Atomic: {
            if (lb.hasContent && lb.cs.wraps() && !lb.snap.valid) lb.takeSnapshot(i, 0, false, softIndex);
            else if (lb.hasContent && lb.cs.wraps()) {
                // A break is allowed before the box unless text is glued to it.
                bool glued = lb.trailingSpace == 0 && content.fragments.size() > lb.firstFragment &&
                             content.fragments.back().box->type == BoxType::Text;
                if (!glued) lb.takeSnapshot(i, 0, false, softIndex);
            }
            LayoutInput in;
            in.availWidth = lb.contentWidth;
            in.shrinkToFit = true;
            layoutBox(b, in);
            float w = b->marginBoxWidth();
            if (lb.cs.wraps() && lb.hasContent && lb.x + w > lb.avail + eps && lb.snap.valid) {
                lb.rewind(&i, &p, &softIndex);
                lb.finishLine(false, false);
                lb.startLine();
                continue;
            }
            lb.addFragment(b, w);
            lb.x += w;
            lb.hasContent = lb.hasAnything = true;
            lb.trailingSpace = 0;
            i++;
            p = 0;
            if (lb.cs.wraps()) lb.takeSnapshot(i, 0, false, 0);
            continue;
        }
        case InlineItem::Break:
            lb.hasAnything = true;
            lb.finishLine(true, false);
            // <br clear>: continue below the floats.
            if (b->style->clear != Clear::None && floats) {
                float clearTo = floats->clearY(b->style->clear) - bfcY;
                if (clearTo > lb.y) lb.y = clearTo;
            }
            lb.startLine();
            i++;
            continue;
        case InlineItem::Wbr:
            if (lb.hasContent) lb.takeSnapshot(i + 1, 0, false, 0);
            i++;
            continue;
        case InlineItem::Float: {
            size_t index = i - run.itemBegin;
            if (!lb.placed[index] && floats) {
                lb.placed[index] = true;
                placeFloat(b, container, lb.y - container->contentTop(), floats, bfcX + container->contentLeft(),
                           bfcY + container->contentTop());
                lb.computeBand(lb.strutLineHeight);
            }
            i++;
            continue;
        }
        case InlineItem::Positioned: {
            size_t index = i - run.itemBegin;
            if (!lb.placed[index]) {
                lb.placed[index] = true;
                // The static position is where the box would start a line here.
                b->staticX = lb.contentLeft + lb.left + (lb.hasContent ? lb.x : 0);
                b->staticY = lb.y;
                if (b->parent != container) {
                    // Inline ancestors have no geometry of their own.
                }
                registerPositioned(b);
            }
            i++;
            continue;
        }
        case InlineItem::Block: {
            // A block inside an inline box interrupts the lines.
            lb.finishLine(false, false);
            LayoutInput in;
            in.availWidth = lb.contentWidth;
            in.floats = floats;
            in.bfcX = bfcX + lb.contentLeft;
            in.bfcY = bfcY + lb.y;
            layoutBox(b, in);
            b->x = lb.contentLeft + b->margin[3];
            b->y = lb.y + std::max(0.f, b->margin[0]);
            lb.y = b->y + b->h + std::max(0.f, b->margin[2]);
            lb.firstLine = false;
            lb.startLine();
            i++;
            continue;
        }
        }
    }
    lb.finishLine(false, true);
    lb.open.clear();
    return lb.y - top;
}

void Layout::intrinsicInlineRun(Box* container, Box* first, Box** next, float* minOut, float* maxOut) {
    InlineRun run = runFor(*this, container, first);
    *next = afterRun(first);
    InlineContent& content = *container->inlineContent;
    float minW = 0, maxW = 0;
    float line = 0, lineTrailing = 0;       // current forced line
    float unit = 0;                         // current unbreakable sequence
    bool lineHasContent = false;
    float indent = container->style->textIndent.isFixed() ? container->style->textIndent.v : 0;
    line = unit = indent;
    auto breakPoint = [&] {
        minW = std::max(minW, unit);
        unit = 0;
    };
    auto endLine = [&] {
        breakPoint();
        maxW = std::max(maxW, line - lineTrailing);
        line = lineTrailing = 0;
        lineHasContent = false;
    };
    for (uint32_t i = run.itemBegin; i < run.itemEnd; i++) {
        const InlineItem& item = content.items[i];
        Box* b = item.box;
        const ComputedStyle& s = *b->style;
        switch (item.type) {
        case InlineItem::Text: {
            bool wraps = s.wraps(), collapses = !s.preservesSpaces();
            bool anywhere = s.overflowWrap == OverflowWrap::Anywhere || s.wordBreak == WordBreak::BreakAll;
            size_t softIndex = 0;
            for (uint32_t p = 0; p < b->text.size();) {
                Segment seg = nextSegment(b, p, &softIndex);
                if (collapses && !lineHasContent && seg.spaceStart == p && !seg.newline) {
                    p = seg.end;
                    continue;
                }
                uint32_t textEnd = seg.newline ? seg.end - 1 : seg.end;
                float wordW = FontCache::width(b->font, b->text.data() + p, seg.spaceStart - p);
                float spaceW = textEnd > seg.spaceStart
                                   ? FontCache::width(b->font, b->text.data() + seg.spaceStart, textEnd - seg.spaceStart)
                                   : 0;
                line += wordW + spaceW;
                lineTrailing = spaceW;
                if (wordW > 0) lineHasContent = true;
                if (anywhere && wraps) {
                    // Every character may start a new line.
                    minW = std::max(minW, b->font.size);
                } else {
                    unit += wordW;
                    if (!wraps) unit += spaceW;
                }
                if (seg.breakAfter && wraps) breakPoint();
                if (seg.newline) endLine();
                p = seg.end;
            }
            break;
        }
        case InlineItem::Open: case InlineItem::Close: {
            int side = item.type == InlineItem::Open ? 3 : 1;
            float edge = (s.padding[side].isFixed() ? s.padding[side].v : 0) + s.usedBorder(side) +
                         (s.margin[side].isFixed() ? s.margin[side].v : 0);
            line += edge;
            unit += edge;
            break;
        }
        case InlineItem::Atomic: {
            float lo, hi;
            outerIntrinsic(b, &lo, &hi);
            if (container->style->wraps()) breakPoint();
            unit += lo;
            if (container->style->wraps()) breakPoint();
            line += hi;
            lineTrailing = 0;
            lineHasContent = true;
            break;
        }
        case InlineItem::Break: endLine(); break;
        case InlineItem::Wbr: breakPoint(); break;
        case InlineItem::Float: {
            float lo, hi;
            outerIntrinsic(b, &lo, &hi);
            minW = std::max(minW, lo);
            line += hi;
            break;
        }
        case InlineItem::Block: {
            endLine();
            float lo, hi;
            outerIntrinsic(b, &lo, &hi);
            minW = std::max(minW, lo);
            maxW = std::max(maxW, hi);
            break;
        }
        default: break;
        }
    }
    endLine();
    *minOut = minW;
    *maxOut = maxW;
}

}  // namespace web
