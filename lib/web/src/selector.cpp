// Selector matching, right to left.
#include "css.h"

namespace web {

namespace {

constexpr int kMaxMatchSteps = 200000;

bool isFormControl(const Element* e) {
    return e->ns == NS_HTML && (e->tag == T_button || e->tag == T_input || e->tag == T_select ||
                                e->tag == T_textarea || e->tag == T_optgroup || e->tag == T_option ||
                                e->tag == T_fieldset);
}

bool isDisabled(const Element* e) {
    if (!isFormControl(e)) return false;
    if (e->hasAttr("disabled")) return true;
    // Controls in a disabled fieldset (outside its first legend) and options
    // of a disabled optgroup.
    for (const Node* p = e->parent; p && p->isElement(); p = p->parent) {
        auto* pe = static_cast<const Element*>(p);
        if (pe->is(T_fieldset) && pe->hasAttr("disabled")) {
            const Element* legend = pe->findChild(T_legend);
            if (!legend || !legend->contains(e)) return true;
        }
        if (pe->is(T_optgroup) && e->is(T_option) && pe->hasAttr("disabled")) return true;
    }
    return false;
}

bool isLink(const Element* e) {
    return e->ns == NS_HTML && (e->tag == T_a || e->tag == T_area) && e->hasAttr("href");
}

bool isTextEntry(const Element* e) {
    if (e->is(T_textarea)) return true;
    if (!e->is(T_input)) return false;
    std::string type = lowerAscii(e->attrValue("type"));
    return type.empty() || type == "text" || type == "search" || type == "email" || type == "url" ||
           type == "tel" || type == "password" || type == "number" || type == "date" || type == "time";
}

// Attribute values that compare case-insensitively in HTML documents.
bool legacyCaseInsensitive(const std::string& name) {
    static const char* const kNames[] = {
        "accept", "accept-charset", "align", "alink", "axis", "bgcolor", "charset", "checked",
        "clear", "codetype", "color", "compact", "declare", "defer", "dir", "direction",
        "disabled", "enctype", "face", "frame", "hreflang", "http-equiv", "lang", "language",
        "link", "media", "method", "multiple", "nohref", "noresize", "noshade", "nowrap",
        "readonly", "rel", "rev", "rules", "scope", "scrolling", "selected", "shape", "target",
        "text", "type", "valign", "valuetype", "vlink",
    };
    for (const char* n : kNames)
        if (name == n) return true;
    return false;
}

bool matchAttribute(const SimpleSelector& s, const Element* e) {
    const std::string* value = e->attr(*s.name);
    if (!value) return false;
    if (!s.attrOp) return true;
    bool fold = s.attrIgnoreCase || (e->ns == NS_HTML && legacyCaseInsensitive(*s.name));
    std::string a = fold ? lowerAscii(*value) : *value;
    std::string b = fold ? lowerAscii(s.value) : s.value;
    switch (s.attrOp) {
    case '=': return a == b;
    case '~':
        if (b.empty()) return false;
        for (sv word : splitSpace(a))
            if (word == b) return true;
        return false;
    case '|': return a == b || (a.size() > b.size() && a.compare(0, b.size(), b) == 0 && a[b.size()] == '-');
    case '^': return !b.empty() && a.compare(0, b.size(), b) == 0;
    case '$': return !b.empty() && a.size() >= b.size() && a.compare(a.size() - b.size(), b.size(), b) == 0;
    case '*': return !b.empty() && a.find(b) != std::string::npos;
    }
    return false;
}

bool matchFrom(const Selector& sel, size_t index, const Element* e, const MatchContext& ctx);

bool matchAny(const std::vector<Selector>& list, const Element* e, const MatchContext& ctx) {
    for (const Selector& s : list)
        if (!s.compounds.empty() && matchFrom(s, 0, e, ctx)) return true;
    return false;
}

// Position among siblings; `ofType` counts only elements with the same name.
int siblingIndex(const Element* e, bool fromEnd, bool ofType, const std::vector<Selector>* of,
                 const MatchContext& ctx) {
    int index = 1;
    for (const Node* n = fromEnd ? e->next : e->prev; n; n = fromEnd ? n->next : n->prev) {
        if (!n->isElement()) continue;
        auto* s = static_cast<const Element*>(n);
        if (ofType && (s->name != e->name || s->ns != e->ns)) continue;
        if (of && !matchAny(*of, s, ctx)) continue;
        index++;
        if (++ctx.steps > kMaxMatchSteps) break;
    }
    return index;
}

bool matchNth(int a, int b, int index) {
    if (a == 0) return index == b;
    int diff = index - b;
    return diff % a == 0 && diff / a >= 0;
}

bool relationHolds(Combinator c, const Element* e, const Element* anchor) {
    switch (c) {
    case Combinator::Child: return e->parent == anchor;
    case Combinator::Descendant: return e != anchor && anchor->contains(e);
    case Combinator::NextSibling: return e->prevElement() == anchor;
    case Combinator::LaterSibling:
        for (const Element* p = e->prevElement(); p; p = p->prevElement())
            if (p == anchor) return true;
        return false;
    default: return true;
    }
}

bool matchHas(const SimpleSelector& s, const Element* e, const MatchContext& ctx) {
    MatchContext inner = ctx;
    inner.scope = e;
    for (const Selector& rel : *s.args) {
        if (rel.compounds.empty()) continue;
        Combinator lead = rel.compounds.back().combinator;
        bool siblings = lead == Combinator::NextSibling || lead == Combinator::LaterSibling;
        // Candidates: the subtree of e, or of its following siblings.
        const Node* root = siblings ? e->parent : e;
        const Node* n = siblings ? e->nextSkippingChildren(root) : e->firstChild;
        for (; n; n = n->nextInOrder(root)) {
            if (++ctx.steps > kMaxMatchSteps) return false;
            if (n->isElement() && matchFrom(rel, 0, static_cast<const Element*>(n), inner)) {
                ctx.dependsOnState |= inner.dependsOnState;
                return true;
            }
        }
    }
    ctx.dependsOnState |= inner.dependsOnState;
    return false;
}

bool matchPseudo(const SimpleSelector& s, const Element* e, const MatchContext& ctx) {
    auto state = [&](uint16_t bit) {
        ctx.dependsOnState |= bit;
        return (e->state & bit) != 0 || (ctx.assumeState & bit) != 0;
    };
    switch (s.pseudo) {
    case Pseudo::Hover: return state(ES_HOVER);
    case Pseudo::Active: return state(ES_ACTIVE);
    case Pseudo::Focus: return state(ES_FOCUS);
    case Pseudo::FocusVisible: return state(ES_FOCUS_VISIBLE);
    case Pseudo::FocusWithin: return state(ES_FOCUS_WITHIN);
    case Pseudo::Checked:
        if (e->is(T_option)) return e->hasAttr("selected");
        return state(ES_CHECKED);
    case Pseudo::PlaceholderShown: return state(ES_PLACEHOLDER);
    case Pseudo::AnyLink: return isLink(e);
    case Pseudo::Link: return isLink(e) && !(ctx.visited && ctx.visited(e, ctx.visitedData));
    case Pseudo::Visited: return isLink(e) && ctx.visited && ctx.visited(e, ctx.visitedData);
    case Pseudo::Root: return e->parent && e->parent->type == NodeType::Document;
    case Pseudo::Empty:
        for (const Node* n = e->firstChild; n; n = n->next)
            if (n->isElement() || (n->isText() && !static_cast<const Text*>(n)->data.empty())) return false;
        return true;
    case Pseudo::FirstChild: return !e->prevElement();
    case Pseudo::LastChild: return !e->nextElement();
    case Pseudo::OnlyChild: return !e->prevElement() && !e->nextElement();
    case Pseudo::FirstOfType: return siblingIndex(e, false, true, nullptr, ctx) == 1;
    case Pseudo::LastOfType: return siblingIndex(e, true, true, nullptr, ctx) == 1;
    case Pseudo::OnlyOfType:
        return siblingIndex(e, false, true, nullptr, ctx) == 1 && siblingIndex(e, true, true, nullptr, ctx) == 1;
    case Pseudo::NthChild: case Pseudo::NthLastChild:
        if (s.args && !matchAny(*s.args, e, ctx)) return false;
        return matchNth(s.a, s.b, siblingIndex(e, s.pseudo == Pseudo::NthLastChild, false, s.args.get(), ctx));
    case Pseudo::NthOfType: case Pseudo::NthLastOfType:
        return matchNth(s.a, s.b, siblingIndex(e, s.pseudo == Pseudo::NthLastOfType, true, nullptr, ctx));
    case Pseudo::Not: return !matchAny(*s.args, e, ctx);
    case Pseudo::Is: case Pseudo::Where: return matchAny(*s.args, e, ctx);
    case Pseudo::Has: return matchHas(s, e, ctx);
    case Pseudo::Disabled: return isDisabled(e);
    case Pseudo::Enabled: return isFormControl(e) && !isDisabled(e);
    case Pseudo::Required:
        return (e->is(T_input) || e->is(T_select) || e->is(T_textarea)) && e->hasAttr("required");
    case Pseudo::Optional:
        return (e->is(T_input) || e->is(T_select) || e->is(T_textarea)) && !e->hasAttr("required");
    case Pseudo::ReadWrite: return isTextEntry(e) && !e->hasAttr("readonly") && !isDisabled(e);
    case Pseudo::ReadOnly: return !(isTextEntry(e) && !e->hasAttr("readonly") && !isDisabled(e));
    case Pseudo::Target: return ctx.target && e == ctx.target;
    case Pseudo::Open: return (e->is(T_details) || e->is(T_dialog)) && e->hasAttr("open");
    case Pseudo::Default:
        return (e->is(T_input) && e->hasAttr("checked")) || (e->is(T_option) && e->hasAttr("selected"));
    case Pseudo::Lang:
        for (const Node* n = e; n && n->isElement(); n = n->parent) {
            const std::string* lang = static_cast<const Element*>(n)->attr("lang");
            if (!lang) continue;
            std::string l = lowerAscii(*lang);
            return l == s.value || (l.size() > s.value.size() && l.compare(0, s.value.size(), s.value) == 0 &&
                                    l[s.value.size()] == '-');
        }
        return false;
    default:
        return false;
    }
}

bool matchCompound(const CompoundSelector& c, const Element* e, const MatchContext& ctx) {
    for (const SimpleSelector& s : c.simples) {
        switch (s.kind) {
        case SimpleSelector::Type:
            if (e->name != s.name && !(e->ns != NS_HTML && equalsIgnoreCase(*e->name, *s.name))) return false;
            break;
        case SimpleSelector::Id:
            if (e->id != s.name) return false;
            break;
        case SimpleSelector::Class: {
            bool found = false;
            for (Atom cls : e->classes) found = found || cls == s.name;
            if (!found) return false;
            break;
        }
        case SimpleSelector::Attribute:
            if (!matchAttribute(s, e)) return false;
            break;
        case SimpleSelector::PseudoClass:
            if (!matchPseudo(s, e, ctx)) return false;
            break;
        case SimpleSelector::Universal:
            break;
        }
    }
    return true;
}

bool matchFrom(const Selector& sel, size_t index, const Element* e, const MatchContext& ctx) {
    if (++ctx.steps > kMaxMatchSteps) return false;
    const CompoundSelector& c = sel.compounds[index];
    if (!matchCompound(c, e, ctx)) return false;
    if (index + 1 == sel.compounds.size())
        return c.combinator == Combinator::None || !ctx.scope || relationHolds(c.combinator, e, ctx.scope);
    switch (c.combinator) {
    case Combinator::Child: {
        const Element* p = e->parentElement();
        return p && matchFrom(sel, index + 1, p, ctx);
    }
    case Combinator::Descendant:
        for (const Element* p = e->parentElement(); p; p = p->parentElement())
            if (matchFrom(sel, index + 1, p, ctx)) return true;
        return false;
    case Combinator::NextSibling: {
        const Element* p = e->prevElement();
        return p && matchFrom(sel, index + 1, p, ctx);
    }
    case Combinator::LaterSibling:
        for (const Element* p = e->prevElement(); p; p = p->prevElement())
            if (matchFrom(sel, index + 1, p, ctx)) return true;
        return false;
    default:
        return false;
    }
}

}  // namespace

bool matchesSelector(const Selector& sel, const Element* e, const MatchContext& ctx) {
    return !sel.compounds.empty() && matchFrom(sel, 0, e, ctx);
}

}  // namespace web
