// Builds the box tree from the styled document: one box per rendered element
// and text node, generated content, list markers and the anonymous boxes that
// tables need.
#include <algorithm>

#include "layout.h"

namespace web {

LayoutTree::LayoutTree(StyleEngine* engine, LayoutHost* host) : engine_(engine), host_(host) {}
LayoutTree::~LayoutTree() { destroy(); }

void LayoutTree::destroy() {
    for (Box* b : boxes_) {
        if (Element* e = b->element())
            if (e->extra && styleData(e)->box == b) styleData(e)->box = nullptr;
        delete b;
    }
    boxes_.clear();
    root_ = nullptr;
}

Box* LayoutTree::newBox(BoxType type) {
    Box* b = new Box;
    b->type = type;
    boxes_.push_back(b);
    return b;
}

Box* LayoutTree::boxFor(const Element* e) const {
    return e && e->extra ? static_cast<Box*>(styleData(e)->box) : nullptr;
}

namespace {

void appendBox(Box* parent, Box* child) {
    child->parent = parent;
    child->prev = parent->lastChild;
    child->next = nullptr;
    if (parent->lastChild) parent->lastChild->next = child;
    else parent->firstChild = child;
    parent->lastChild = child;
    child->depth = uint8_t(std::min(255, parent->depth + 1));
}

std::string romanNumeral(int n, bool upper) {
    if (n <= 0 || n >= 4000) return std::to_string(n);
    static const int kValues[] = {1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1};
    static const char* const kLower[] = {"m", "cm", "d", "cd", "c", "xc", "l", "xl", "x", "ix", "v", "iv", "i"};
    std::string out;
    for (int i = 0; i < 13; i++)
        while (n >= kValues[i]) {
            out += kLower[i];
            n -= kValues[i];
        }
    return upper ? upperText(out) : out;
}

std::string alphaNumeral(int n, const char* first, int count) {
    if (n <= 0) return std::to_string(n);
    std::string out;
    int len;
    uint32_t base = decodeUtf8(first, first + 4, &len);
    std::vector<uint32_t> digits;
    while (n > 0) {
        n--;
        digits.push_back(base + uint32_t(n % count));
        n /= count;
    }
    for (size_t i = digits.size(); i-- > 0;) {
        uint32_t cp = digits[i];
        if (base == 0x3B1 && cp >= 0x3C2) cp++;     // skip the final sigma
        appendUtf8(out, cp);
    }
    return out;
}

}  // namespace

std::string formatCounter(int value, ListType type) {
    switch (type) {
    case ListType::Disc: return "\xE2\x80\xA2";
    case ListType::Circle: return "\xE2\x97\xA6";
    case ListType::Square: return "\xE2\x96\xAA";
    case ListType::DecimalLeadingZero:
        return (value >= 0 && value < 10 ? "0" : "") + std::to_string(value);
    case ListType::LowerAlpha: return alphaNumeral(value, "a", 26);
    case ListType::UpperAlpha: return alphaNumeral(value, "A", 26);
    case ListType::LowerRoman: return romanNumeral(value, false);
    case ListType::UpperRoman: return romanNumeral(value, true);
    case ListType::LowerGreek: return alphaNumeral(value, "\xCE\xB1", 24);
    case ListType::None: return "";
    case ListType::DisclosureOpen: return "\xE2\x96\xBE";
    case ListType::DisclosureClosed: return "\xE2\x96\xB8";
    default: return std::to_string(value);
    }
}

namespace {

struct TreeBuilder {
    LayoutTree* tree;
    StyleEngine* engine;
    LayoutHost* host;
    Atom listItem;
    // Counters created by the elements at each tree depth.
    std::vector<std::vector<std::pair<Atom, int>>> counters;
    int quoteDepth = 0;

