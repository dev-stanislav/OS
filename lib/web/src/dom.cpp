#include "dom.h"

#include <algorithm>

namespace web {

static const char* const kTagNames[] = {
    "",
#define X(name) #name,
    WEB_TAGS(X)
#undef X
};

Tag tagFromName(sv name) {
    int lo = 1, hi = T_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int cmp = name.compare(kTagNames[mid]);
        if (cmp == 0) return Tag(mid);
        if (cmp < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return T_NONE;
}
const char* tagName(Tag tag) { return tag < T_COUNT ? kTagNames[tag] : ""; }

Atom AtomTable::get(sv text) {
    std::string key(text);
    auto it = map_.find(key);
    if (it != map_.end()) return it->second.get();
    auto stored = std::make_unique<std::string>(key);
    Atom atom = stored.get();
    map_.emplace(std::move(key), std::move(stored));
    return atom;
}
Atom AtomTable::find(sv text) const {
    auto it = map_.find(std::string(text));
    return it == map_.end() ? nullptr : it->second.get();
}

Element* Node::parentElement() const { return parent ? parent->asElement() : nullptr; }

Document* Node::document() const {
    const Node* n = this;
    while (n->parent) n = n->parent;
    return n->type == NodeType::Document ? static_cast<Document*>(const_cast<Node*>(n)) : nullptr;
}

Node* Node::nextSkippingChildren(const Node* root) const {
    for (const Node* n = this; n && n != root; n = n->parent)
        if (n->next) return n->next;
    return nullptr;
}
Node* Node::nextInOrder(const Node* root) const {
    return firstChild ? firstChild : nextSkippingChildren(root);
}

void Node::appendChild(Node* child) { insertBefore(child, nullptr); }

void Node::insertBefore(Node* child, Node* before) {
    child->remove();
    child->parent = this;
    child->next = before;
    child->prev = before ? before->prev : lastChild;
    if (child->prev) child->prev->next = child;
    else firstChild = child;
    if (before) before->prev = child;
    else lastChild = child;
    // Depths of a moved subtree are refreshed lazily: only the parser moves
    // subtrees, and it only needs the depth of the insertion parent.
    child->depth = uint16_t(std::min<int>(depth + 1, 65535));
}

void Node::remove() {
    if (!parent) return;
    if (prev) prev->next = next;
    else parent->firstChild = next;
    if (next) next->prev = prev;
    else parent->lastChild = prev;
    parent = prev = next = nullptr;
}

bool Node::contains(const Node* other) const {
    for (; other; other = other->parent)
        if (other == this) return true;
    return false;
}

std::string Node::textContent() const {
    if (isText()) return static_cast<const Text*>(this)->data;
    std::string out;
    for (const Node* n = firstChild; n; n = n->nextInOrder(this))
        if (n->isText()) out += static_cast<const Text*>(n)->data;
    return out;
}

const std::string* Element::attr(sv attrName) const {
    for (const Attr& a : attrs)
        if (*a.name == attrName) return &a.value;
    return nullptr;
}
sv Element::attrValue(sv attrName) const {
    const std::string* v = attr(attrName);
    return v ? sv(*v) : sv();
}

void Element::setAttr(sv attrName, sv value) {
    Document* doc = owner ? owner : document();
    auto update = [&] {
        if (attrName == "id" && doc) id = value.empty() ? nullptr : doc->atoms.get(value);
        if (attrName == "class" && doc) {
            classes.clear();
            for (sv c : splitSpace(value)) classes.push_back(doc->atoms.get(c));
        }
    };
    for (Attr& a : attrs)
        if (*a.name == attrName) {
            a.value = std::string(value);
            update();
            return;
        }
    if (!doc || attrs.size() >= kMaxAttributes) return;
    attrs.push_back({doc->atoms.get(attrName), std::string(value)});
    update();
}

void Element::removeAttr(sv attrName) {
    for (size_t i = 0; i < attrs.size(); i++)
        if (*attrs[i].name == attrName) {
            attrs.erase(attrs.begin() + i);
            if (attrName == "id") id = nullptr;
            if (attrName == "class") classes.clear();
            return;
        }
}

Element* Element::firstChildElement() const {
    for (Node* n = firstChild; n; n = n->next)
        if (n->isElement()) return static_cast<Element*>(n);
    return nullptr;
}
Element* Element::nextElement() const {
    for (Node* n = next; n; n = n->next)
        if (n->isElement()) return static_cast<Element*>(n);
    return nullptr;
}
Element* Element::prevElement() const {
    for (Node* n = prev; n; n = n->prev)
        if (n->isElement()) return static_cast<Element*>(n);
    return nullptr;
}
Element* Element::findChild(Tag t) const {
    for (Element* e = firstChildElement(); e; e = e->nextElement())
        if (e->is(t)) return e;
    return nullptr;
}
Element* Element::closest(Tag t) {
    for (Node* n = this; n; n = n->parent)
        if (n->isElement() && static_cast<Element*>(n)->is(t)) return static_cast<Element*>(n);
    return nullptr;
}

void destroyTree(Node* node) {
    if (!node) return;
    node->remove();
    // Post-order without recursion: delete leaves until the root is one.
    Node* n = node;
    for (;;) {
        while (n->firstChild) n = n->firstChild;
        Node* parent = n == node ? nullptr : n->parent;
        if (parent) {
            parent->firstChild = n->next;
            if (n->next) n->next->prev = nullptr;
            else parent->lastChild = nullptr;
        }
        delete n;
        if (!parent) break;
        n = parent;
    }
}

Document::~Document() { clear(); }

void Document::clear() {
    while (firstChild) destroyTree(firstChild);
    nodeCount = 0;
}

Element* Document::createElement(sv lowerName, Namespace ns) {
    Element* e = new Element;
    e->owner = this;
    e->name = atoms.get(lowerName);
    e->ns = ns;
    e->tag = tagFromName(lowerName);
    nodeCount++;
    return e;
}
Text* Document::createText(sv data) {
    Text* t = new Text;
    t->data = std::string(data);
    nodeCount++;
    return t;
}
Element* Document::documentElement() const {
    for (Node* n = firstChild; n; n = n->next)
        if (n->isElement()) return static_cast<Element*>(n);
    return nullptr;
}
Element* Document::body() const {
    Element* html = documentElement();
    if (!html) return nullptr;
    for (Element* e = html->firstChildElement(); e; e = e->nextElement())
        if (e->is(T_body) || e->is(T_frameset)) return e;
    return nullptr;
}
Element* Document::head() const {
    Element* html = documentElement();
    return html ? html->findChild(T_head) : nullptr;
}
Element* Document::getElementById(sv idText) const {
    Atom atom = atoms.find(idText);
    if (!atom) return nullptr;
    for (Node* n = firstChild; n; n = n->nextInOrder())
        if (n->isElement() && static_cast<Element*>(n)->id == atom) return static_cast<Element*>(n);
    return nullptr;
}

static bool isVoidName(const Element* e) {
    switch (e->ns == NS_HTML ? e->tag : T_NONE) {
    case T_area: case T_base: case T_basefont: case T_bgsound: case T_br: case T_col:
    case T_embed: case T_frame: case T_hr: case T_img: case T_input: case T_keygen:
    case T_link: case T_meta: case T_param: case T_source: case T_track: case T_wbr:
        return true;
    default:
        return false;
    }
}

std::string dumpTree(const Node* root) {
    std::string out;
    for (const Node* n = root->firstChild; n; n = n->nextInOrder(root)) {
        int indent = 0;
        for (const Node* p = n->parent; p && p != root; p = p->parent) indent++;
        out += "| ";
        out.append(size_t(indent) * 2, ' ');
        switch (n->type) {
        case NodeType::Element: {
            auto* e = static_cast<const Element*>(n);
            out += "<";
            if (e->ns == NS_SVG) out += "svg ";
            if (e->ns == NS_MATH) out += "math ";
            out += *e->name + ">\n";
            std::vector<const Attr*> sorted;
            for (const Attr& a : e->attrs) sorted.push_back(&a);
            std::sort(sorted.begin(), sorted.end(),
                      [](const Attr* a, const Attr* b) { return *a->name < *b->name; });
            for (const Attr* a : sorted) {
                out += "| ";
                out.append(size_t(indent + 1) * 2, ' ');
                out += *a->name + "=\"" + a->value + "\"\n";
            }
            break;
        }
        case NodeType::Text:
            out += "\"" + static_cast<const Text*>(n)->data + "\"\n";
            break;
        case NodeType::Comment:
            out += "<!-- " + static_cast<const Comment*>(n)->data + " -->\n";
            break;
        case NodeType::Doctype: {
            auto* d = static_cast<const Doctype*>(n);
            out += "<!DOCTYPE " + d->name;
            if (!d->publicId.empty() || !d->systemId.empty())
                out += " \"" + d->publicId + "\" \"" + d->systemId + "\"";
            out += ">\n";
            break;
        }
        default:
            break;
        }
    }
    return out;
}

static void escapeInto(std::string& out, sv text, bool attribute) {
    for (char c : text) {
        if (c == '&') out += "&amp;";
        else if (c == '<' && !attribute) out += "&lt;";
        else if (c == '>' && !attribute) out += "&gt;";
        else if (c == '"' && attribute) out += "&quot;";
        else out += c;
    }
}

std::string serialize(const Node* root, bool includeSelf) {
    std::string out;
    // Explicit stack of (node, closing) so depth never touches the C stack.
    std::vector<std::pair<const Node*, bool>> stack;
    if (includeSelf) stack.push_back({root, false});
    else
        for (const Node* c = root->lastChild; c; c = c->prev) stack.push_back({c, false});
    while (!stack.empty()) {
        auto [n, closing] = stack.back();
        stack.pop_back();
        if (n->isText()) {
            auto* parent = n->parentElement();
            bool raw = parent && (parent->is(T_script) || parent->is(T_style));
            if (raw) out += static_cast<const Text*>(n)->data;
            else escapeInto(out, static_cast<const Text*>(n)->data, false);
            continue;
        }
        if (!n->isElement()) continue;
        auto* e = static_cast<const Element*>(n);
        if (closing) {
            out += "</" + *e->name + ">";
            continue;
        }
        out += "<" + *e->name;
        for (const Attr& a : e->attrs) {
            out += " " + *a.name + "=\"";
            escapeInto(out, a.value, true);
            out += "\"";
        }
        out += ">";
        if (isVoidName(e)) continue;
        stack.push_back({n, true});
        for (const Node* c = n->lastChild; c; c = c->prev) stack.push_back({c, false});
    }
    return out;
}

}  // namespace web
