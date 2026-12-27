// CSS tokenizer and the rule, selector and media query parsers.
#include <cmath>

#include "style.h"

namespace web {

// --- Tokenizer ----------------------------------------------------------------
namespace {

inline bool nameStart(unsigned char c) { return isAlpha(char(c)) || c == '_' || c >= 0x80; }
inline bool nameChar(unsigned char c) { return nameStart(c) || isDigit(char(c)) || c == '-'; }

struct Lexer {
    sv s;
    size_t i = 0;
    std::vector<CssToken>* out;

    char at(size_t k) const { return i + k < s.size() ? s[i + k] : '\0'; }
    bool validEscape(size_t k) const { return at(k) == '\\' && at(k + 1) != '\n'; }
    bool startsIdent(size_t k) const {
        char c = at(k);
        if (c == '-') return nameStart(static_cast<unsigned char>(at(k + 1))) || at(k + 1) == '-' || validEscape(k + 1);
        return nameStart(static_cast<unsigned char>(c)) || validEscape(k);
    }
    bool startsNumber() const {
        char c = at(0);
        if (c == '+' || c == '-') return isDigit(at(1)) || (at(1) == '.' && isDigit(at(2)));
        if (c == '.') return isDigit(at(1));
        return isDigit(c);
    }
    void escape(std::string& to) {      // at the backslash
        i++;
        if (i >= s.size()) {
            appendUtf8(to, 0xFFFD);
            return;
        }
        if (isHex(s[i])) {
            uint32_t v = 0;
            int n = 0;
            for (; n < 6 && i < s.size() && isHex(s[i]); n++, i++) v = v * 16 + uint32_t(hexValue(s[i]));
            if (i < s.size() && isSpace(s[i])) i++;
            appendUtf8(to, v == 0 ? 0xFFFD : v);
            return;
        }
        to += s[i++];
    }
    std::string name() {
        std::string r;
        while (i < s.size()) {
            unsigned char c = static_cast<unsigned char>(s[i]);
            if (nameChar(c)) r += s[i++];
            else if (validEscape(0)) escape(r);
            else break;
        }
        return r;
    }
    void string(char quote) {
        CssToken t;
        t.type = CssToken::String;
        i++;
        while (i < s.size()) {
            char c = s[i];
            if (c == quote) {
                i++;
                break;
            }
            if (c == '\n') {
                t.type = CssToken::BadString;
                break;
            }
            if (c == '\\') {
                if (i + 1 >= s.size()) { i++; break; }
                if (s[i + 1] == '\n') { i += 2; continue; }
                escape(t.text);
                continue;
            }
            t.text += c;
            i++;
        }
        out->push_back(std::move(t));
    }
    void number() {
        CssToken t;
        double v = 0;
        size_t used = parseNumber(s.substr(i), &v);
        t.hasSign = s[i] == '+' || s[i] == '-';
        sv digits = s.substr(i, used);
        t.isInteger = digits.find('.') == sv::npos && digits.find('e') == sv::npos &&
                      digits.find('E') == sv::npos;
        t.number = v;
        i += used;
        if (startsIdent(0)) {
            t.type = CssToken::Dimension;
            t.text = lowerAscii(name());
        } else if (at(0) == '%') {
            t.type = CssToken::Percentage;
            i++;
        } else {
            t.type = CssToken::Number;
        }
        out->push_back(std::move(t));
    }
    void identLike() {
        CssToken t;
        t.text = name();
        if (at(0) != '(') {
            t.type = CssToken::Ident;
            out->push_back(std::move(t));
            return;
        }
        i++;
        if (equalsIgnoreCase(t.text, "url")) {
            size_t k = i;
            while (k < s.size() && isSpace(s[k])) k++;
            if (k >= s.size() || (s[k] != '"' && s[k] != '\'')) {
                // unquoted url
                i = k;
                t.type = CssToken::Url;
                t.text.clear();
                while (i < s.size()) {
                    char c = s[i];
                    if (c == ')') { i++; break; }
                    if (isSpace(c)) {
                        while (i < s.size() && isSpace(s[i])) i++;
                        if (i < s.size() && s[i] == ')') { i++; break; }
                        if (i >= s.size()) break;
                        t.type = CssToken::BadUrl;
                    } else if (c == '"' || c == '\'' || c == '(') {
                        t.type = CssToken::BadUrl;
                        i++;
                    } else if (c == '\\') {
                        if (validEscape(0)) escape(t.text);
                        else { t.type = CssToken::BadUrl; i++; }
                    } else {
                        t.text += c;
                        i++;
                    }
                    if (t.type == CssToken::BadUrl) {
                        while (i < s.size() && s[i] != ')') i += (s[i] == '\\' && i + 1 < s.size()) ? 2 : 1;
                        if (i < s.size()) i++;
                        break;
                    }
                }
                out->push_back(std::move(t));
                return;
            }
        }
        t.type = CssToken::Function;
        out->push_back(std::move(t));
    }
    void simple(CssToken::Type type) {
        CssToken t;
        t.type = type;
        out->push_back(std::move(t));
        i++;
    }
    void delim(char c) {
        CssToken t;
        t.type = CssToken::Delim;
        t.delim = c;
        out->push_back(std::move(t));
        i++;
    }
    void run() {
        while (i < s.size() && out->size() < kMaxCssTokens) {
            char c = s[i];
            if (c == '/' && at(1) == '*') {
                size_t end = s.find("*/", i + 2);
                i = end == sv::npos ? s.size() : end + 2;
                continue;
            }
            if (isSpace(c)) {
                while (i < s.size() && isSpace(s[i])) i++;
                CssToken t;
                t.type = CssToken::Whitespace;
                out->push_back(std::move(t));
                continue;
            }
            switch (c) {
            case '"': case '\'': string(c); break;
            case '#':
                if (nameChar(static_cast<unsigned char>(at(1))) || validEscape(1)) {
                    CssToken t;
                    t.type = CssToken::Hash;
                    i++;
                    t.isId = startsIdent(0);
                    t.text = name();
                    out->push_back(std::move(t));
                } else {
                    delim(c);
                }
                break;
            case '(': simple(CssToken::LParen); break;
            case ')': simple(CssToken::RParen); break;
            case '[': simple(CssToken::LBracket); break;
            case ']': simple(CssToken::RBracket); break;
            case '{': simple(CssToken::LBrace); break;
            case '}': simple(CssToken::RBrace); break;
            case ',': simple(CssToken::Comma); break;
            case ':': simple(CssToken::Colon); break;
            case ';': simple(CssToken::Semicolon); break;
            case '+': case '.':
                if (startsNumber()) number();
                else delim(c);
                break;
            case '-':
                if (startsNumber()) number();
                else if (at(1) == '-' && at(2) == '>') {
                    simple(CssToken::CDC);
                    i += 2;
                } else if (startsIdent(0)) identLike();
                else delim(c);
                break;
            case '<':
                if (at(1) == '!' && at(2) == '-' && at(3) == '-') {
                    simple(CssToken::CDO);
                    i += 3;
                } else {
                    delim(c);
                }
                break;
            case '@':
                if (startsIdent(1)) {
                    CssToken t;
                    t.type = CssToken::AtKeyword;
                    i++;
                    t.text = name();
                    out->push_back(std::move(t));
                } else {
                    delim(c);
                }
                break;
            case '\\':
                if (validEscape(0)) identLike();
                else delim(c);
                break;
            default:
                if (isDigit(c)) number();
                else if (nameStart(static_cast<unsigned char>(c))) identLike();
                else delim(c);
            }
        }
    }
};

}  // namespace

std::vector<CssToken> tokenizeCss(sv text) {
    std::vector<CssToken> tokens;
    tokens.reserve(text.size() / 4 + 8);
    Lexer lexer{text, 0, &tokens};
    lexer.run();
    return tokens;
}

std::string serializeTokens(const CssToken* begin, const CssToken* end) {
    std::string out;
    for (const CssToken* t = begin; t < end; t++) {
        switch (t->type) {
        case CssToken::Ident: out += t->text; break;
        case CssToken::Function: out += t->text + "("; break;
        case CssToken::AtKeyword: out += "@" + t->text; break;
        case CssToken::Hash: out += "#" + t->text; break;
        case CssToken::String: case CssToken::BadString:
            out += '"';
            for (char c : t->text) {
                if (c == '"' || c == '\\') out += '\\';
                out += c;
            }
            out += '"';
            break;
        case CssToken::Url: case CssToken::BadUrl: out += "url(" + t->text + ")"; break;
        case CssToken::Delim: out += t->delim; break;
        case CssToken::Number: out += formatNumber(t->number); break;
        case CssToken::Percentage: out += formatNumber(t->number) + "%"; break;
        case CssToken::Dimension: out += formatNumber(t->number) + t->text; break;
        case CssToken::Whitespace: out += ' '; break;
        case CssToken::CDO: out += "<!--"; break;
        case CssToken::CDC: out += "-->"; break;
        case CssToken::Colon: out += ':'; break;
        case CssToken::Semicolon: out += ';'; break;
        case CssToken::Comma: out += ','; break;
        case CssToken::LBracket: out += '['; break;
        case CssToken::RBracket: out += ']'; break;
        case CssToken::LParen: out += '('; break;
        case CssToken::RParen: out += ')'; break;
        case CssToken::LBrace: out += '{'; break;
        case CssToken::RBrace: out += '}'; break;
        case CssToken::Eof: break;
        }
    }
    return out;
}

const CssToken* matchingClose(const CssToken* open, const CssToken* end) {
    int depth = 0;
    for (const CssToken* t = open; t < end; t++) {
        switch (t->type) {
        case CssToken::Function: case CssToken::LParen: case CssToken::LBracket: case CssToken::LBrace:
            depth++;
            break;
        case CssToken::RParen: case CssToken::RBracket: case CssToken::RBrace:
            if (--depth <= 0) return t;
            break;
        default:
            break;
        }
    }
    return end;
}

namespace {

const CssToken* skipSpace(const CssToken* t, const CssToken* end) {
    while (t < end && t->type == CssToken::Whitespace) t++;
    return t;
}
const CssToken* trimEnd(const CssToken* begin, const CssToken* end) {
    while (end > begin && end[-1].type == CssToken::Whitespace) end--;
    return end;
}

// --- Selectors -----------------------------------------------------------------

struct PseudoName {
    const char* name;
    Pseudo pseudo;
};
const PseudoName kPseudoClasses[] = {
    {"hover", Pseudo::Hover}, {"active", Pseudo::Active}, {"focus", Pseudo::Focus},
    {"focus-visible", Pseudo::FocusVisible}, {"focus-within", Pseudo::FocusWithin},
    {"link", Pseudo::Link}, {"visited", Pseudo::Visited}, {"any-link", Pseudo::AnyLink},
    {"first-child", Pseudo::FirstChild}, {"last-child", Pseudo::LastChild},
    {"only-child", Pseudo::OnlyChild}, {"first-of-type", Pseudo::FirstOfType},
    {"last-of-type", Pseudo::LastOfType}, {"only-of-type", Pseudo::OnlyOfType},
    {"root", Pseudo::Root}, {"empty", Pseudo::Empty}, {"checked", Pseudo::Checked},
    {"disabled", Pseudo::Disabled}, {"enabled", Pseudo::Enabled}, {"required", Pseudo::Required},
    {"optional", Pseudo::Optional}, {"read-only", Pseudo::ReadOnly},
    {"read-write", Pseudo::ReadWrite}, {"target", Pseudo::Target},
    {"placeholder-shown", Pseudo::PlaceholderShown}, {"open", Pseudo::Open},
    {"default", Pseudo::Default}, {"indeterminate", Pseudo::Indeterminate},
    {"scope", Pseudo::Root},
    // Valid selectors that never match in a static, script-less page.
    {"invalid", Pseudo::Never}, {"user-invalid", Pseudo::Never}, {"out-of-range", Pseudo::Never},
    {"fullscreen", Pseudo::Never}, {"modal", Pseudo::Never}, {"playing", Pseudo::Never},
    {"paused", Pseudo::Never}, {"autofill", Pseudo::Never}, {"defined", Pseudo::Never},
    {"popover-open", Pseudo::Never}, {"picture-in-picture", Pseudo::Never},
    {"target-within", Pseudo::Never}, {"user-valid", Pseudo::Never},
};
const PseudoName kPseudoFunctions[] = {
    {"nth-child", Pseudo::NthChild}, {"nth-last-child", Pseudo::NthLastChild},
    {"nth-of-type", Pseudo::NthOfType}, {"nth-last-of-type", Pseudo::NthLastOfType},
    {"not", Pseudo::Not}, {"is", Pseudo::Is}, {"where", Pseudo::Where}, {"has", Pseudo::Has},
    {"matches", Pseudo::Is}, {"-webkit-any", Pseudo::Is}, {"-moz-any", Pseudo::Is},
    {"lang", Pseudo::Lang},
};

// an+b from text without white space; false when malformed.
bool parseNth(std::string text, int* a, int* b) {
    text = lowerAscii(text);
    if (text == "odd") { *a = 2; *b = 1; return true; }
    if (text == "even") { *a = 2; *b = 0; return true; }
    size_t n = text.find('n');
    auto integer = [](sv t, int* out) {
        if (t.empty()) return false;
        size_t i = t[0] == '+' || t[0] == '-' ? 1 : 0;
        if (i >= t.size() || t.size() > 9) return false;
        for (size_t k = i; k < t.size(); k++)
            if (!isDigit(t[k])) return false;
        *out = atoi(std::string(t).c_str());
        return true;
    };
    if (n == std::string::npos) {
        *a = 0;
        return integer(text, b);
    }
    sv left = sv(text).substr(0, n), right = sv(text).substr(n + 1);
    if (left.empty() || left == "+") *a = 1;
    else if (left == "-") *a = -1;
    else if (!integer(left, a)) return false;
    *b = 0;
    if (right.empty()) return true;
    if (right[0] != '+' && right[0] != '-') return false;
    return integer(right, b);
}

uint32_t maxSpecificity(const std::vector<Selector>& list) {
    uint32_t best = 0;
    for (const Selector& s : list) best = std::max(best, s.specificity);
    return best;
}

struct SelectorParser {
    AtomTable& atoms;
    int depth;