    int* findCounter(Atom name, size_t depth) {
        for (size_t d = std::min(depth, counters.size() - 1) + 1; d-- > 0;)
            for (size_t i = counters[d].size(); i-- > 0;)
                if (counters[d][i].first == name) return &counters[d][i].second;
        return nullptr;
    }
    void resetCounter(Atom name, int value, size_t depth) {
        if (counters.size() <= depth) counters.resize(depth + 1);
        for (auto& c : counters[depth])
            if (c.first == name) {
                c.second = value;
                return;
            }
        if (counters[depth].size() < 1000) counters[depth].push_back({name, value});
    }
    void addCounter(Atom name, int delta, size_t depth, bool set) {
        int* c = findCounter(name, depth);
        if (!c) {
            resetCounter(name, 0, depth);
            c = findCounter(name, depth);
            if (!c) return;
        }
        *c = set ? delta : int(std::max<long long>(-2000000000ll, std::min<long long>(2000000000ll, (long long)*c + delta)));
    }
    std::string countersText(Atom name, size_t depth, const std::string& separator, ListType style) {
        std::string out;
        for (size_t d = 0; d <= std::min(depth, counters.size() - 1); d++)
            for (auto& c : counters[d])
                if (c.first == name) {
                    if (!out.empty()) out += separator;
                    out += formatCounter(c.second, style);
                }
        return out.empty() ? formatCounter(0, style) : out;
    }

    void applyCounters(Element* e, const ComputedStyle& s, size_t depth) {
        if (e->ns == NS_HTML && (e->tag == T_ol || e->tag == T_ul || e->tag == T_menu || e->tag == T_dir)) {
            int start = 0;
            if (e->tag == T_ol) {
                bool reversed = e->hasAttr("reversed");
                int n = 1;
                if (e->hasAttr("start") && parseInteger(e->attrValue("start"), &n)) {
                    start = reversed ? n + 1 : n - 1;
                } else if (reversed) {
                    int items = 0;
                    for (Element* c = e->firstChildElement(); c; c = c->nextElement()) items += c->is(T_li);
                    start = items + 1;
                }
            }
            resetCounter(listItem, start, depth);
        }
        if (s.counterReset)
            for (const CounterOp& op : s.counterReset->value) resetCounter(op.name, op.value, depth);
        bool listIncrementDone = false;
        if (s.counterIncrement)
            for (const CounterOp& op : s.counterIncrement->value) {
                addCounter(op.name, op.value, depth, false);
                listIncrementDone = listIncrementDone || op.name == listItem;
            }
        if (s.display == Display::ListItem && !listIncrementDone) {
            int value;
            const Element* list = e->parentElement();
            bool reversed = list && list->is(T_ol) && list->hasAttr("reversed");
            if (e->is(T_li) && e->hasAttr("value") && parseInteger(e->attrValue("value"), &value))
                addCounter(listItem, value, depth, true);
            else addCounter(listItem, reversed ? -1 : 1, depth, false);
        }
        if (s.counterSet)
            for (const CounterOp& op : s.counterSet->value) addCounter(op.name, op.value, depth, true);
    }

    Box* textBox(Box* parent, Node* node, const ComputedStyle* style, std::string text) {
        Box* b = tree->newBox(BoxType::Text);
        b->node = node;
        b->style = style;
        b->inlineLevel = true;
        b->text = std::move(text);
        if (node && !style->preservesSpaces()) {
            // White space between blocks produces no line.
            const std::string& data = static_cast<Text*>(node)->data;
            bool space = true;
            for (char c : data) space = space && isSpace(c) && !(c == '\n' && style->preservesNewlines());
            b->collapsibleSpace = space;
        }
        appendBox(parent, b);
        return b;
    }

