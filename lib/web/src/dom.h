// The document tree.  Nodes are owned by their parent; a Document owns the
// whole tree and the atom table used for names, ids and classes.
#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "util.h"

namespace web {

// Known element names (sorted: tagFromName() uses a binary search).
#define WEB_TAGS(X) \
    X(a) X(abbr) X(address) X(applet) X(area) X(article) X(aside) X(audio) X(b) X(base) \
    X(basefont) X(bdi) X(bdo) X(bgsound) X(big) X(blockquote) X(body) X(br) X(button) \
    X(canvas) X(caption) X(center) X(cite) X(code) X(col) X(colgroup) X(data) X(datalist) \
    X(dd) X(del) X(desc) X(details) X(dfn) X(dialog) X(dir) X(div) X(dl) X(dt) X(em) \
    X(embed) X(fieldset) X(figcaption) X(figure) X(font) X(footer) X(foreignobject) X(form) \
    X(frame) X(frameset) X(h1) X(h2) X(h3) X(h4) X(h5) X(h6) X(head) X(header) X(hgroup) \
    X(hr) X(html) X(i) X(iframe) X(image) X(img) X(input) X(ins) X(kbd) X(keygen) X(label) \
    X(legend) X(li) X(link) X(listing) X(main) X(map) X(mark) X(marquee) X(math) X(menu) \
    X(meta) X(meter) X(mi) X(mn) X(mo) X(ms) X(mtext) X(nav) X(nobr) X(noembed) \
    X(noframes) X(noscript) X(object) X(ol) X(optgroup) X(option) X(output) X(p) X(param) \
    X(picture) X(plaintext) X(pre) X(progress) X(q) X(rb) X(rp) X(rt) X(rtc) X(ruby) X(s) \
    X(samp) X(script) X(search) X(section) X(select) X(slot) X(small) X(source) X(span) \
    X(strike) X(strong) X(style) X(sub) X(summary) X(sup) X(svg) X(table) X(tbody) X(td) \
    X(template) X(textarea) X(tfoot) X(th) X(thead) X(time) X(title) X(tr) X(track) X(tt) \
    X(u) X(ul) X(var) X(video) X(wbr) X(xmp)

enum Tag : uint16_t {
    T_NONE = 0,     // an element the engine has no special knowledge of
#define X(name) T_##name,
    WEB_TAGS(X)
#undef X
    T_COUNT
};
Tag tagFromName(sv lowerName);
const char* tagName(Tag tag);

// Interned strings: equal text gives the same pointer inside one document.
using Atom = const std::string*;
class AtomTable {
public:
    Atom get(sv text);
    Atom find(sv text) const;       // nullptr when the text was never interned
private:
    std::unordered_map<std::string, std::unique_ptr<std::string>> map_;
};

enum class NodeType : uint8_t { Document, Element, Text, Comment, Doctype };
enum Namespace : uint8_t { NS_HTML, NS_SVG, NS_MATH };

struct Element;
struct Document;

struct Node {
    NodeType type;
    uint16_t depth = 0;             // number of ancestors
    Node* parent = nullptr;
    Node* firstChild = nullptr;
    Node* lastChild = nullptr;
    Node* prev = nullptr;
    Node* next = nullptr;

    explicit Node(NodeType t) : type(t) {}
    virtual ~Node() {}
    bool isElement() const { return type == NodeType::Element; }
    bool isText() const { return type == NodeType::Text; }
    inline Element* asElement();
    inline const Element* asElement() const;
    Element* parentElement() const;
    Document* document() const;
    // Next node in tree order; `root` limits the walk to a subtree.
    Node* nextInOrder(const Node* root = nullptr) const;
    Node* nextSkippingChildren(const Node* root = nullptr) const;
    void appendChild(Node* child);
    void insertBefore(Node* child, Node* before);   // before == nullptr appends
    void remove();                                  // detaches, does not delete
    bool contains(const Node* other) const;
    std::string textContent() const;
};

struct Text : Node {
    std::string data;
    Text() : Node(NodeType::Text) {}
};
struct Comment : Node {
    std::string data;
    Comment() : Node(NodeType::Comment) {}
};
struct Doctype : Node {
    std::string name, publicId, systemId;
    Doctype() : Node(NodeType::Doctype) {}
};

struct Attr {
    Atom name;
    std::string value;
};

// Dynamic state used by selectors.
enum ElementState : uint16_t {
    ES_HOVER = 1, ES_ACTIVE = 2, ES_FOCUS = 4, ES_VISITED = 8, ES_CHECKED = 16,
    ES_FOCUS_VISIBLE = 32, ES_PLACEHOLDER = 64, ES_FOCUS_WITHIN = 128,
};

// Whatever the style, layout and form code attach to an element.
struct ElementExtra {
    virtual ~ElementExtra() {}
};

struct Element : Node {
    // Names and attribute tokens belong to this document even before insertion.
    Document* owner = nullptr;
    Tag tag = T_NONE;
    Namespace ns = NS_HTML;
    uint16_t state = 0;
    bool selfClosed = false;        // foreign elements written as <x/>
    Atom name = nullptr;
    Atom id = nullptr;
    std::vector<Atom> classes;
    std::vector<Attr> attrs;
    std::unique_ptr<ElementExtra> extra;

    Element() : Node(NodeType::Element) {}
    bool is(Tag t) const { return tag == t && ns == NS_HTML; }
    const std::string* attr(sv attrName) const;     // nullptr when absent
    sv attrValue(sv attrName) const;                // "" when absent
    bool hasAttr(sv attrName) const { return attr(attrName) != nullptr; }
    void setAttr(sv attrName, sv value);
    void removeAttr(sv attrName);
    Element* firstChildElement() const;
    Element* nextElement() const;
    Element* prevElement() const;
    Element* findChild(Tag t) const;
    Element* closest(Tag t);                        // this or the nearest ancestor
};

inline Element* Node::asElement() { return isElement() ? static_cast<Element*>(this) : nullptr; }
inline const Element* Node::asElement() const {
    return isElement() ? static_cast<const Element*>(this) : nullptr;
}

enum class QuirksMode : uint8_t { No, Limited, Quirks };

struct Document : Node {
    AtomTable atoms;
    QuirksMode quirks = QuirksMode::No;
    size_t nodeCount = 0;

    Document() : Node(NodeType::Document) {}
    ~Document() override;
    Element* createElement(sv lowerName, Namespace ns = NS_HTML);
    Text* createText(sv data);
    Element* documentElement() const;
    Element* body() const;
    Element* head() const;
    Element* getElementById(sv id) const;
    void clear();                   // deletes every node
};

// Deletes a detached subtree without recursion.
void destroyTree(Node* node);

// HTML serialisation in the format of the html5lib tree tests ("| <div>").
std::string dumpTree(const Node* root);
// Markup of a subtree (used to hand inline <svg> to the SVG renderer).
std::string serialize(const Node* node, bool includeSelf);

// Limits that keep hostile documents from exhausting memory or the stack.
constexpr int kMaxTreeDepth = 200;
constexpr size_t kMaxNodes = 3000000;
constexpr size_t kMaxAttributes = 256;

}  // namespace web