    // Parses one compound at *t; false when there is none or it is invalid.
    bool compound(const CssToken*& t, const CssToken* end, CompoundSelector* out,
                  PseudoElement* pseudoElement, uint32_t* specificity) {
        const CssToken* start = t;
        // optional namespace prefix: ns|name, *|name, |name
        auto skipNamespace = [&] {
            if (t + 1 < end && (t->type == CssToken::Ident || t->isDelim('*')) && t[1].isDelim('|') &&
                t + 2 < end && (t[2].type == CssToken::Ident || t[2].isDelim('*')))
                t += 2;
            else if (t < end && t->isDelim('|') && t + 1 < end &&
                     (t[1].type == CssToken::Ident || t[1].isDelim('*')))
                t += 1;
        };
        skipNamespace();
        if (t < end && t->type == CssToken::Ident) {
            SimpleSelector s;
            s.kind = SimpleSelector::Type;
            s.name = atoms.get(lowerAscii(t->text));
            out->simples.push_back(std::move(s));
            *specificity += 1;
            t++;
        } else if (t < end && t->isDelim('*')) {
            t++;
        }
        while (t < end) {
            if (*pseudoElement != PseudoElement::None) {
                // Only user-action pseudo-classes may follow a pseudo-element;
                // they are not supported there.
                if (t->type == CssToken::Colon) return false;
                break;
            }
            if (t->type == CssToken::Hash) {
                if (!t->isId) return false;
                SimpleSelector s;
                s.kind = SimpleSelector::Id;
                s.name = atoms.get(t->text);
                out->simples.push_back(std::move(s));
                *specificity += 1 << 16;
                t++;
            } else if (t->isDelim('.') && t + 1 < end && t[1].type == CssToken::Ident) {
                SimpleSelector s;
                s.kind = SimpleSelector::Class;
                s.name = atoms.get(t[1].text);
                out->simples.push_back(std::move(s));
                *specificity += 1 << 8;
                t += 2;
            } else if (t->type == CssToken::LBracket) {
                const CssToken* close = matchingClose(t, end);
                if (close == end) return false;
                if (!attribute(t + 1, close, out)) return false;
                *specificity += 1 << 8;
                t = close + 1;
            } else if (t->type == CssToken::Colon) {
                if (!pseudo(t, end, out, pseudoElement, specificity)) return false;
            } else {
                break;
            }
        }
        return t != start;
    }