    static BoxType typeFor(Display d) {
        switch (d) {
        case Display::Inline: return BoxType::Inline;
        case Display::Flex: case Display::InlineFlex: return BoxType::Flex;
        case Display::Grid: case Display::InlineGrid: return BoxType::Grid;
        case Display::Table: case Display::InlineTable: return BoxType::Table;
        case Display::TableRowGroup: case Display::TableHeaderGroup: case Display::TableFooterGroup:
            return BoxType::TableRowGroup;
        case Display::TableRow: return BoxType::TableRow;
        case Display::TableCell: return BoxType::TableCell;
        case Display::TableCaption: return BoxType::TableCaption;
        case Display::TableColumn: return BoxType::TableColumn;
        case Display::TableColumnGroup: return BoxType::TableColumnGroup;
        default: return BoxType::Block;
        }
    }
    static bool isInlineDisplay(Display d) {
        return d == Display::Inline || d == Display::InlineBlock || d == Display::InlineFlex ||
               d == Display::InlineGrid || d == Display::InlineTable;
    }

    static ReplacedKind replacedKind(const Element* e) {
        if (e->ns == NS_SVG) return e->tag == T_svg ? ReplacedKind::Svg : ReplacedKind::None;
        if (e->ns != NS_HTML) return ReplacedKind::None;
        switch (e->tag) {
        case T_img: return ReplacedKind::Image;
        case T_textarea: return ReplacedKind::TextArea;
        case T_iframe: return ReplacedKind::Frame;
        case T_video: case T_canvas: case T_embed: case T_audio: return ReplacedKind::Media;
        case T_progress: case T_meter: return ReplacedKind::Progress;
        case T_select: {
            int size = 0;
            bool list = e->hasAttr("multiple") || (parseInteger(e->attrValue("size"), &size) && size > 1);
            return list ? ReplacedKind::None : ReplacedKind::Select;
        }
        case T_input: {
            std::string type = lowerAscii(e->attrValue("type"));
            if (type == "checkbox") return ReplacedKind::Checkbox;
            if (type == "radio") return ReplacedKind::Radio;
            if (type == "image") return ReplacedKind::Image;
            if (type == "range") return ReplacedKind::Range;
            if (type == "color") return ReplacedKind::Color;
            if (type == "submit" || type == "reset" || type == "button" || type == "file") return ReplacedKind::None;
            return ReplacedKind::TextInput;
        }
        default: return ReplacedKind::None;
        }
    }

    void generatedContent(Box* parent, Element* e, const ComputedStyle* style, bool before, size_t depth) {
        if (!style || style->display == Display::None) return;
        Box* b = tree->newBox(typeFor(style->display));
        b->node = e;
        b->style = style;
        b->isPseudo = true;
        b->inlineLevel = isInlineDisplay(style->display) && !style->isFloating() && !style->isOutOfFlow();
        setFormattingFlags(b, *style, nullptr);
        appendBox(parent, b);
        (void)before;
        if (!style->content) return;
        if (style->counterReset)
            for (const CounterOp& op : style->counterReset->value) resetCounter(op.name, op.value, depth + 1);
        if (style->counterIncrement)
            for (const CounterOp& op : style->counterIncrement->value) addCounter(op.name, op.value, depth + 1, false);
        std::string text;
        for (const ContentItem& item : style->content->value) {
            switch (item.kind) {
            case ContentItem::Text: text += item.text; break;
            case ContentItem::Attr: text += std::string(e->attrValue(item.text)); break;
            case ContentItem::Counter: {
                Atom name = engine->document()->atoms.get(item.text);
                int* c = findCounter(name, depth + 1);
                text += formatCounter(c ? *c : 0, item.style);
                break;
            }
            case ContentItem::Counters:
                text += countersText(engine->document()->atoms.get(item.text), depth + 1, item.separator, item.style);
                break;
            case ContentItem::OpenQuote:
                text += quoteDepth == 0 ? "\xE2\x80\x9C" : "\xE2\x80\x98";
                quoteDepth++;
                break;
            case ContentItem::CloseQuote:
                quoteDepth = std::max(0, quoteDepth - 1);
                text += quoteDepth == 0 ? "\xE2\x80\x9D" : "\xE2\x80\x99";
                break;
            case ContentItem::Image: {
                if (!text.empty()) textBox(b, nullptr, style, std::move(text));
                text.clear();
                Box* img = tree->newBox(BoxType::Replaced);
                img->replaced = ReplacedKind::Image;
                img->style = style;
                img->anonymous = true;
                img->ownStyle = std::make_unique<ComputedStyle>(engine->anonymousStyle(*style, Display::Inline));
                img->style = img->ownStyle.get();
                img->inlineLevel = true;
                img->text = item.text;      // the URL, resolved by the page
                appendBox(b, img);
                break;
            }
            }
        }
        if (!text.empty()) textBox(b, nullptr, style, std::move(text));
    }

