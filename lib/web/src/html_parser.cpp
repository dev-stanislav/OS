// Tree construction ("The rules for parsing tokens in HTML content").
#include <algorithm>

#include "html.h"

namespace web {

namespace {

// The open element stack is capped: deeper elements are inserted and closed at
// once, which keeps hostile nesting linear in time and memory.
constexpr size_t kMaxOpenElements = 512;
constexpr size_t kMaxFormatting = 500;

bool isSpecial(const Element* e) {
    if (e->ns == NS_MATH)
        return e->tag == T_mi || e->tag == T_mo || e->tag == T_mn || e->tag == T_ms ||
               e->tag == T_mtext || *e->name == "annotation-xml";
    if (e->ns == NS_SVG) return e->tag == T_foreignobject || e->tag == T_desc || e->tag == T_title;
    switch (e->tag) {
    case T_address: case T_applet: case T_area: case T_article: case T_aside: case T_base:
    case T_basefont: case T_bgsound: case T_blockquote: case T_body: case T_br: case T_button:
    case T_caption: case T_center: case T_col: case T_colgroup: case T_dd: case T_details:
    case T_dir: case T_div: case T_dl: case T_dt: case T_embed: case T_fieldset:
    case T_figcaption: case T_figure: case T_footer: case T_form: case T_frame:
    case T_frameset: case T_h1: case T_h2: case T_h3: case T_h4: case T_h5: case T_h6:
    case T_head: case T_header: case T_hgroup: case T_hr: case T_html: case T_iframe:
    case T_img: case T_input: case T_keygen: case T_li: case T_link: case T_listing:
    case T_main: case T_marquee: case T_menu: case T_meta: case T_nav: case T_noembed:
    case T_noframes: case T_noscript: case T_object: case T_ol: case T_p: case T_param:
    case T_plaintext: case T_pre: case T_script: case T_search: case T_section: case T_select:
    case T_source: case T_style: case T_summary: case T_table: case T_tbody: case T_td:
    case T_template: case T_textarea: case T_tfoot: case T_th: case T_thead: case T_title:
    case T_tr: case T_track: case T_ul: case T_wbr: case T_xmp:
        return true;
    default:
        return false;
    }
}

bool isFormattingTag(Tag t) {
    switch (t) {
    case T_a: case T_b: case T_big: case T_code: case T_em: case T_font: case T_i: case T_nobr:
    case T_s: case T_small: case T_strike: case T_strong: case T_tt: case T_u:
        return true;
    default:
        return false;
    }
}

bool isHeading(Tag t) { return t >= T_h1 && t <= T_h6; }

bool impliedEnd(Tag t) {
    switch (t) {
    case T_dd: case T_dt: case T_li: case T_optgroup: case T_option: case T_p: case T_rb:
    case T_rp: case T_rt: case T_rtc:
        return true;
    default:
        return false;
    }
}

bool isMathTextIntegration(const Element* e) {
    return e->ns == NS_MATH && (e->tag == T_mi || e->tag == T_mo || e->tag == T_mn ||
                                e->tag == T_ms || e->tag == T_mtext);
}
bool isHtmlIntegration(const Element* e) {
    if (e->ns == NS_SVG) return e->tag == T_foreignobject || e->tag == T_desc || e->tag == T_title;
    if (e->ns == NS_MATH && *e->name == "annotation-xml") {
        sv enc = e->attrValue("encoding");
        return equalsIgnoreCase(enc, "text/html") || equalsIgnoreCase(enc, "application/xhtml+xml");
    }
    return false;
}

// Names whose case the tokenizer lost and foreign content needs back.
const char* const kSvgCase[] = {
    "altGlyph", "altGlyphDef", "altGlyphItem", "animateColor", "animateMotion",
    "animateTransform", "clipPath", "feBlend", "feColorMatrix", "feComponentTransfer",
    "feComposite", "feConvolveMatrix", "feDiffuseLighting", "feDisplacementMap",
    "feDistantLight", "feDropShadow", "feFlood", "feFuncA", "feFuncB", "feFuncG", "feFuncR",
    "feGaussianBlur", "feImage", "feMerge", "feMergeNode", "feMorphology", "feOffset",
    "fePointLight", "feSpecularLighting", "feSpotLight", "feTile", "feTurbulence",
    "foreignObject", "glyphRef", "linearGradient", "radialGradient", "textPath",
    // attributes
    "attributeName", "attributeType", "baseFrequency", "baseProfile", "calcMode",
    "clipPathUnits", "diffuseConstant", "edgeMode", "filterUnits", "gradientTransform",
    "gradientUnits", "kernelMatrix", "kernelUnitLength", "keyPoints", "keySplines",
    "keyTimes", "lengthAdjust", "limitingConeAngle", "markerHeight", "markerUnits",
    "markerWidth", "maskContentUnits", "maskUnits", "numOctaves", "pathLength",
    "patternContentUnits", "patternTransform", "patternUnits", "pointsAtX", "pointsAtY",
    "pointsAtZ", "preserveAlpha", "preserveAspectRatio", "primitiveUnits", "refX", "refY",
    "repeatCount", "repeatDur", "requiredExtensions", "requiredFeatures", "specularConstant",
    "specularExponent", "spreadMethod", "startOffset", "stdDeviation", "stitchTiles",
    "surfaceScale", "systemLanguage", "tableValues", "targetX", "targetY", "textLength",
    "viewBox", "viewTarget", "xChannelSelector", "yChannelSelector", "zoomAndPan",
    "definitionURL",
};
std::string foreignCase(const std::string& lower) {
    for (const char* name : kSvgCase)
        if (equalsIgnoreCase(lower, name)) return name;
    return lower;
}

bool isBreakoutTag(const HtmlToken& t) {
    switch (t.tag) {
    case T_b: case T_big: case T_blockquote: case T_body: case T_br: case T_center: case T_code:
    case T_dd: case T_div: case T_dl: case T_dt: case T_em: case T_embed: case T_h1: case T_h2:
    case T_h3: case T_h4: case T_h5: case T_h6: case T_head: case T_hr: case T_i: case T_img:
    case T_li: case T_listing: case T_menu: case T_meta: case T_nobr: case T_ol: case T_p:
    case T_pre: case T_ruby: case T_s: case T_small: case T_span: case T_strong: case T_strike:
    case T_sub: case T_sup: case T_table: case T_tt: case T_u: case T_ul: case T_var:
        return true;
    case T_font:
        return t.attr("color") || t.attr("face") || t.attr("size");
    default:
        return false;
    }
}

// Moves leading white space from the token into `space`; true when nothing
// else is left.
bool takeSpace(HtmlToken& t, std::string* space) {
    size_t n = 0;
    while (n < t.data.size() && isSpace(t.data[n])) n++;
    if (space) space->assign(t.data, 0, n);
    t.data.erase(0, n);
    return t.data.empty();
}

bool allSpace(const std::string& s) {
    for (char c : s)
        if (!isSpace(c)) return false;
    return true;
}

QuirksMode quirksFor(const HtmlToken& t) {
    if (t.forceQuirks || t.data != "html") return QuirksMode::Quirks;
    std::string pub = lowerAscii(t.publicId), sys = lowerAscii(t.systemId);
    if (pub == "-//w3o//dtd w3 html strict 3.0//en//" || pub == "-/w3c/dtd html 4.0 transitional/en" ||
        pub == "html" || sys == "http://www.ibm.com/data/dtd/v11/ibmxhtml1-transitional.dtd")
        return QuirksMode::Quirks;
    static const char* const kQuirky[] = {
        "+//silmaril//dtd html pro v0r11 19970101//", "-//as//dtd html 3.0 aswedit + extensions//",
        "-//advasoft ltd//dtd html 3.0 aswedit + extensions//", "-//ietf//dtd html",
        "-//metrius//dtd metrius presentational//", "-//microsoft//dtd internet explorer",
        "-//netscape comm. corp.//dtd", "-//o'reilly and associates//dtd html",
        "-//sq//dtd html 2.0 hotmetal + extensions//", "-//softquad",
        "-//spyglass//dtd html 2.0 extended//", "-//sun microsystems corp.//dtd hotjava",
        "-//w3c//dtd html 3 1995-03-24//", "-//w3c//dtd html 3.2", "-//w3c//dtd html 3.0",
        "-//w3c//dtd html 4.0 frameset//", "-//w3c//dtd html 4.0 transitional//",
        "-//w3c//dtd html experimental", "-//w3c//dtd w3 html//", "-//w3o//dtd w3 html 3.0//",
        "-//webtechs//dtd mozilla html",
    };
    for (const char* prefix : kQuirky)
        if (pub.compare(0, strlen(prefix), prefix) == 0) return QuirksMode::Quirks;
    bool html401 = pub.compare(0, 32, "-//w3c//dtd html 4.01 frameset//") == 0 ||
                   pub.compare(0, 36, "-//w3c//dtd html 4.01 transitional//") == 0;
    if (html401) return t.hasSystem ? QuirksMode::Limited : QuirksMode::Quirks;
    if (pub.compare(0, 32, "-//w3c//dtd xhtml 1.0 frameset//") == 0 ||
        pub.compare(0, 36, "-//w3c//dtd xhtml 1.0 transitional//") == 0)
        return QuirksMode::Limited;
    return QuirksMode::No;
}

}  // namespace

HtmlParser::HtmlParser(Document* doc) : doc_(doc) {}

void HtmlParser::feed(sv utf8) {
    if (done_) return;
    tok_.append(utf8);
    run();
}

void HtmlParser::finish() {
    if (done_) return;
    tok_.finish();
    run();
    done_ = true;
}

void HtmlParser::run() {
    HtmlToken t;
    while (!done_) {
        Element* cur = current();
        tok_.allowCdata(cur && cur->ns != NS_HTML);
        if (!tok_.next(t)) return;
        if (doc_->nodeCount > kMaxNodes && t.type != HtmlToken::Eof) continue;   // drop the rest
        process(t);
        if (t.type == HtmlToken::Eof) return;
    }
}

void HtmlParser::stop() {
    open_.clear();
    done_ = true;
}

void HtmlParser::process(HtmlToken& t) {
    if (ignoreLf_) {
        ignoreLf_ = false;
        if (t.type == HtmlToken::Character && !t.data.empty() && t.data[0] == '\n') {
            t.data.erase(0, 1);
            if (t.data.empty()) return;
        }
    }
    for (int guard = 0; guard < 100; guard++) {
        Element* cur = current();
        bool html = !cur || cur->ns == NS_HTML || t.type == HtmlToken::Eof ||
                    (isMathTextIntegration(cur) &&
                     ((t.type == HtmlToken::StartTag && t.data != "mglyph" && t.data != "malignmark") ||
                      t.type == HtmlToken::Character)) ||
                    (cur->ns == NS_MATH && *cur->name == "annotation-xml" &&
                     t.type == HtmlToken::StartTag && t.tag == T_svg) ||
                    (isHtmlIntegration(cur) &&
                     (t.type == HtmlToken::StartTag || t.type == HtmlToken::Character));
        if (html ? processInMode(mode_, t) : processForeign(t)) return;
    }
}

bool HtmlParser::processInMode(Mode mode, HtmlToken& t) {
    switch (mode) {
    case Initial: return modeInitial(t);
    case BeforeHtml: return modeBeforeHtml(t);
    case BeforeHead: return modeBeforeHead(t);
    case InHead: return modeInHead(t);
    case InHeadNoscript: return modeInHeadNoscript(t);
    case AfterHead: return modeAfterHead(t);
    case InBody: return modeInBody(t);
    case TextMode: return modeText(t);
    case InTable: return modeInTable(t);
    case InCaption: return modeInCaption(t);
    case InColumnGroup: return modeInColumnGroup(t);
    case InTableBody: return modeInTableBody(t);
    case InRow: return modeInRow(t);
    case InCell: return modeInCell(t);
    case AfterBody: return modeAfterBody(t);
    case InFrameset: return modeInFrameset(t);
    case AfterFrameset: return modeAfterFrameset(t);
    case AfterAfterBody: case AfterAfterFrameset: return modeAfterAfter(t);
    }
    return true;
}

// --- Helpers ----------------------------------------------------------------

Element* HtmlParser::createFor(const HtmlToken& t, Namespace ns) {
    Element* e;
    if (ns == NS_HTML) {
        e = doc_->createElement(t.data, ns);
    } else {
        e = doc_->createElement(ns == NS_SVG ? foreignCase(t.data) : t.data, ns);
        e->tag = t.tag;
    }
    e->attrs.reserve(t.attrs.size());
    for (const HtmlAttr& a : t.attrs) {
        e->attrs.push_back({doc_->atoms.get(ns == NS_HTML ? a.name : foreignCase(a.name)), a.value});
        if (a.name == "id" && !a.value.empty()) e->id = doc_->atoms.get(a.value);
        if (a.name == "class")
            for (sv c : splitSpace(a.value)) e->classes.push_back(doc_->atoms.get(c));
    }
    return e;
}

// "Appropriate place for inserting a node", including foster parenting and the
// depth limit.
void HtmlParser::insertNode(Node* node, Element* overrideTarget) {
    Element* target = overrideTarget ? overrideTarget : current();
    if (!target) {
        doc_->appendChild(node);
        return;
    }
    Node* parent = target;
    Node* before = nullptr;
    if (fosterParenting_ && target->ns == NS_HTML &&
        (target->tag == T_table || target->tag == T_tbody || target->tag == T_tfoot ||
         target->tag == T_thead || target->tag == T_tr)) {
        for (size_t i = open_.size(); i-- > 0;) {
            if (!open_[i]->is(T_table)) continue;
            if (open_[i]->parent) {
                parent = open_[i]->parent;
                before = open_[i];
            } else if (i > 0) {
                parent = open_[i - 1];
            }
            break;
        }
    }
    while (parent->depth >= kMaxTreeDepth && parent->parent) {
        parent = parent->parent;
        before = nullptr;
    }
    // Adjacent text is merged into one node.
    if (node->isText()) {
        Node* sibling = before ? before->prev : parent->lastChild;
        if (sibling && sibling->isText()) {
            static_cast<Text*>(sibling)->data += static_cast<Text*>(node)->data;
            delete node;
            doc_->nodeCount--;
            return;
        }
    }
    parent->insertBefore(node, before);
}

Element* HtmlParser::insertElement(const HtmlToken& t, Namespace ns) {
    Element* e = createFor(t, ns);
    insertNode(e);
    open_.push_back(e);
    inserted.push_back(e);
    // Past the cap the element is closed immediately (see kMaxOpenElements).
    if (open_.size() > kMaxOpenElements) open_.pop_back();
    return e;
}

void HtmlParser::insertText(sv text) {
    if (text.empty()) return;
    Element* cur = current();
    // Fast path: extend the current node's last text child.
    if (cur && !fosterParenting_ && cur->lastChild && cur->lastChild->isText() &&
        cur->depth < kMaxTreeDepth) {
        static_cast<Text*>(cur->lastChild)->data.append(text);
        return;
    }
    insertNode(doc_->createText(text));
}

void HtmlParser::insertComment(const HtmlToken& t, Node* parent) {
    Comment* c = new Comment;
    c->data = t.data;
    doc_->nodeCount++;
    if (parent) parent->appendChild(c);
    else insertNode(c);
}

void HtmlParser::mergeAttributes(Element* e, const HtmlToken& t) {
    for (const HtmlAttr& a : t.attrs)
        if (!e->hasAttr(a.name)) e->setAttr(a.name, a.value);
}

void HtmlParser::pop() {
    if (open_.empty()) return;
    Element* e = open_.back();
    open_.pop_back();
    if (e->ns == NS_HTML ? (e->tag == T_style || e->tag == T_title || e->tag == T_textarea ||
                            e->tag == T_select || e->tag == T_script || e->tag == T_object)
                         : e->tag == T_svg)
        closed.push_back(e);
}

void HtmlParser::popUntil(Tag tag) {
    while (!open_.empty()) {
        bool match = open_.back()->is(tag);
        pop();
        if (match) break;
    }
}

void HtmlParser::popUntilElement(Element* e) {
    while (!open_.empty()) {
        bool match = open_.back() == e;
        pop();
        if (match) break;
    }
}

bool HtmlParser::inStack(const Element* e) const {
    return std::find(open_.begin(), open_.end(), e) != open_.end();
}

static bool scopeBoundary(const Element* e, int scope) {
    if (scope == 3) return e->is(T_html) || e->is(T_table) || e->is(T_template);
    if (e->ns == NS_HTML) {
        switch (e->tag) {
        case T_applet: case T_caption: case T_html: case T_table: case T_td: case T_th:
        case T_marquee: case T_object: case T_select: case T_template:
            return true;
        case T_ol: case T_ul:
            return scope == 1;
        case T_button:
            return scope == 2;
        default:
            return false;
        }
    }
    return isSpecial(e);        // the foreign boundary elements are exactly these
}

bool HtmlParser::inScope(Tag tag, Scope scope) const {
    for (size_t i = open_.size(); i-- > 0;) {
        if (open_[i]->is(tag)) return true;
        if (scopeBoundary(open_[i], scope)) return false;
    }
    return false;
}

bool HtmlParser::elementInScope(const Element* e) const {
    for (size_t i = open_.size(); i-- > 0;) {
        if (open_[i] == e) return true;
        if (scopeBoundary(open_[i], ScopeDefault)) return false;
    }
    return false;
}

bool HtmlParser::headingInScope() const {
    for (size_t i = open_.size(); i-- > 0;) {
        if (open_[i]->ns == NS_HTML && isHeading(open_[i]->tag)) return true;
        if (scopeBoundary(open_[i], ScopeDefault)) return false;
    }
    return false;
}

void HtmlParser::generateImpliedEndTags(Tag except) {
    while (!open_.empty() && open_.back()->ns == NS_HTML && impliedEnd(open_.back()->tag) &&
           open_.back()->tag != except)
        pop();
}

void HtmlParser::closeP() {
    if (!inScope(T_p, ScopeButton)) return;
    generateImpliedEndTags(T_p);
    popUntil(T_p);
}

void HtmlParser::pushFormatting(Element* e) {
    if (e != current()) return;         // closed at once by the open element cap
    // Noah's Ark: at most three identical entries after the last marker.
    int same = 0;
    for (size_t i = formatting_.size(); i-- > 0;) {
        Element* f = formatting_[i].element;
        if (!f) break;
        if (f->name != e->name || f->ns != e->ns || f->attrs.size() != e->attrs.size()) continue;
        bool equal = true;
        for (const Attr& a : e->attrs) {
            const std::string* v = f->attr(*a.name);
            equal = equal && v && *v == a.value;
        }
        if (equal && ++same == 3) {
            formatting_.erase(formatting_.begin() + long(i));
            break;
        }
    }
    if (formatting_.size() >= kMaxFormatting) formatting_.erase(formatting_.begin());
    formatting_.push_back({e});
}

static Element* cloneElement(Document* doc, const Element* e) {
    Element* c = doc->createElement(*e->name, e->ns);
    c->tag = e->tag;
    c->attrs = e->attrs;
    c->id = e->id;
    c->classes = e->classes;
    return c;
}

void HtmlParser::reconstructFormatting() {
    if (formatting_.empty()) return;
    size_t i = formatting_.size() - 1;
    if (!formatting_[i].element || inStack(formatting_[i].element)) return;
    while (i > 0) {
        Element* prev = formatting_[i - 1].element;
        if (!prev || inStack(prev)) break;
        i--;
    }
    for (; i < formatting_.size(); i++) {
        Element* e = cloneElement(doc_, formatting_[i].element);
        insertNode(e);
        open_.push_back(e);
        inserted.push_back(e);
        formatting_[i].element = e;
    }
}

void HtmlParser::clearFormattingToMarker() {
    while (!formatting_.empty()) {
        bool marker = !formatting_.back().element;
        formatting_.pop_back();
        if (marker) break;
    }
}

void HtmlParser::anyOtherEndTag(const HtmlToken& t) {
    for (size_t i = open_.size(); i-- > 0;) {
        Element* node = open_[i];
        if (node->ns == NS_HTML && *node->name == t.data) {
            generateImpliedEndTags(t.tag == T_NONE ? T_COUNT : t.tag);
            while (open_.size() > i) pop();
            return;
        }
        if (isSpecial(node)) return;
    }
}

void HtmlParser::adoptionAgency(const HtmlToken& t) {
    Tag subject = t.tag;
    Element* cur = current();
    auto listIndex = [&](const Element* e) {
        for (size_t i = formatting_.size(); i-- > 0;)
            if (formatting_[i].element == e) return long(i);
        return -1l;
    };
    if (cur && cur->is(subject) && listIndex(cur) < 0) {
        pop();
        return;
    }
    for (int outer = 0; outer < 8; outer++) {
        Element* fmt = nullptr;
        for (size_t i = formatting_.size(); i-- > 0;) {
            if (!formatting_[i].element) break;
            if (formatting_[i].element->is(subject)) {
                fmt = formatting_[i].element;
                break;
            }
        }
        if (!fmt) {
            anyOtherEndTag(t);
            return;
        }
        auto stackIt = std::find(open_.begin(), open_.end(), fmt);
        if (stackIt == open_.end()) {
            formatting_.erase(formatting_.begin() + listIndex(fmt));
            return;
        }
        if (!elementInScope(fmt)) return;
        size_t fmtPos = size_t(stackIt - open_.begin());
        size_t furthestPos = 0;
        Element* furthest = nullptr;
        for (size_t i = fmtPos + 1; i < open_.size(); i++)
            if (isSpecial(open_[i])) {
                furthest = open_[i];
                furthestPos = i;
                break;
            }
        if (!furthest) {
            while (open_.size() > fmtPos) pop();
            formatting_.erase(formatting_.begin() + listIndex(fmt));
            return;
        }
        Element* commonAncestor = fmtPos > 0 ? open_[fmtPos - 1] : nullptr;
        long bookmark = listIndex(fmt);
        Element* lastNode = furthest;
        size_t nodePos = furthestPos;
        for (int inner = 1;; inner++) {
            nodePos--;                      // the element above in the stack
            Element* node = open_[nodePos];
            if (node == fmt) break;
            long li = listIndex(node);
            if (inner > 3 && li >= 0) {
                formatting_.erase(formatting_.begin() + li);
                if (li < bookmark) bookmark--;
                li = -1;
            }
            if (li < 0) {
                open_.erase(open_.begin() + long(nodePos));
                furthestPos--;
                continue;
            }
            Element* clone = cloneElement(doc_, node);
            inserted.push_back(clone);
            formatting_[size_t(li)].element = clone;
            open_[nodePos] = clone;
            node = clone;
            if (lastNode == furthest) bookmark = li + 1;
            node->appendChild(lastNode);
            lastNode = node;
        }
        // Place lastNode at the appropriate place under the common ancestor.
        if (commonAncestor) {
            lastNode->remove();
            insertNode(lastNode, commonAncestor);
        }
        Element* clone = cloneElement(doc_, fmt);
        inserted.push_back(clone);
        while (furthest->firstChild) clone->appendChild(furthest->firstChild);
        furthest->appendChild(clone);
        long oldIndex = listIndex(fmt);
        formatting_.erase(formatting_.begin() + oldIndex);
        if (oldIndex < bookmark) bookmark--;
        bookmark = std::min<long>(std::max<long>(bookmark, 0), long(formatting_.size()));
        formatting_.insert(formatting_.begin() + bookmark, {clone});
        open_.erase(std::find(open_.begin(), open_.end(), fmt));
        auto furthestIt = std::find(open_.begin(), open_.end(), furthest);
        open_.insert(furthestIt + 1, clone);
    }
}

void HtmlParser::clearStackToTable(int level) {
    while (!open_.empty()) {
        Element* e = open_.back();
        bool stopHere = e->is(T_html) || e->is(T_template);
        if (level == 0) stopHere = stopHere || e->is(T_table);
        if (level == 1) stopHere = stopHere || e->is(T_tbody) || e->is(T_tfoot) || e->is(T_thead);
        if (level == 2) stopHere = stopHere || e->is(T_tr);
        if (stopHere) break;
        pop();
    }
}

void HtmlParser::closeCell() {
    generateImpliedEndTags();
    while (!open_.empty()) {
        bool cell = open_.back()->is(T_td) || open_.back()->is(T_th);
        pop();
        if (cell) break;
    }
    clearFormattingToMarker();
    mode_ = InRow;
}

void HtmlParser::resetInsertionMode() {
    for (size_t i = open_.size(); i-- > 0;) {
        Element* node = open_[i];
        bool last = i == 0;
        if (node->ns != NS_HTML) continue;
        switch (node->tag) {
        case T_td: case T_th:
            if (!last) { mode_ = InCell; return; }
            break;
        case T_tr: mode_ = InRow; return;
        case T_tbody: case T_thead: case T_tfoot: mode_ = InTableBody; return;
        case T_caption: mode_ = InCaption; return;
        case T_colgroup: mode_ = InColumnGroup; return;
        case T_table: mode_ = InTable; return;
        case T_head:
            if (!last) { mode_ = InHead; return; }
            break;
        case T_body: mode_ = InBody; return;
        case T_frameset: mode_ = InFrameset; return;
        case T_html: mode_ = head_ ? AfterHead : BeforeHead; return;
        default: break;
        }
    }
    mode_ = InBody;
}

void HtmlParser::rawText(HtmlToken& t, HtmlTokenizer::State state) {
    insertElement(t);
    // An element that was closed at once by the depth cap has no text mode.
    if (current() && *current()->name == t.data) {
        tok_.setState(state, t.data);
        originalMode_ = mode_;
        mode_ = TextMode;
    } else {
        tok_.setState(state, t.data);
        originalMode_ = mode_;
        mode_ = TextMode;
        open_.push_back(inserted.back());
    }
}

// --- Insertion modes ----------------------------------------------------------

bool HtmlParser::modeInitial(HtmlToken& t) {
    switch (t.type) {
    case HtmlToken::Character:
        if (takeSpace(t, nullptr)) return true;
        break;
    case HtmlToken::Comment:
        insertComment(t, doc_);
        return true;
    case HtmlToken::Doctype: {
        Doctype* d = new Doctype;
        d->name = t.data;
        d->publicId = t.publicId;
        d->systemId = t.systemId;
        doc_->nodeCount++;
        doc_->appendChild(d);
        doc_->quirks = quirksFor(t);
        mode_ = BeforeHtml;
        return true;
    }
    default:
        break;
    }
    doc_->quirks = QuirksMode::Quirks;
    mode_ = BeforeHtml;
    return false;
}

bool HtmlParser::modeBeforeHtml(HtmlToken& t) {
    switch (t.type) {
    case HtmlToken::Doctype:
        return true;
    case HtmlToken::Comment:
        insertComment(t, doc_);
        return true;
    case HtmlToken::Character:
        if (takeSpace(t, nullptr)) return true;
        break;
    case HtmlToken::StartTag:
        if (t.tag == T_html) {
            Element* e = createFor(t, NS_HTML);
            doc_->appendChild(e);
            open_.push_back(e);
            inserted.push_back(e);
            mode_ = BeforeHead;
            return true;
        }
        break;
    case HtmlToken::EndTag:
        if (t.tag != T_head && t.tag != T_body && t.tag != T_html && t.tag != T_br) return true;
        break;
    default:
        break;
    }
    Element* e = doc_->createElement("html");
    doc_->appendChild(e);
    open_.push_back(e);
    inserted.push_back(e);
    mode_ = BeforeHead;
    return false;
}

bool HtmlParser::modeBeforeHead(HtmlToken& t) {
    switch (t.type) {
    case HtmlToken::Character:
        if (takeSpace(t, nullptr)) return true;
        break;
    case HtmlToken::Comment:
        insertComment(t);
        return true;
    case HtmlToken::Doctype:
        return true;
    case HtmlToken::StartTag:
        if (t.tag == T_html) return modeInBody(t);
        if (t.tag == T_head) {
            head_ = insertElement(t);
            mode_ = InHead;
            return true;
        }
        break;
    case HtmlToken::EndTag:
        if (t.tag != T_head && t.tag != T_body && t.tag != T_html && t.tag != T_br) return true;
        break;
    default:
        break;
    }
    HtmlToken head;
    head.type = HtmlToken::StartTag;
    head.data = "head";
    head.tag = T_head;
    head_ = insertElement(head);
    mode_ = InHead;
    return false;
}

bool HtmlParser::modeInHead(HtmlToken& t) {
    switch (t.type) {
    case HtmlToken::Character: {
        std::string space;
        bool only = takeSpace(t, &space);
        insertText(space);
        if (only) return true;
        break;
    }
    case HtmlToken::Comment:
        insertComment(t);
        return true;
    case HtmlToken::Doctype:
        return true;
    case HtmlToken::StartTag:
        switch (t.tag) {
        case T_html:
            return modeInBody(t);
        case T_base: case T_basefont: case T_bgsound: case T_link:
            insertElement(t);
            pop();
            return true;
        case T_meta: {
            insertElement(t);
            pop();
            Encoding enc;
            const std::string* charset = t.attr("charset");
            const std::string* equiv = t.attr("http-equiv");
            const std::string* content = t.attr("content");
            bool found = charset ? findEncoding(*charset, &enc)
                                 : equiv && content && equalsIgnoreCase(*equiv, "content-type") &&
                                       encodingFromMetaContent(*content, &enc);
            if (found && onEncoding) onEncoding(enc);
            return true;
        }
        case T_title:
            rawText(t, HtmlTokenizer::Rcdata);
            return true;
        case T_noframes: case T_style:
            rawText(t, HtmlTokenizer::Rawtext);
            return true;
        case T_noscript:
            insertElement(t);
            mode_ = InHeadNoscript;
            return true;
        case T_script:
            rawText(t, HtmlTokenizer::ScriptData);
            return true;
        case T_template:
            // Templates are inert without scripts; their content is parsed as
            // ordinary children and never rendered.
            insertElement(t);
            return true;
        case T_head:
            return true;
        default:
            break;
        }
        break;
    case HtmlToken::EndTag:
        if (t.tag == T_head) {
            pop();
            mode_ = AfterHead;
            return true;
        }
        if (t.tag == T_template) {
            if (inStack(current()) && inScope(T_template)) popUntil(T_template);
            return true;
        }
        if (t.tag != T_body && t.tag != T_html && t.tag != T_br) return true;
        break;
    default:
        break;
    }
    // Anything else: leave the head (also closes an open <template>).
    while (current() && !current()->is(T_head)) pop();
    pop();
    mode_ = AfterHead;
    return false;
}

bool HtmlParser::modeInHeadNoscript(HtmlToken& t) {
    switch (t.type) {
    case HtmlToken::Doctype:
        return true;
    case HtmlToken::Comment:
        return modeInHead(t);
    case HtmlToken::Character: {
        std::string space;
        bool only = takeSpace(t, &space);
        insertText(space);
        if (only) return true;
        break;
    }
    case HtmlToken::StartTag:
        if (t.tag == T_html) return modeInBody(t);
        if (t.tag == T_basefont || t.tag == T_bgsound || t.tag == T_link || t.tag == T_meta ||
            t.tag == T_noframes || t.tag == T_style)
            return modeInHead(t);
        if (t.tag == T_head || t.tag == T_noscript) return true;
        break;
    case HtmlToken::EndTag:
        if (t.tag == T_noscript) {
            pop();
            mode_ = InHead;
            return true;
        }
        if (t.tag != T_br) return true;
        break;
    default:
        break;
    }
    pop();
    mode_ = InHead;
    return false;
}

bool HtmlParser::modeAfterHead(HtmlToken& t) {
    switch (t.type) {
    case HtmlToken::Character: {
        std::string space;
        bool only = takeSpace(t, &space);
        insertText(space);
        if (only) return true;
        break;
    }
    case HtmlToken::Comment:
        insertComment(t);
        return true;
    case HtmlToken::Doctype:
        return true;
    case HtmlToken::StartTag:
        switch (t.tag) {
        case T_html:
            return modeInBody(t);
        case T_body:
            insertElement(t);
            framesetOk_ = false;
            mode_ = InBody;
            return true;
        case T_frameset:
            insertElement(t);
            mode_ = InFrameset;
            return true;
        case T_base: case T_basefont: case T_bgsound: case T_link: case T_meta: case T_noframes:
        case T_script: case T_style: case T_template: case T_title: {
            // Head content after </head> still goes into the head element.
            if (!head_) break;
            open_.push_back(head_);
            modeInHead(t);
            auto it = std::find(open_.begin(), open_.end(), head_);
            if (it != open_.end()) open_.erase(it);
            return true;
        }
        case T_head:
            return true;
        default:
            break;
        }
        break;
    case HtmlToken::EndTag:
        if (t.tag != T_body && t.tag != T_html && t.tag != T_br) return true;
        break;
    default:
        break;
    }
    HtmlToken body;
    body.type = HtmlToken::StartTag;
    body.data = "body";
    body.tag = T_body;
    insertElement(body);
    mode_ = InBody;
    return false;
}

bool HtmlParser::modeText(HtmlToken& t) {
    if (t.type == HtmlToken::Character) {
        insertText(t.data);
        return true;
    }
    pop();
    mode_ = originalMode_;
    return t.type != HtmlToken::Eof;        // the end tag is consumed, EOF is reprocessed
}

bool HtmlParser::modeInBody(HtmlToken& t) {
    switch (t.type) {
    case HtmlToken::Character:
        reconstructFormatting();
        insertText(t.data);
        if (framesetOk_ && !allSpace(t.data)) framesetOk_ = false;
        return true;
    case HtmlToken::Comment:
        insertComment(t);
        return true;
    case HtmlToken::Doctype:
        return true;
    case HtmlToken::StartTag:
        bodyStartTag(t);
        return true;
    case HtmlToken::EndTag:
        if (t.tag == T_body || t.tag == T_html) {
            if (!inScope(T_body)) return true;
            mode_ = AfterBody;
            return t.tag == T_body;
        }
        bodyEndTag(t);
        return true;
    case HtmlToken::Eof:
        stop();
        return true;
    }
    return true;
}

void HtmlParser::bodyStartTag(HtmlToken& t) {
    switch (t.tag) {
    case T_html:
        if (!open_.empty()) mergeAttributes(open_[0], t);
        return;
    case T_base: case T_basefont: case T_bgsound: case T_link: case T_meta: case T_noframes:
    case T_script: case T_style: case T_template: case T_title:
        modeInHead(t);
        return;
    case T_body:
        if (open_.size() >= 2 && open_[1]->is(T_body)) {
            framesetOk_ = false;
            mergeAttributes(open_[1], t);
        }
        return;
    case T_frameset:
        if (open_.size() < 2 || !open_[1]->is(T_body) || !framesetOk_) return;
        {
            // The body holds only white space so far; forget what was in it.
            Element* body = open_[1];
            auto inBody = [&](Element* e) { return body->contains(e); };
            inserted.erase(std::remove_if(inserted.begin(), inserted.end(), inBody), inserted.end());
            closed.erase(std::remove_if(closed.begin(), closed.end(), inBody), closed.end());
            formatting_.clear();
            destroyTree(body);
            open_.resize(1);
        }
        insertElement(t);
        mode_ = InFrameset;
        return;
    case T_address: case T_article: case T_aside: case T_blockquote: case T_center:
    case T_details: case T_dialog: case T_dir: case T_div: case T_dl: case T_fieldset:
    case T_figcaption: case T_figure: case T_footer: case T_header: case T_hgroup: case T_main:
    case T_menu: case T_nav: case T_ol: case T_p: case T_search: case T_section:
    case T_summary: case T_ul:
        closeP();
        insertElement(t);
        return;
    case T_h1: case T_h2: case T_h3: case T_h4: case T_h5: case T_h6:
        closeP();
        if (current() && current()->ns == NS_HTML && isHeading(current()->tag)) pop();
        insertElement(t);
        return;
    case T_pre: case T_listing:
        closeP();
        insertElement(t);
        ignoreLf_ = true;
        framesetOk_ = false;
        return;
    case T_form:
        if (form_) return;
        closeP();
        form_ = insertElement(t);
        return;
    case T_li: case T_dd: case T_dt: {
        framesetOk_ = false;
        for (size_t i = open_.size(); i-- > 0;) {
            Element* node = open_[i];
            bool match = t.tag == T_li ? node->is(T_li) : (node->is(T_dd) || node->is(T_dt));
            if (match) {
                Tag found = node->tag;
                generateImpliedEndTags(found);
                popUntil(found);
                break;
            }
            if (isSpecial(node) && !node->is(T_address) && !node->is(T_div) && !node->is(T_p)) break;
        }
        closeP();
        insertElement(t);
        return;
    }
    case T_plaintext:
        closeP();
        insertElement(t);
        tok_.setState(HtmlTokenizer::Plaintext);
        return;
    case T_button:
        if (inScope(T_button)) {
            generateImpliedEndTags();
            popUntil(T_button);
        }
        reconstructFormatting();
        insertElement(t);
        framesetOk_ = false;
        return;
    case T_a:
        for (size_t i = formatting_.size(); i-- > 0;) {
            Element* f = formatting_[i].element;
            if (!f) break;
            if (!f->is(T_a)) continue;
            adoptionAgency(t);
            for (size_t j = 0; j < formatting_.size(); j++)
                if (formatting_[j].element == f) { formatting_.erase(formatting_.begin() + long(j)); break; }
            auto it = std::find(open_.begin(), open_.end(), f);
            if (it != open_.end()) open_.erase(it);
            break;
        }
        reconstructFormatting();
        pushFormatting(insertElement(t));
        return;
    case T_b: case T_big: case T_code: case T_em: case T_font: case T_i: case T_s: case T_small:
    case T_strike: case T_strong: case T_tt: case T_u:
        reconstructFormatting();
        pushFormatting(insertElement(t));
        return;
    case T_nobr:
        reconstructFormatting();
        if (inScope(T_nobr)) {
            adoptionAgency(t);
            reconstructFormatting();
        }
        pushFormatting(insertElement(t));
        return;
    case T_applet: case T_marquee: case T_object:
        reconstructFormatting();
        insertElement(t);
        formatting_.push_back({nullptr});
        framesetOk_ = false;
        return;
    case T_table:
        if (doc_->quirks != QuirksMode::Quirks) closeP();
        insertElement(t);
        framesetOk_ = false;
        mode_ = InTable;
        return;
    case T_image:
        t.data = "img";
        t.tag = T_img;
        [[fallthrough]];
    case T_area: case T_br: case T_embed: case T_img: case T_keygen: case T_wbr:
        reconstructFormatting();
        insertElement(t);
        pop();
        framesetOk_ = false;
        return;
    case T_input: {
        if (inScope(T_select)) popUntil(T_select);
        reconstructFormatting();
        insertElement(t);
        pop();
        const std::string* type = t.attr("type");
        if (!type || !equalsIgnoreCase(*type, "hidden")) framesetOk_ = false;
        return;
    }
    case T_param: case T_source: case T_track:
        insertElement(t);
        pop();
        return;
    case T_hr:
        if (inScope(T_select)) generateImpliedEndTags();
        closeP();
        insertElement(t);
        pop();
        framesetOk_ = false;
        return;
    case T_textarea:
        rawText(t, HtmlTokenizer::Rcdata);
        ignoreLf_ = true;
        framesetOk_ = false;
        return;
    case T_xmp:
        closeP();
        reconstructFormatting();
        framesetOk_ = false;
        rawText(t, HtmlTokenizer::Rawtext);
        return;
    case T_iframe:
        framesetOk_ = false;
        rawText(t, HtmlTokenizer::Rawtext);
        return;
    case T_noembed:
        rawText(t, HtmlTokenizer::Rawtext);
        return;
    case T_select:
        // Select content is parsed like any other content (the standard dropped
        // the "in select" modes); a nested <select> closes the open one.
        if (inScope(T_select)) {
            popUntil(T_select);
            return;
        }
        reconstructFormatting();
        insertElement(t);
        framesetOk_ = false;
        return;
    case T_optgroup: case T_option:
        if (inScope(T_select)) generateImpliedEndTags(t.tag == T_option ? T_optgroup : T_NONE);
        else if (current() && current()->is(T_option)) pop();
        reconstructFormatting();
        insertElement(t);
        return;
    case T_rb: case T_rtc:
        if (inScope(T_ruby)) generateImpliedEndTags();
        insertElement(t);
        return;
    case T_rp: case T_rt:
        if (inScope(T_ruby)) generateImpliedEndTags(T_rtc);
        insertElement(t);
        return;
    case T_math: case T_svg: {
        reconstructFormatting();
        insertElement(t, t.tag == T_svg ? NS_SVG : NS_MATH);
        if (t.selfClosing) {
            if (current()) current()->selfClosed = true;
            pop();
        }
        return;
    }
    case T_caption: case T_col: case T_colgroup: case T_frame: case T_head: case T_tbody:
    case T_td: case T_tfoot: case T_th: case T_thead: case T_tr:
        return;
    default:
        reconstructFormatting();
        insertElement(t);
        return;
    }
}

void HtmlParser::bodyEndTag(HtmlToken& t) {
    switch (t.tag) {
    case T_address: case T_article: case T_aside: case T_blockquote: case T_button:
    case T_center: case T_details: case T_dialog: case T_dir: case T_div: case T_dl:
    case T_fieldset: case T_figcaption: case T_figure: case T_footer: case T_header:
    case T_hgroup: case T_listing: case T_main: case T_menu: case T_nav: case T_ol: case T_pre:
    case T_search: case T_section: case T_select: case T_summary: case T_ul:
        if (!inScope(t.tag)) return;
        generateImpliedEndTags();
        popUntil(t.tag);
        return;
    case T_form: {
        Element* node = form_;
        form_ = nullptr;
        if (!node || !elementInScope(node)) return;
        generateImpliedEndTags();
        auto it = std::find(open_.begin(), open_.end(), node);
        if (it != open_.end()) open_.erase(it);
        return;
    }
    case T_p:
        if (!inScope(T_p, ScopeButton)) {
            HtmlToken p;
            p.type = HtmlToken::StartTag;
            p.data = "p";
            p.tag = T_p;
            insertElement(p);
        }
        closeP();
        return;
    case T_li:
        if (!inScope(T_li, ScopeListItem)) return;
        generateImpliedEndTags(T_li);
        popUntil(T_li);
        return;
    case T_dd: case T_dt:
        if (!inScope(t.tag)) return;
        generateImpliedEndTags(t.tag);
        popUntil(t.tag);
        return;
    case T_h1: case T_h2: case T_h3: case T_h4: case T_h5: case T_h6:
        if (!headingInScope()) return;
        generateImpliedEndTags();
        while (!open_.empty()) {
            bool heading = open_.back()->ns == NS_HTML && isHeading(open_.back()->tag);
            pop();
            if (heading) break;
        }
        return;
    case T_applet: case T_marquee: case T_object:
        if (!inScope(t.tag)) return;
        generateImpliedEndTags();
        popUntil(t.tag);
        clearFormattingToMarker();
        return;
    case T_br: {
        HtmlToken br;
        br.type = HtmlToken::StartTag;
        br.data = "br";
        br.tag = T_br;
        bodyStartTag(br);
        return;
    }
    case T_template:
        modeInHead(t);
        return;
    default:
        if (isFormattingTag(t.tag)) adoptionAgency(t);
        else anyOtherEndTag(t);
        return;
    }
}

bool HtmlParser::modeInTable(HtmlToken& t) {
    auto fosterInBody = [&] {
        fosterParenting_ = true;
        bool r = modeInBody(t);
        fosterParenting_ = false;
        return r;
    };
    switch (t.type) {
    case HtmlToken::Character: {
        Element* cur = current();
        bool tableContext = cur && cur->ns == NS_HTML &&
                            (cur->tag == T_table || cur->tag == T_tbody || cur->tag == T_tfoot ||
                             cur->tag == T_thead || cur->tag == T_tr);
        if (tableContext && allSpace(t.data)) {
            insertText(t.data);
            return true;
        }
        return fosterInBody();
    }
    case HtmlToken::Comment:
        insertComment(t);
        return true;
    case HtmlToken::Doctype:
        return true;
    case HtmlToken::StartTag:
        switch (t.tag) {
        case T_caption:
            clearStackToTable(0);
            formatting_.push_back({nullptr});
            insertElement(t);
            mode_ = InCaption;
            return true;
        case T_colgroup:
            clearStackToTable(0);
            insertElement(t);
            mode_ = InColumnGroup;
            return true;
        case T_col: {
            clearStackToTable(0);
            HtmlToken g;
            g.type = HtmlToken::StartTag;
            g.data = "colgroup";
            g.tag = T_colgroup;
            insertElement(g);
            mode_ = InColumnGroup;
            return false;
        }
        case T_tbody: case T_tfoot: case T_thead:
            clearStackToTable(0);
            insertElement(t);
            mode_ = InTableBody;
            return true;
        case T_td: case T_th: case T_tr: {
            clearStackToTable(0);
            HtmlToken b;
            b.type = HtmlToken::StartTag;
            b.data = "tbody";
            b.tag = T_tbody;
            insertElement(b);
            mode_ = InTableBody;
            return false;
        }
        case T_table:
            if (!inScope(T_table, ScopeTable)) return true;
            popUntil(T_table);
            resetInsertionMode();
            return false;
        case T_style: case T_script: case T_template:
            return modeInHead(t);
        case T_input: {
            const std::string* type = t.attr("type");
            if (!type || !equalsIgnoreCase(*type, "hidden")) break;
            insertElement(t);
            pop();
            return true;
        }
        case T_form:
            if (form_) return true;
            form_ = insertElement(t);
            pop();
            return true;
        default:
            break;
        }
        break;
    case HtmlToken::EndTag:
        switch (t.tag) {
        case T_table:
            if (!inScope(T_table, ScopeTable)) return true;
            popUntil(T_table);
            resetInsertionMode();
            return true;
        case T_body: case T_caption: case T_col: case T_colgroup: case T_html: case T_tbody:
        case T_td: case T_tfoot: case T_th: case T_thead: case T_tr:
            return true;
        case T_template:
            return modeInHead(t);
        default:
            break;
        }
        break;
    case HtmlToken::Eof:
        return modeInBody(t);
    }
    return fosterInBody();
}

bool HtmlParser::modeInCaption(HtmlToken& t) {
    auto closeCaption = [&] {
        if (!inScope(T_caption, ScopeTable)) return false;
        generateImpliedEndTags();
        popUntil(T_caption);
        clearFormattingToMarker();
        mode_ = InTable;
        return true;
    };
    if (t.type == HtmlToken::EndTag) {
        if (t.tag == T_caption) {
            closeCaption();
            return true;
        }
        if (t.tag == T_table) return !closeCaption();
        if (t.tag == T_body || t.tag == T_col || t.tag == T_colgroup || t.tag == T_html ||
            t.tag == T_tbody || t.tag == T_td || t.tag == T_tfoot || t.tag == T_th ||
            t.tag == T_thead || t.tag == T_tr)
            return true;
    } else if (t.type == HtmlToken::StartTag) {
        if (t.tag == T_caption || t.tag == T_col || t.tag == T_colgroup || t.tag == T_tbody ||
            t.tag == T_td || t.tag == T_tfoot || t.tag == T_th || t.tag == T_thead || t.tag == T_tr)
            return !closeCaption();
    }
    return modeInBody(t);
}

bool HtmlParser::modeInColumnGroup(HtmlToken& t) {
    switch (t.type) {
    case HtmlToken::Character: {
        std::string space;
        bool only = takeSpace(t, &space);
        insertText(space);
        if (only) return true;
        break;
    }
    case HtmlToken::Comment:
        insertComment(t);
        return true;
    case HtmlToken::Doctype:
        return true;
    case HtmlToken::StartTag:
        if (t.tag == T_html) return modeInBody(t);
        if (t.tag == T_col) {
            insertElement(t);
            pop();
            return true;
        }
        if (t.tag == T_template) return modeInHead(t);
        break;
    case HtmlToken::EndTag:
        if (t.tag == T_colgroup) {
            if (current() && current()->is(T_colgroup)) {
                pop();
                mode_ = InTable;
            }
            return true;
        }
        if (t.tag == T_col) return true;
        if (t.tag == T_template) return modeInHead(t);
        break;
    case HtmlToken::Eof:
        return modeInBody(t);
    }
    if (!current() || !current()->is(T_colgroup)) return true;
    pop();
    mode_ = InTable;
    return false;
}

bool HtmlParser::modeInTableBody(HtmlToken& t) {
    auto closeSection = [&] {
        if (!inScope(T_tbody, ScopeTable) && !inScope(T_thead, ScopeTable) &&
            !inScope(T_tfoot, ScopeTable))
            return false;
        clearStackToTable(1);
        pop();
        mode_ = InTable;
        return true;
    };
    if (t.type == HtmlToken::StartTag) {
        switch (t.tag) {
        case T_tr:
            clearStackToTable(1);
            insertElement(t);
            mode_ = InRow;
            return true;
        case T_th: case T_td: {
            clearStackToTable(1);
            HtmlToken tr;
            tr.type = HtmlToken::StartTag;
            tr.data = "tr";
            tr.tag = T_tr;
            insertElement(tr);
            mode_ = InRow;
            return false;
        }
        case T_caption: case T_col: case T_colgroup: case T_tbody: case T_tfoot: case T_thead:
            return !closeSection();
        default:
            break;
        }
    } else if (t.type == HtmlToken::EndTag) {
        switch (t.tag) {
        case T_tbody: case T_tfoot: case T_thead:
            if (!inScope(t.tag, ScopeTable)) return true;
            clearStackToTable(1);
            pop();
            mode_ = InTable;
            return true;
        case T_table:
            return !closeSection();
        case T_body: case T_caption: case T_col: case T_colgroup: case T_html: case T_td:
        case T_th: case T_tr:
            return true;
        default:
            break;
        }
    }
    return modeInTable(t);
}

bool HtmlParser::modeInRow(HtmlToken& t) {
    auto closeRow = [&] {
        if (!inScope(T_tr, ScopeTable)) return false;
        clearStackToTable(2);
        pop();
        mode_ = InTableBody;
        return true;
    };
    if (t.type == HtmlToken::StartTag) {
        switch (t.tag) {
        case T_th: case T_td:
            clearStackToTable(2);
            insertElement(t);
            mode_ = InCell;
            formatting_.push_back({nullptr});
            return true;
        case T_caption: case T_col: case T_colgroup: case T_tbody: case T_tfoot: case T_thead:
        case T_tr:
            return !closeRow();
        default:
            break;
        }
    } else if (t.type == HtmlToken::EndTag) {
        switch (t.tag) {
        case T_tr:
            closeRow();
            return true;
        case T_table:
            return !closeRow();
        case T_tbody: case T_tfoot: case T_thead:
            if (!inScope(t.tag, ScopeTable)) return true;
            return !closeRow();
        case T_body: case T_caption: case T_col: case T_colgroup: case T_html: case T_td: case T_th:
            return true;
        default:
            break;
        }
    }
    return modeInTable(t);
}

bool HtmlParser::modeInCell(HtmlToken& t) {
    if (t.type == HtmlToken::EndTag) {
        switch (t.tag) {
        case T_td: case T_th:
            if (!inScope(t.tag, ScopeTable)) return true;
            generateImpliedEndTags();
            popUntil(t.tag);
            clearFormattingToMarker();
            mode_ = InRow;
            return true;
        case T_body: case T_caption: case T_col: case T_colgroup: case T_html:
            return true;
        case T_table: case T_tbody: case T_tfoot: case T_thead: case T_tr:
            if (!inScope(t.tag, ScopeTable)) return true;
            closeCell();
            return false;
        default:
            break;
        }
    } else if (t.type == HtmlToken::StartTag) {
        switch (t.tag) {
        case T_caption: case T_col: case T_colgroup: case T_tbody: case T_td: case T_tfoot:
        case T_th: case T_thead: case T_tr:
            if (!inScope(T_td, ScopeTable) && !inScope(T_th, ScopeTable)) return true;
            closeCell();
            return false;
        default:
            break;
        }
    }
    return modeInBody(t);
}

bool HtmlParser::modeAfterBody(HtmlToken& t) {
    switch (t.type) {
    case HtmlToken::Character:
        if (allSpace(t.data)) return modeInBody(t);
        break;
    case HtmlToken::Comment:
        insertComment(t, open_.empty() ? static_cast<Node*>(doc_) : open_[0]);
        return true;
    case HtmlToken::Doctype:
        return true;
    case HtmlToken::StartTag:
        if (t.tag == T_html) return modeInBody(t);
        break;
    case HtmlToken::EndTag:
        if (t.tag == T_html) {
            mode_ = AfterAfterBody;
            return true;
        }
        break;
    case HtmlToken::Eof:
        stop();
        return true;
    }
    mode_ = InBody;
    return false;
}

bool HtmlParser::modeInFrameset(HtmlToken& t) {
    switch (t.type) {
    case HtmlToken::Character: {
        std::string space;
        takeSpace(t, &space);
        insertText(space);
        return true;
    }
    case HtmlToken::Comment:
        insertComment(t);
        return true;
    case HtmlToken::StartTag:
        if (t.tag == T_html) return modeInBody(t);
        if (t.tag == T_frameset) insertElement(t);
        else if (t.tag == T_frame) {
            insertElement(t);
            pop();
        } else if (t.tag == T_noframes) {
            return modeInHead(t);
        }
        return true;
    case HtmlToken::EndTag:
        if (t.tag == T_frameset && current() && !current()->is(T_html)) {
            pop();
            if (current() && !current()->is(T_frameset)) mode_ = AfterFrameset;
        }
        return true;
    case HtmlToken::Eof:
        stop();
        return true;
    default:
        return true;
    }
}

bool HtmlParser::modeAfterFrameset(HtmlToken& t) {
    switch (t.type) {
    case HtmlToken::Character: {
        std::string space;
        takeSpace(t, &space);
        insertText(space);
        return true;
    }
    case HtmlToken::Comment:
        insertComment(t);
        return true;
    case HtmlToken::StartTag:
        if (t.tag == T_html) return modeInBody(t);
        if (t.tag == T_noframes) return modeInHead(t);
        return true;
    case HtmlToken::EndTag:
        if (t.tag == T_html) mode_ = AfterAfterFrameset;
        return true;
    case HtmlToken::Eof:
        stop();
        return true;
    default:
        return true;
    }
}

bool HtmlParser::modeAfterAfter(HtmlToken& t) {
    switch (t.type) {
    case HtmlToken::Comment:
        insertComment(t, doc_);
        return true;
    case HtmlToken::Doctype:
        return true;
    case HtmlToken::Character:
        if (allSpace(t.data)) return modeInBody(t);
        break;
    case HtmlToken::StartTag:
        if (t.tag == T_html) return modeInBody(t);
        if (mode_ == AfterAfterFrameset) return t.tag == T_noframes ? modeInHead(t) : true;
        break;
    case HtmlToken::Eof:
        stop();
        return true;
    default:
        break;
    }
    if (mode_ == AfterAfterFrameset) return true;
    mode_ = InBody;
    return false;
}

bool HtmlParser::processForeign(HtmlToken& t) {
    switch (t.type) {
    case HtmlToken::Character:
        insertText(t.data);
        if (!allSpace(t.data)) framesetOk_ = false;
        return true;
    case HtmlToken::Comment:
        insertComment(t);
        return true;
    case HtmlToken::Doctype:
        return true;
    case HtmlToken::StartTag: {
        if (isBreakoutTag(t)) {
            while (current() && current()->ns != NS_HTML && !isMathTextIntegration(current()) &&
                   !isHtmlIntegration(current()))
                pop();
            return false;
        }
        Element* cur = current();
        insertElement(t, cur->ns);
        if (t.selfClosing) {
            if (current()) current()->selfClosed = true;
            pop();
        }
        return true;
    }
    case HtmlToken::EndTag: {
        if (t.tag == T_br || t.tag == T_p) {
            while (current() && current()->ns != NS_HTML && !isMathTextIntegration(current()) &&
                   !isHtmlIntegration(current()))
                pop();
            return false;
        }
        for (size_t i = open_.size(); i-- > 0;) {
            Element* node = open_[i];
            if (node->ns == NS_HTML) return processInMode(mode_, t);
            if (equalsIgnoreCase(*node->name, t.data)) {
                while (open_.size() > i) pop();
                return true;
            }
        }
        return true;
    }
    default:
        return true;
    }
}

void parseHtml(Document* doc, sv utf8) {
    HtmlParser parser(doc);
    parser.feed(utf8);
    parser.finish();
}

}  // namespace web