    bool attribute(const CssToken* t, const CssToken* end, CompoundSelector* out) {
        t = skipSpace(t, end);
        if (t + 1 < end && (t->type == CssToken::Ident || t->isDelim('*')) && t[1].isDelim('|') &&
            t + 2 < end && t[2].type == CssToken::Ident)
            t += 2;
        if (t >= end || t->type != CssToken::Ident) return false;
        SimpleSelector s;
        s.kind = SimpleSelector::Attribute;
        s.name = atoms.get(lowerAscii(t->text));
        t = skipSpace(t + 1, end);
        if (t < end) {
            if (t->isDelim('=')) {
                s.attrOp = '=';
                t++;
            } else if (t->type == CssToken::Delim && t + 1 < end && t[1].isDelim('=') &&
                       strchr("~|^$*", t->delim)) {
                s.attrOp = t->delim;
                t += 2;
            } else {
                return false;
            }
            t = skipSpace(t, end);
            if (t >= end || (t->type != CssToken::Ident && t->type != CssToken::String)) return false;
            s.value = t->text;
            t = skipSpace(t + 1, end);
            if (t < end && t->type == CssToken::Ident) {
                if (t->isIdent("i")) s.attrIgnoreCase = true;
                else if (!t->isIdent("s")) return false;
                t = skipSpace(t + 1, end);
            }
            if (t != end) return false;
        }
        out->simples.push_back(std::move(s));
        return true;
    }