    void setFormattingFlags(Box* b, const ComputedStyle& s, const Box* parent) {
        bool flexItem = parent && (parent->type == BoxType::Flex || parent->type == BoxType::Grid);
        b->isBfcRoot = s.isFloating() || s.isOutOfFlow() || s.display == Display::InlineBlock ||
                       s.display == Display::TableCell || s.display == Display::TableCaption ||
                       s.display == Display::FlowRoot || s.clipsOverflow() || flexItem ||
                       b->type == BoxType::Flex || b->type == BoxType::Grid || b->type == BoxType::Table ||
                       b->replaced != ReplacedKind::None;
        b->isScrollContainer = s.overflowX != Overflow::Visible && s.overflowX != Overflow::Clip;
    }

    void addMarker(Box* item, Element* e, const ComputedStyle& s, size_t depth) {
        ListType type = s.listStyleType;
        if (type == ListType::None && !s.listStyleImage) return;
        int* value = findCounter(listItem, depth);
        std::string text = formatCounter(value ? *value : 0, type);
        bool symbol = type == ListType::Disc || type == ListType::Circle || type == ListType::Square ||
                      type == ListType::DisclosureOpen || type == ListType::DisclosureClosed;
        if (text.empty()) return;
        if (!symbol) text += ".";
        const ComputedStyle* markerStyle = &s;
        if (e->extra && styleData(e)->marker) markerStyle = styleData(e)->marker.get();
        if (s.listStyleInside) {
            Box* b = textBox(item, nullptr, markerStyle, text + (symbol ? "  " : " "));
            b->isPseudo = true;
            return;
        }
        Box* m = tree->newBox(BoxType::Marker);
        m->style = markerStyle;
        m->text = text;
        m->node = nullptr;
        appendBox(item, m);
    }

    // Wraps runs of children that satisfy `wrap` into an anonymous box.
    template <typename Pred>
    void wrapRuns(Box* parent, Pred wrap, BoxType type, Display display) {
        Box* child = parent->firstChild;
        while (child) {
            if (!wrap(child)) {
                child = child->next;
                continue;
            }
            Box* first = child;
            Box* last = child;
            while (last->next && wrap(last->next)) last = last->next;
            Box* anon = tree->newBox(type);
            anon->anonymous = true;
            anon->ownStyle = std::make_unique<ComputedStyle>(engine->anonymousStyle(*parent->style, display));
            anon->style = anon->ownStyle.get();
            anon->parent = parent;
            anon->depth = uint8_t(std::min(255, parent->depth + 1));
            anon->isBfcRoot = type == BoxType::TableCell || type == BoxType::Table;
            // splice [first, last] out and put anon in their place
            anon->prev = first->prev;
            anon->next = last->next;
            if (first->prev) first->prev->next = anon;
            else parent->firstChild = anon;
            if (last->next) last->next->prev = anon;
            else parent->lastChild = anon;
            first->prev = nullptr;
            last->next = nullptr;
            anon->firstChild = first;
            anon->lastChild = last;
            for (Box* c = first; c; c = c->next) c->parent = anon;
            child = anon->next;
        }
    }

    static bool isSpaceText(const Box* b) {
        if (b->type != BoxType::Text) return false;
        const std::string& text = b->node ? static_cast<const Text*>(b->node)->data : b->text;
        for (char c : text)
            if (!isSpace(c)) return false;
        return true;
    }
    void dropSpaceText(Box* parent) {
        for (Box* c = parent->firstChild; c;) {
            Box* next = c->next;
            if (isSpaceText(c)) {
                if (c->prev) c->prev->next = c->next;
                else parent->firstChild = c->next;
                if (c->next) c->next->prev = c->prev;
                else parent->lastChild = c->prev;
                c->parent = c->prev = c->next = nullptr;
            }
            c = next;
        }
    }