    bool pseudo(const CssToken*& t, const CssToken* end, CompoundSelector* out,
                PseudoElement* pseudoElement, uint32_t* specificity) {
        t++;
        bool element = false;
        if (t < end && t->type == CssToken::Colon) {
            element = true;
            t++;
        }
        if (t >= end) return false;
        std::string name = lowerAscii(t->text);
        if (t->type == CssToken::Ident) {
            t++;
            // CSS 2 pseudo-elements may be written with one colon.
            if (name == "before" || name == "after" || name == "first-line" || name == "first-letter")
                element = true;
            if (element) {
                if (name == "before") *pseudoElement = PseudoElement::Before;
                else if (name == "after") *pseudoElement = PseudoElement::After;
                else if (name == "marker") *pseudoElement = PseudoElement::Marker;
                else if (name == "placeholder") *pseudoElement = PseudoElement::Placeholder;
                else if (name == "selection") *pseudoElement = PseudoElement::Selection;
                else if (name == "first-line" || name == "first-letter" || name == "backdrop" ||
                         name == "file-selector-button")
                    *pseudoElement = PseudoElement::Unsupported;
                else return false;
                *specificity += 1;
                return true;
            }
            for (const PseudoName& p : kPseudoClasses)
                if (name == p.name) {
                    SimpleSelector s;
                    s.kind = SimpleSelector::PseudoClass;
                    s.pseudo = p.pseudo;
                    out->simples.push_back(std::move(s));
                    *specificity += 1 << 8;
                    return true;
                }
            return false;
        }
        if (t->type != CssToken::Function || element) return false;
        const CssToken* close = matchingClose(t, end);
        if (close == end) return false;
        const CssToken* argBegin = skipSpace(t + 1, close);
        const CssToken* argEnd = trimEnd(argBegin, close);
        t = close + 1;
        Pseudo kind = Pseudo::None;
        for (const PseudoName& p : kPseudoFunctions)
            if (name == p.name) kind = p.pseudo;
        if (kind == Pseudo::None || depth >= 8) return false;
        SimpleSelector s;
        s.kind = SimpleSelector::PseudoClass;
        s.pseudo = kind;
        switch (kind) {
        case Pseudo::NthChild: case Pseudo::NthLastChild: case Pseudo::NthOfType:
        case Pseudo::NthLastOfType: {
            const CssToken* of = argBegin;
            while (of < argEnd && !(of->isIdent("of") && of > argBegin && of[-1].type == CssToken::Whitespace))
                of++;
            std::string text;
            for (const CssToken* k = argBegin; k < of; k++) {
                if (k->type == CssToken::Whitespace) continue;
                if (k->type == CssToken::Number || k->type == CssToken::Dimension) {
                    if (!k->isInteger) return false;
                    if (k->hasSign && k->number >= 0) text += '+';
                    text += std::to_string(int(k->number));
                    if (k->type == CssToken::Dimension) text += k->text;
                } else if (k->type == CssToken::Ident) {
                    text += k->text;
                } else if (k->type == CssToken::Delim && (k->delim == '+' || k->delim == '-')) {
                    text += k->delim;
                } else {
                    return false;
                }
            }
            if (!parseNth(text, &s.a, &s.b)) return false;
            *specificity += 1 << 8;
            if (of < argEnd) {
                if (kind != Pseudo::NthChild && kind != Pseudo::NthLastChild) return false;
                s.args = std::make_shared<std::vector<Selector>>();
                if (!parseSelectorList(of + 1, argEnd, atoms, s.args.get(), false, depth + 1)) return false;
                *specificity += maxSpecificity(*s.args);
            }
            break;
        }
        case Pseudo::Lang:
            if (argBegin >= argEnd) return false;
            s.value = lowerAscii(argBegin->text);
            *specificity += 1 << 8;
            break;
        default: {      // :not, :is, :where, :has
            s.args = std::make_shared<std::vector<Selector>>();
            bool forgiving = kind == Pseudo::Is || kind == Pseudo::Where;
            if (kind == Pseudo::Has) {
                // Relative selectors: a leading combinator is kept on the
                // leftmost compound of each argument.
                if (!parseRelativeList(argBegin, argEnd, s.args.get())) return false;
            } else if (!parseSelectorList(argBegin, argEnd, atoms, s.args.get(), forgiving, depth + 1)) {
                return false;
            }
            if (s.args->empty() && !forgiving) return false;
            if (kind != Pseudo::Where) *specificity += maxSpecificity(*s.args);
        }
        }
        out->simples.push_back(std::move(s));
        return true;
    }

    static Combinator combinatorOf(const CssToken& t) {
        if (t.isDelim('>')) return Combinator::Child;
        if (t.isDelim('+')) return Combinator::NextSibling;
        if (t.isDelim('~')) return Combinator::LaterSibling;
        return Combinator::None;
    }

    // One complex selector in [t, end).  `leading` is the combinator that
    // relates the first compound to the :has() anchor.
    bool complex(const CssToken* t, const CssToken* end, Selector* out,
                 Combinator leading = Combinator::None) {
        std::vector<CompoundSelector> leftToRight;
        Combinator pending = leading;
        t = skipSpace(t, end);
        end = trimEnd(t, end);
        if (t >= end) return false;
        while (t < end) {
            CompoundSelector c;
            if (out->pseudoElement != PseudoElement::None) return false;   // nothing may follow
            if (!compound(t, end, &c, &out->pseudoElement, &out->specificity)) return false;
            c.combinator = pending;
            leftToRight.push_back(std::move(c));
            if (leftToRight.size() > kMaxSelectorCompounds) return false;
            if (t >= end) break;
            bool space = t->type == CssToken::Whitespace;
            t = skipSpace(t, end);
            if (t >= end) break;
            Combinator explicitOne = combinatorOf(*t);
            if (explicitOne != Combinator::None) {
                pending = explicitOne;
                t = skipSpace(t + 1, end);
                if (t >= end) return false;
            } else if (space) {
                pending = Combinator::Descendant;
            } else {
                return false;
            }
        }
        // Store right to left; each compound keeps the combinator on its left.
        out->compounds.assign(leftToRight.rbegin(), leftToRight.rend());
        return true;
    }