    // CSS 2.1 section 17.2.1: generate missing table boxes.
    void fixTableStructure(Box* parent) {
        auto isRowGroupLevel = [](const Box* b) {
            return b->type == BoxType::TableRowGroup || b->type == BoxType::TableRow ||
                   b->type == BoxType::TableCaption || b->type == BoxType::TableColumn ||
                   b->type == BoxType::TableColumnGroup;
        };
        auto outOfFlow = [](const Box* b) { return b->style->isFloating() || b->style->isOutOfFlow(); };
        if (parent->type == BoxType::Table) {
            dropSpaceText(parent);
            wrapRuns(parent, [&](Box* b) { return !isRowGroupLevel(b) && !outOfFlow(b); }, BoxType::TableRow,
                     Display::TableRow);
            for (Box* c = parent->firstChild; c; c = c->next)
                if (c->anonymous && c->type == BoxType::TableRow) fixTableStructure(c);
        } else if (parent->type == BoxType::TableRowGroup) {
            dropSpaceText(parent);
            wrapRuns(parent, [&](Box* b) { return b->type != BoxType::TableRow && !outOfFlow(b); },
                     BoxType::TableRow, Display::TableRow);
            for (Box* c = parent->firstChild; c; c = c->next)
                if (c->anonymous && c->type == BoxType::TableRow) fixTableStructure(c);
        } else if (parent->type == BoxType::TableRow) {
            dropSpaceText(parent);
            wrapRuns(parent, [&](Box* b) { return b->type != BoxType::TableCell && !outOfFlow(b); },
                     BoxType::TableCell, Display::TableCell);
        } else {
            // Table parts without a table around them.
            bool any = false;
            for (Box* c = parent->firstChild; c && !any; c = c->next)
                any = c->type == BoxType::TableCell || isRowGroupLevel(c);
            if (!any) return;
            auto spaceBetweenParts = [&](Box* b) {
                return isSpaceText(b) && b->prev && b->next &&
                       (b->prev->type == BoxType::TableCell || isRowGroupLevel(b->prev)) &&
                       (b->next->type == BoxType::TableCell || isRowGroupLevel(b->next));
            };
            for (Box* c = parent->firstChild; c;) {
                Box* next = c->next;
                if (spaceBetweenParts(c)) {
                    c->prev->next = c->next;
                    c->next->prev = c->prev;
                }
                c = next;
            }
            wrapRuns(parent, [](Box* b) { return b->type == BoxType::TableCell; }, BoxType::TableRow, Display::TableRow);
            bool inlineParent = parent->type == BoxType::Inline;
            wrapRuns(parent, [&](Box* b) { return isRowGroupLevel(b); }, BoxType::Table,
                     inlineParent ? Display::InlineTable : Display::Table);
            for (Box* c = parent->firstChild; c; c = c->next)
                if (c->anonymous && c->type == BoxType::Table) c->inlineLevel = inlineParent;
        }
    }

    void buildChildren(Element* e, Box* box, size_t depth) {
        if (depth >= size_t(kMaxBoxDepth) || tree->boxCount() >= kMaxBoxes) return;
        ElementStyle* data = styleData(e);
        if (counters.size() <= depth + 1) counters.resize(depth + 2);
        size_t savedFrame = depth + 1;
        if (data->before) generatedContent(box, e, data->before.get(), true, depth);
        bool closedDetails = e->is(T_details) && !host->isDetailsOpen(e);
        for (Node* n = e->firstChild; n; n = n->next) {
            if (n->isText()) {
                if (closedDetails) continue;
                const std::string& data = static_cast<Text*>(n)->data;
                if (data.empty()) continue;
                textBox(box, n, box->style, std::string());    // filled by the inline layout
            } else if (n->isElement()) {
                buildElement(static_cast<Element*>(n), box, depth + 1);
            }
        }
        if (data->after) generatedContent(box, e, data->after.get(), false, depth);
        // Counters created by the children go out of scope with their parent.
        if (counters.size() > savedFrame) counters[savedFrame].clear();
        fixTableStructure(box);
        if (box->type == BoxType::Flex || box->type == BoxType::Grid) {
            // Text and inline boxes directly inside become anonymous items.
            dropSpaceText(box);
            wrapRuns(box, [](Box* b) { return b->inlineLevel; }, BoxType::Block, Display::Block);
            for (Box* c = box->firstChild; c; c = c->next) {
                if (c->anonymous) c->isBfcRoot = true;
                else if (c->inlineLevel) c->inlineLevel = false;
            }
        }
    }