    bool parseRelativeList(const CssToken* t, const CssToken* end, std::vector<Selector>* out) {
        while (t <= end) {
            const CssToken* comma = t;
            while (comma < end && comma->type != CssToken::Comma) {
                if (comma->type == CssToken::Function || comma->type == CssToken::LParen ||
                    comma->type == CssToken::LBracket)
                    comma = matchingClose(comma, end);
                if (comma < end) comma++;
            }
            const CssToken* b = skipSpace(t, comma);
            Combinator lead = Combinator::Descendant;
            if (b < comma && combinatorOf(*b) != Combinator::None) {
                lead = combinatorOf(*b);
                b++;
            }
            Selector s;
            depth++;
            bool ok = complex(b, comma, &s, lead);
            depth--;
            if (!ok || s.pseudoElement != PseudoElement::None) return false;
            out->push_back(std::move(s));
            if (comma >= end) break;
            t = comma + 1;
        }
        return true;
    }
};

}  // namespace

bool parseSelectorList(const CssToken* t, const CssToken* end, AtomTable& atoms,
                       std::vector<Selector>* out, bool forgiving, int depth) {
    SelectorParser parser{atoms, depth};
    t = skipSpace(t, end);
    end = trimEnd(t, end);
    if (t >= end) return forgiving;
    for (;;) {
        const CssToken* comma = t;
        while (comma < end && comma->type != CssToken::Comma) {
            if (comma->type == CssToken::Function || comma->type == CssToken::LParen ||
                comma->type == CssToken::LBracket)
                comma = matchingClose(comma, end);
            if (comma < end) comma++;
        }
        Selector s;
        if (parser.complex(t, comma, &s)) out->push_back(std::move(s));
        else if (!forgiving) return false;
        if (comma >= end) break;
        t = comma + 1;
    }
    return true;
}

// --- Media queries ---------------------------------------------------------------
namespace {

bool mediaLength(const CssToken& t, float* out) {
    if (t.type == CssToken::Number) {
        *out = float(t.number);
        return t.number == 0;
    }
    if (t.type != CssToken::Dimension) return false;
    double v = t.number;
    const std::string& u = t.text;
    if (u == "px") *out = float(v);
    else if (u == "em" || u == "rem") *out = float(v * 16);
    else if (u == "pt") *out = float(v * 96 / 72);
    else if (u == "cm") *out = float(v * 96 / 2.54);
    else if (u == "mm") *out = float(v * 96 / 25.4);
    else if (u == "in") *out = float(v * 96);
    else if (u == "pc") *out = float(v * 16);
    else return false;
    return true;
}

bool mediaValue(MediaFeature& f, const CssToken* t, const CssToken* end) {
    t = skipSpace(t, end);
    end = trimEnd(t, end);
    if (t >= end) return false;
    switch (f.kind) {
    case MediaFeature::Width: case MediaFeature::Height:
        return end - t == 1 && mediaLength(*t, &f.value);
    case MediaFeature::AspectRatio: {
        if (t->type != CssToken::Number || t->number < 0) return false;
        double num = t->number, den = 1;
        const CssToken* k = skipSpace(t + 1, end);
        if (k < end) {
            if (!k->isDelim('/')) return false;
            k = skipSpace(k + 1, end);
            if (k >= end || k->type != CssToken::Number || k->number <= 0) return false;
            den = k->number;
        }
        f.value = float(num / den);
        return true;
    }
    case MediaFeature::Orientation:
        f.keyword = t->isIdent("landscape") ? 1 : 0;
        return t->isIdent("landscape") || t->isIdent("portrait");
    case MediaFeature::ColorScheme:
        f.keyword = t->isIdent("dark") ? 1 : 0;
        return t->isIdent("dark") || t->isIdent("light");
    case MediaFeature::ReducedMotion:
        f.keyword = t->isIdent("reduce") ? 1 : 0;
        return t->isIdent("reduce") || t->isIdent("no-preference");
    case MediaFeature::Hover:
        f.keyword = t->isIdent("hover") ? 1 : 0;
        return t->isIdent("hover") || t->isIdent("none");
    case MediaFeature::Pointer:
        f.keyword = t->isIdent("fine") ? 1 : t->isIdent("coarse") ? 2 : 0;
        return t->type == CssToken::Ident;
    case MediaFeature::Resolution:
        if (t->type != CssToken::Dimension) return false;
        if (t->text == "dppx" || t->text == "x") f.value = float(t->number);
        else if (t->text == "dpi") f.value = float(t->number / 96);
        else if (t->text == "dpcm") f.value = float(t->number * 2.54 / 96);
        else return false;
        return true;
    case MediaFeature::Color:
        f.value = float(t->number);
        return t->type == CssToken::Number;
    default:
        return false;
    }
}

MediaFeature::Kind featureKind(std::string name) {
    if (name == "width" || name == "device-width") return MediaFeature::Width;
    if (name == "height" || name == "device-height") return MediaFeature::Height;
    if (name == "aspect-ratio" || name == "device-aspect-ratio") return MediaFeature::AspectRatio;
    if (name == "orientation") return MediaFeature::Orientation;
    if (name == "prefers-color-scheme") return MediaFeature::ColorScheme;
    if (name == "prefers-reduced-motion") return MediaFeature::ReducedMotion;
    if (name == "hover" || name == "any-hover") return MediaFeature::Hover;
    if (name == "pointer" || name == "any-pointer") return MediaFeature::Pointer;
    if (name == "resolution" || name == "-webkit-device-pixel-ratio") return MediaFeature::Resolution;
    if (name == "color") return MediaFeature::Color;
    return MediaFeature::Unknown;
}

// Content of one "( ... )".
bool mediaFeature(const CssToken* t, const CssToken* end, MediaCondition* out);

bool mediaCondition(const CssToken* t, const CssToken* end, MediaCondition* out, int depth) {
    t = skipSpace(t, end);
    end = trimEnd(t, end);
    if (t >= end || depth > kMaxCssNesting) return false;
    auto inParens = [&](const CssToken*& k, MediaCondition* c) {
        if (k >= end) return false;
        if (k->type == CssToken::Function) {    // general-enclosed: unknown, false
            const CssToken* close = matchingClose(k, end);
            if (close == end) return false;
            c->op = MediaCondition::Feature;
            c->feature.kind = MediaFeature::Unknown;
            k = close + 1;
            return true;
        }
        if (k->type != CssToken::LParen) return false;
        const CssToken* close = matchingClose(k, end);
        if (close == end) return false;
        const CssToken* inner = skipSpace(k + 1, close);
        bool nested = inner < close && (inner->type == CssToken::LParen || inner->isIdent("not") ||
                                        inner->type == CssToken::Function);
        bool ok = nested ? mediaCondition(k + 1, close, c, depth + 1) : mediaFeature(k + 1, close, c);
        if (!ok) {      // unknown features make the condition false, not invalid
            c->op = MediaCondition::Feature;
            c->feature = MediaFeature();
        }
        k = close + 1;
        return true;
    };
    if (t->isIdent("not")) {
        const CssToken* k = skipSpace(t + 1, end);
        MediaCondition inner;
        if (!inParens(k, &inner) || skipSpace(k, end) != end) return false;
        out->op = MediaCondition::Not;
        out->children.push_back(std::move(inner));
        return true;
    }
    MediaCondition first;
    const CssToken* k = t;
    if (!inParens(k, &first)) return false;
    k = skipSpace(k, end);
    if (k >= end) {
        *out = std::move(first);
        return true;
    }
    bool isAnd = k->isIdent("and");
    if (!isAnd && !k->isIdent("or")) return false;
    out->op = isAnd ? MediaCondition::And : MediaCondition::Or;
    out->children.push_back(std::move(first));
    while (k < end) {
        if (!k->isIdent(isAnd ? "and" : "or")) return false;
        k = skipSpace(k + 1, end);
        MediaCondition next;
        if (!inParens(k, &next)) return false;
        out->children.push_back(std::move(next));
        k = skipSpace(k, end);
    }
    return true;
}

bool mediaFeature(const CssToken* t, const CssToken* end, MediaCondition* out) {
    t = skipSpace(t, end);
    end = trimEnd(t, end);
    if (t >= end) return false;
    out->op = MediaCondition::Feature;
    MediaFeature& f = out->feature;
    // name | name: value | name op value | value op name [op value]
    const CssToken* colon = t;
    while (colon < end && colon->type != CssToken::Colon) colon++;
    if (colon < end) {
        if (t->type != CssToken::Ident) return false;
        std::string name = lowerAscii(t->text);
        f.cmp = MediaFeature::Eq;
        if (name.compare(0, 4, "min-") == 0) { f.cmp = MediaFeature::Min; name.erase(0, 4); }
        else if (name.compare(0, 4, "max-") == 0) { f.cmp = MediaFeature::Max; name.erase(0, 4); }
        if (name.compare(0, 8, "-webkit-") == 0 && name.find("device-pixel-ratio") != std::string::npos) {
            if (name.find("min-") != std::string::npos) f.cmp = MediaFeature::Min;
            if (name.find("max-") != std::string::npos) f.cmp = MediaFeature::Max;
            name = "-webkit-device-pixel-ratio";
            f.kind = MediaFeature::Resolution;
            const CssToken* v = skipSpace(colon + 1, end);
            if (v >= end || v->type != CssToken::Number) return false;
            f.value = float(v->number);
            return true;
        }
        f.kind = featureKind(name);
        if (f.kind == MediaFeature::Unknown) return false;
        return mediaValue(f, colon + 1, end);
    }
    // boolean or range form
    const CssToken* op = t;
    while (op < end && !(op->type == CssToken::Delim && strchr("<>=", op->delim))) op++;
    if (op >= end) {
        if (t->type != CssToken::Ident || trimEnd(t, end) - t != 1) return false;
        f.kind = featureKind(lowerAscii(t->text));
        f.cmp = MediaFeature::Bool;
        return f.kind != MediaFeature::Unknown;
    }
    auto readOp = [&](const CssToken*& k, char* o, bool* orEqual) {
        *o = k->delim;
        *orEqual = false;
        k++;
        if (k < end && k->isDelim('=')) {
            *orEqual = true;
            k++;
        }
    };
    const CssToken* left = t;
    const CssToken* leftEnd = trimEnd(t, op);
    const CssToken* k = op;
    char o1;
    bool eq1;
    readOp(k, &o1, &eq1);
    const CssToken* right = skipSpace(k, end);
    const CssToken* op2 = right;
    while (op2 < end && !(op2->type == CssToken::Delim && strchr("<>=", op2->delim))) op2++;
    auto cmpFor = [](char o, bool orEqual, bool nameOnLeft) {
        // name < v: Lt; name <= v: Max; name > v: Gt; name >= v: Min; mirrored otherwise
        if (o == '=') return MediaFeature::Eq;
        bool less = (o == '<') == nameOnLeft;
        return less ? (orEqual ? MediaFeature::Max : MediaFeature::Lt)
                    : (orEqual ? MediaFeature::Min : MediaFeature::Gt);
    };
    if (op2 >= end) {
        bool nameLeft = left->type == CssToken::Ident && leftEnd - left == 1 &&
                        featureKind(lowerAscii(left->text)) != MediaFeature::Unknown;
        if (nameLeft) {
            f.kind = featureKind(lowerAscii(left->text));
            f.cmp = cmpFor(o1, eq1, true);
            return mediaValue(f, right, end);
        }
        const CssToken* name = right;
        if (name >= end || name->type != CssToken::Ident) return false;
        f.kind = featureKind(lowerAscii(name->text));
        if (f.kind == MediaFeature::Unknown) return false;
        f.cmp = cmpFor(o1, eq1, false);
        return mediaValue(f, left, leftEnd);
    }
    // value op name op value: two features joined by "and"
    const CssToken* name = right;
    if (name->type != CssToken::Ident) return false;
    MediaCondition a, b;
    a.feature.kind = b.feature.kind = featureKind(lowerAscii(name->text));
    if (a.feature.kind == MediaFeature::Unknown) return false;
    a.feature.cmp = cmpFor(o1, eq1, false);
    if (!mediaValue(a.feature, left, leftEnd)) return false;
    const CssToken* k2 = op2;
    char o2;
    bool eq2;
    readOp(k2, &o2, &eq2);
    b.feature.cmp = cmpFor(o2, eq2, true);
    if (!mediaValue(b.feature, k2, end)) return false;
    out->op = MediaCondition::And;
    out->children.push_back(std::move(a));
    out->children.push_back(std::move(b));
    return true;
}

bool evalFeature(const MediaFeature& f, const MediaEnvironment& env) {
    auto compare = [&](float actual) {
        switch (f.cmp) {
        case MediaFeature::Eq: return std::fabs(actual - f.value) < 0.01f;
        case MediaFeature::Min: return actual >= f.value;
        case MediaFeature::Max: return actual <= f.value;
        case MediaFeature::Lt: return actual < f.value;
        case MediaFeature::Gt: return actual > f.value;
        case MediaFeature::Bool: return actual != 0;
        }
        return false;
    };
    switch (f.kind) {
    case MediaFeature::Width: return compare(env.width);
    case MediaFeature::Height: return compare(env.height);
    case MediaFeature::AspectRatio: return compare(env.height > 0 ? env.width / env.height : 0);
    case MediaFeature::Orientation:
        return f.cmp == MediaFeature::Bool || (f.keyword == 1) == (env.width > env.height);
    case MediaFeature::ColorScheme: return f.cmp == MediaFeature::Bool || (f.keyword == 1) == env.dark;
    case MediaFeature::ReducedMotion:
        return f.cmp == MediaFeature::Bool ? env.reducedMotion : (f.keyword == 1) == env.reducedMotion;
    case MediaFeature::Hover: return f.cmp == MediaFeature::Bool || f.keyword == 1;
    case MediaFeature::Pointer: return f.cmp == MediaFeature::Bool || f.keyword == 1;
    case MediaFeature::Resolution: return compare(env.resolution);
    case MediaFeature::Color: return compare(8);
    default: return false;
    }
}

bool evalCondition(const MediaCondition& c, const MediaEnvironment& env, int depth = 0) {
    if (depth > kMaxCssNesting + 2) return false;
    switch (c.op) {
    case MediaCondition::Feature: return evalFeature(c.feature, env);
    case MediaCondition::Not: return !c.children.empty() && !evalCondition(c.children[0], env, depth + 1);
    case MediaCondition::And:
        for (const MediaCondition& k : c.children)
            if (!evalCondition(k, env, depth + 1)) return false;
        return true;
    case MediaCondition::Or:
        for (const MediaCondition& k : c.children)
            if (evalCondition(k, env, depth + 1)) return true;
        return false;
    }
    return false;
}

}  // namespace

MediaList parseMediaList(const CssToken* t, const CssToken* end) {
    MediaList list;
    t = skipSpace(t, end);
    end = trimEnd(t, end);
    while (t < end) {
        const CssToken* comma = t;
        while (comma < end && comma->type != CssToken::Comma) {
            if (comma->type == CssToken::Function || comma->type == CssToken::LParen)
                comma = matchingClose(comma, end);
            if (comma < end) comma++;
        }
        MediaQuery q;
        bool valid = true;
        const CssToken* k = skipSpace(t, comma);
        const CssToken* qEnd = trimEnd(k, comma);
        if (k < qEnd && (k->type == CssToken::LParen || k->type == CssToken::Function ||
                         (k->isIdent("not") && skipSpace(k + 1, qEnd) < qEnd &&
                          skipSpace(k + 1, qEnd)->type == CssToken::LParen))) {
            q.hasCondition = true;
            valid = mediaCondition(k, qEnd, &q.condition, 0);
        } else {
            if (k < qEnd && k->isIdent("not")) {
                q.negated = true;
                k = skipSpace(k + 1, qEnd);
            } else if (k < qEnd && k->isIdent("only")) {
                k = skipSpace(k + 1, qEnd);
            }
            if (k < qEnd && k->type == CssToken::Ident) {
                if (k->isIdent("all")) q.type = MediaQuery::All;
                else if (k->isIdent("screen")) q.type = MediaQuery::Screen;
                else if (k->isIdent("print")) q.type = MediaQuery::Print;
                else q.type = MediaQuery::UnknownType;
                k = skipSpace(k + 1, qEnd);
                if (k < qEnd) {
                    if (!k->isIdent("and")) valid = false;
                    else {
                        q.hasCondition = true;
                        valid = mediaCondition(k + 1, qEnd, &q.condition, 0) &&
                                q.condition.op != MediaCondition::Or;
                    }
                }
            } else {
                valid = false;
            }
        }
        if (!valid) {       // "not all": never matches
            q = MediaQuery();
            q.negated = true;
        }
        list.queries.push_back(std::move(q));
        if (comma >= end) break;
        t = comma + 1;
    }
    return list;
}

MediaList parseMediaList(sv text) {
    std::vector<CssToken> tokens = tokenizeCss(text);
    return parseMediaList(tokens.data(), tokens.data() + tokens.size());
}

bool mediaMatches(const MediaList& list, const MediaEnvironment& env) {
    if (list.queries.empty()) return true;
    for (const MediaQuery& q : list.queries) {
        bool type = q.type == MediaQuery::All || (q.type == MediaQuery::Screen && !env.print) ||
                    (q.type == MediaQuery::Print && env.print);
        bool match = type && (!q.hasCondition || evalCondition(q.condition, env));
        if (match != q.negated) return true;
    }
    return false;
}

// --- Declarations and rules ------------------------------------------------------
static const PropId kUnknownProperty = P_UNKNOWN;

static bool containsVar(const CssToken* t, const CssToken* end) {
    for (; t < end; t++)
        if (t->type == CssToken::Function && (equalsIgnoreCase(t->text, "var") || equalsIgnoreCase(t->text, "env")))
            return true;
    return false;
}

void parseDeclarations(const CssToken* t, const CssToken* end, const ParseContext& ctx,
                       DeclarationBlock* out) {
    while (t < end) {
        t = skipSpace(t, end);
        if (t >= end) break;
        if (t->type == CssToken::Semicolon) {
            t++;
            continue;
        }
        // Find the end of this declaration: ';' outside brackets.  A '{' block
        // on the way means this is a nested rule, which is skipped.
        const CssToken* stop = t;
        bool nestedRule = false;
        while (stop < end && stop->type != CssToken::Semicolon) {
            if (stop->type == CssToken::LBrace) {
                nestedRule = true;
                stop = matchingClose(stop, end);
                if (stop < end) stop++;
                break;
            }
            if (stop->type == CssToken::Function || stop->type == CssToken::LParen ||
                stop->type == CssToken::LBracket)
                stop = matchingClose(stop, end);
            if (stop < end) stop++;
        }
        const CssToken* name = t;
        const CssToken* colon = skipSpace(t + 1, stop);
        const CssToken* next = stop < end && stop->type == CssToken::Semicolon ? stop + 1 : stop;
        bool custom = name->type == CssToken::Ident && name->text.compare(0, 2, "--") == 0;
        if (name->type != CssToken::Ident || colon >= stop || colon->type != CssToken::Colon ||
            (nestedRule && !custom)) {
            t = next;
            continue;
        }
        const CssToken* vBegin = skipSpace(colon + 1, stop);
        const CssToken* vEnd = trimEnd(vBegin, stop);
        bool important = false;
        if (vEnd - vBegin >= 2 && vEnd[-1].isIdent("important")) {
            const CssToken* bang = trimEnd(vBegin, vEnd - 1);
            if (bang > vBegin && bang[-1].isDelim('!')) {
                important = true;
                vEnd = trimEnd(vBegin, bang - 1);
            }
        }
        t = next;
        if (custom) {
            if (out->decls.size() >= 100000) continue;
            Declaration d;
            d.prop = kUnknownProperty;
            d.kind = Declaration::Custom;
            d.important = important;
            d.name = ctx.atoms->get(name->text);
            d.ref = std::make_shared<TokenList>(std::vector<CssToken>(vBegin, vEnd));
            out->decls.push_back(std::move(d));
            continue;
        }
        std::string lower = lowerAscii(name->text);
        PropId prop = propertyFromName(lower);
        if (prop == kUnknownProperty || vBegin >= vEnd || out->decls.size() >= 100000) continue;
        if (containsVar(vBegin, vEnd)) {
            Declaration d;
            d.prop = prop;
            d.kind = Declaration::Variable;
            d.important = important;
            auto list = std::make_shared<TokenList>(std::vector<CssToken>(vBegin, vEnd));
            list->baseUrl = ctx.baseUrl;
            d.ref = list;
            out->decls.push_back(std::move(d));
            continue;
        }
        size_t before = out->decls.size();
        if (!parsePropertyValue(prop, vBegin, vEnd, ctx, important, &out->decls))
            out->decls.resize(before);
    }
}

void parseStyleAttribute(sv text, const ParseContext& ctx, DeclarationBlock* out) {
    std::vector<CssToken> tokens = tokenizeCss(text);
    parseDeclarations(tokens.data(), tokens.data() + tokens.size(), ctx, out);
}

namespace {

struct SheetParser {
    Stylesheet* sheet;
    const ParseContext& ctx;
    std::vector<uint32_t> mediaStack;