    void buildElement(Element* e, Box* parent, size_t depth) {
        if (!e->extra || tree->boxCount() >= kMaxBoxes) return;
        ElementStyle* data = styleData(e);
        const ComputedStyle& s = data->style;
        data->box = nullptr;
        if (s.display == Display::None) return;
        applyCounters(e, s, depth);
        if (s.display == Display::Contents) {
            // No box of its own: the children join the parent's box.
            if (depth < size_t(kMaxBoxDepth)) {
                ElementStyle* d = data;
                if (d->before) generatedContent(parent, e, d->before.get(), true, depth);
                for (Node* n = e->firstChild; n; n = n->next) {
                    if (n->isText()) {
                        if (!static_cast<Text*>(n)->data.empty()) textBox(parent, n, parent->style, std::string());
                    } else if (n->isElement()) {
                        buildElement(static_cast<Element*>(n), parent, depth + 1);
                    }
                }
                if (d->after) generatedContent(parent, e, d->after.get(), false, depth);
            }
            return;
        }
        ReplacedKind replaced = replacedKind(e);
        Box* b;
        if (e->is(T_br)) {
            b = tree->newBox(BoxType::LineBreak);
        } else if (replaced != ReplacedKind::None) {
            b = tree->newBox(BoxType::Replaced);
            b->replaced = replaced;
        } else {
            b = tree->newBox(typeFor(s.display));
        }
        b->node = e;
        b->style = &s;
        data->box = b;
        b->inlineLevel = (isInlineDisplay(s.display) || b->type == BoxType::LineBreak) && !s.isFloating() &&
                         !s.isOutOfFlow();
        setFormattingFlags(b, s, parent);
        appendBox(parent, b);
        b->control = host->controlFor(e);
        if (replaced == ReplacedKind::Image) b->image = host->imageFor(e);
        if (b->type == BoxType::LineBreak) return;
        if (replaced != ReplacedKind::None) {
            // Inline SVG and controls draw themselves; <object>-like fallbacks
            // are ordinary elements and never get here.
            return;
        }
        b->isListItem = s.display == Display::ListItem;
        if (b->isListItem) addMarker(b, e, s, depth);
        if (e->ns == NS_HTML && e->tag == T_input) {
            // Button-like inputs show their label.
            std::string label = host->controlLabel(e);
            if (!label.empty()) textBox(b, nullptr, &s, label);
            return;
        }
        buildChildren(e, b, depth);
    }
};

}  // namespace

void LayoutTree::build() {
    destroy();
    Document* doc = engine_->document();
    Element* rootElement = doc->documentElement();
    if (!rootElement || !rootElement->extra) return;
    TreeBuilder builder{this, engine_, host_, doc->atoms.get("list-item"), {}, 0};
    builder.counters.resize(2);
    // The initial containing block: an anonymous block that holds the root.
    Box* icb = newBox(BoxType::Block);
    icb->anonymous = true;
    icb->ownStyle = std::make_unique<ComputedStyle>();
    icb->ownStyle->display = Display::Block;
    icb->style = icb->ownStyle.get();
    icb->isBfcRoot = true;
    root_ = icb;
    builder.buildElement(rootElement, icb, 0);
}

}  // namespace web