    bool supports(const CssToken* t, const CssToken* end, int depth) {
        t = skipSpace(t, end);
        end = trimEnd(t, end);
        if (t >= end || depth > kMaxCssNesting) return false;
        auto inParens = [&](const CssToken*& k, bool* result) {
            if (k >= end) return false;
            if (k->type == CssToken::Function) {        // selector(), font-tech(): not supported
                const CssToken* close = matchingClose(k, end);
                *result = false;
                k = close < end ? close + 1 : end;
                return true;
            }
            if (k->type != CssToken::LParen) return false;
            const CssToken* close = matchingClose(k, end);
            if (close == end) return false;
            const CssToken* inner = skipSpace(k + 1, close);
            if (inner < close && (inner->type == CssToken::LParen || inner->isIdent("not") ||
                                  inner->type == CssToken::Function)) {
                *result = supports(k + 1, close, depth + 1);
            } else {
                DeclarationBlock block;
                parseDeclarations(k + 1, close, ctx, &block);
                *result = !block.decls.empty();
            }
            k = close + 1;
            return true;
        };
        if (t->isIdent("not")) {
            const CssToken* k = skipSpace(t + 1, end);
            bool r;
            return inParens(k, &r) && !r;
        }
        const CssToken* k = t;
        bool result;
        if (!inParens(k, &result)) return false;
        k = skipSpace(k, end);
        while (k < end) {
            bool isAnd = k->isIdent("and");
            if (!isAnd && !k->isIdent("or")) return false;
            k = skipSpace(k + 1, end);
            bool r;
            if (!inParens(k, &r)) return false;
            result = isAnd ? (result && r) : (result || r);
            k = skipSpace(k, end);
        }
        return result;
    }

    void fontFace(const CssToken* t, const CssToken* end) {
        FontFaceRule face;
        while (t < end) {
            const CssToken* stop = t;
            while (stop < end && stop->type != CssToken::Semicolon) stop++;
            const CssToken* name = skipSpace(t, stop);
            const CssToken* colon = name < stop ? skipSpace(name + 1, stop) : stop;
            if (name < stop && name->type == CssToken::Ident && colon < stop && colon->type == CssToken::Colon) {
                const CssToken* v = skipSpace(colon + 1, stop);
                if (name->isIdent("font-family") && v < stop) {
                    if (v->type == CssToken::String) face.family = v->text;
                    else face.family = collapseSpace(serializeTokens(v, trimEnd(v, stop)));
                } else if (name->isIdent("src")) {
                    for (const CssToken* k = v; k < stop && face.url.empty(); k++) {
                        if (k->type == CssToken::Url) face.url = k->text;
                        else if (k->isFunction("url") && k + 1 < stop && k[1].type == CssToken::String)
                            face.url = k[1].text;
                    }
                } else if (name->isIdent("font-weight") && v < stop) {
                    if (v->type == CssToken::Number) face.weight = int(v->number);
                    else if (v->isIdent("bold")) face.weight = 700;
                } else if (name->isIdent("font-style") && v < stop) {
                    face.italic = v->isIdent("italic") || v->isIdent("oblique");
                }
            }
            t = stop < end ? stop + 1 : end;
        }
        if (!face.family.empty() && !face.url.empty() && sheet->fontFaces.size() < 256)
            sheet->fontFaces.push_back(std::move(face));
    }

    void rules(const CssToken* t, const CssToken* end, int depth, bool topLevel) {
        while (t < end) {
            t = skipSpace(t, end);
            if (t >= end) break;
            if (t->type == CssToken::CDO || t->type == CssToken::CDC) {
                t++;
                if (topLevel) continue;
            }
            if (t >= end) break;
            // prelude: up to ';' or a '{' block
            const CssToken* p = t;
            while (p < end && p->type != CssToken::LBrace &&
                   !(p->type == CssToken::Semicolon && t->type == CssToken::AtKeyword)) {
                if (p->type == CssToken::Function || p->type == CssToken::LParen || p->type == CssToken::LBracket)
                    p = matchingClose(p, end);
                if (p < end) p++;
            }
            const CssToken* blockBegin = nullptr;
            const CssToken* blockEnd = nullptr;
            const CssToken* next;
            if (p < end && p->type == CssToken::LBrace) {
                blockEnd = matchingClose(p, end);
                blockBegin = p + 1;
                next = blockEnd < end ? blockEnd + 1 : end;
            } else {
                next = p < end ? p + 1 : end;
            }
            if (t->type == CssToken::AtKeyword) {
                atRule(t, p, blockBegin, blockEnd, depth);
            } else if (blockBegin) {
                StyleRule rule;
                if (parseSelectorList(t, p, *ctx.atoms, &rule.selectors) && !rule.selectors.empty()) {
                    rule.block = std::make_shared<DeclarationBlock>();
                    parseDeclarations(blockBegin, blockEnd, ctx, rule.block.get());
                    rule.media = mediaStack;
                    if (!rule.block->decls.empty() && sheet->rules.size() < 500000)
                        sheet->rules.push_back(std::move(rule));
                }
            }
            t = next;
        }
    }

    void atRule(const CssToken* at, const CssToken* preludeEnd, const CssToken* blockBegin,
                const CssToken* blockEnd, int depth) {
        std::string name = lowerAscii(at->text);
        const CssToken* prelude = skipSpace(at + 1, preludeEnd);
        if (name == "import" && !blockBegin) {
            ImportRule imp;
            if (prelude < preludeEnd && (prelude->type == CssToken::String || prelude->type == CssToken::Url)) {
                imp.url = prelude->text;
                prelude++;
            } else if (prelude < preludeEnd && prelude->isFunction("url")) {
                const CssToken* close = matchingClose(prelude, preludeEnd);
                const CssToken* arg = skipSpace(prelude + 1, close);
                if (arg < close && arg->type == CssToken::String) imp.url = arg->text;
                prelude = close < preludeEnd ? close + 1 : preludeEnd;
            }
            // layer(...) and supports(...) after the URL are skipped
            prelude = skipSpace(prelude, preludeEnd);
            while (prelude < preludeEnd && (prelude->isFunction("layer") || prelude->isFunction("supports") ||
                                            prelude->isIdent("layer"))) {
                if (prelude->type == CssToken::Function) prelude = matchingClose(prelude, preludeEnd);
                prelude = skipSpace(prelude < preludeEnd ? prelude + 1 : preludeEnd, preludeEnd);
            }
            imp.media = parseMediaList(prelude, preludeEnd);
            if (!imp.url.empty() && mediaStack.empty() && sheet->imports.size() < 64)
                sheet->imports.push_back(std::move(imp));
            return;
        }
        if (!blockBegin || depth >= kMaxCssNesting) return;
        if (name == "media") {
            sheet->mediaLists.push_back(parseMediaList(prelude, preludeEnd));
            mediaStack.push_back(uint32_t(sheet->mediaLists.size() - 1));
            rules(blockBegin, blockEnd, depth + 1, false);
            mediaStack.pop_back();
        } else if (name == "supports") {
            if (supports(prelude, preludeEnd, 0)) rules(blockBegin, blockEnd, depth + 1, false);
        } else if (name == "layer") {
            rules(blockBegin, blockEnd, depth + 1, false);
        } else if (name == "font-face") {
            fontFace(blockBegin, blockEnd);
        }
        // @keyframes, @page, @container, @property, ...: not supported, skipped
    }
};

}  // namespace

std::shared_ptr<Stylesheet> parseStylesheet(sv text, const ParseContext& ctx) {
    auto sheet = std::make_shared<Stylesheet>();
    sheet->baseUrl = ctx.baseUrl;
    std::vector<CssToken> tokens = tokenizeCss(text);
    SheetParser parser{sheet.get(), ctx, {}};
    parser.rules(tokens.data(), tokens.data() + tokens.size(), 0, true);
    return sheet;
}

}  // namespace web
