// The cascade: matches rules, orders declarations and computes styles.
#include <algorithm>
#include <cmath>

#include "style.h"
#include "url.h"

namespace web {

const char* quirksStylesheet();
const char* darkStylesheet();

const GridStyle& ComputedStyle::gridStyle() const {
    static const GridStyle* empty = new GridStyle;
    return grid ? grid->value : *empty;
}

namespace {

inline uint32_t mix(uint32_t h, uint64_t v) {
    h ^= uint32_t(v) + 0x9e3779b9u + (h << 6) + (h >> 2);
    h ^= uint32_t(v >> 32) + 0x9e3779b9u + (h << 6) + (h >> 2);
    return h;
}

uint64_t hashTokens(const std::vector<CssToken>& tokens, uint64_t h) {
    for (const CssToken& t : tokens) {
        h = (h ^ uint64_t(t.type)) * 1099511628211ull;
        h = (h ^ uint64_t(t.delim)) * 1099511628211ull;
        uint64_t bits;
        memcpy(&bits, &t.number, sizeof bits);
        h = (h ^ bits) * 1099511628211ull;
        for (char c : t.text) h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    }
    return h;
}

// Copies one longhand from `from` (inherit / initial).
void copyProperty(PropId prop, ComputedStyle& to, const ComputedStyle& from) {
    auto bg = [&](auto member) {
        auto copy = std::make_shared<Ref<Background>>(to.background ? to.background->value : Background());
        if (from.background) copy->value.*member = from.background->value.*member;
        else (copy->value.*member).clear();
        to.background = copy;
    };
    auto grid = [&](auto member) {
        auto copy = std::make_shared<Ref<GridStyle>>(to.gridStyle());
        copy->value.*member = from.gridStyle().*member;
        to.grid = copy;
    };
    switch (prop) {
    case P_background_image: bg(&Background::images); return;
    case P_background_position: bg(&Background::positions); return;
    case P_background_size: bg(&Background::sizes); return;
    case P_background_repeat: bg(&Background::repeats); return;
    case P_background_origin: bg(&Background::origins); return;
    case P_background_clip: bg(&Background::clips); return;
    case P_background_attachment: bg(&Background::fixed); return;
    case P_grid_template_columns: grid(&GridStyle::columns); return;
    case P_grid_template_rows: grid(&GridStyle::rows); return;
    case P_grid_template_areas: grid(&GridStyle::areas); return;
    case P_grid_auto_columns: grid(&GridStyle::autoColumns); return;
    case P_grid_auto_rows: grid(&GridStyle::autoRows); return;
    case P_grid_auto_flow: grid(&GridStyle::autoFlowColumn); grid(&GridStyle::autoFlowDense); return;
    case P_grid_column_start: grid(&GridStyle::columnStart); return;
    case P_grid_column_end: grid(&GridStyle::columnEnd); return;
    case P_grid_row_start: grid(&GridStyle::rowStart); return;
    case P_grid_row_end: grid(&GridStyle::rowEnd); return;
    case P_z_index: to.zIndex = from.zIndex; to.zAuto = from.zAuto; return;
    case P_font_size: to.fontSize = from.fontSize; to.fontSizeKeyword = from.fontSizeKeyword; return;
    case P_font_family: to.fontFamily = from.fontFamily; to.monospaceGeneric = from.monospaceGeneric; return;
    case P_vertical_align:
        to.verticalAlign = from.verticalAlign;
        to.verticalAlignLength = from.verticalAlignLength;
        return;
    default: break;
    }
    switch (prop) {
#define P(id, name, member, flags) case P_##id: to.member = from.member; break;
#include "properties.inc"
#undef P
    default: break;
    }
}

const float kFontSizes[8] = {9, 10, 13, 16, 18, 24, 32, 48};

struct Resolver : LengthResolver {
    const StyleEngine* engine;
    float fontSize;
    FontFamily family;
    float rootFontSize;
    std::vector<CalcExpr>* pool;
    float toPx(float value, Unit unit) const override {
        const MediaEnvironment& env = engine->environment();
        switch (unit) {
        case Unit::Px: case Unit::Number: return value;
        case Unit::Em: return value * fontSize;
        case Unit::Rem: return value * rootFontSize;
        case Unit::Ex: return value * fontSize * 0.53f;
        case Unit::Ch: return value * fontSize * (family == FontFamily::Mono ? 0.6f : 0.62f);
        case Unit::Vw: return value * env.width / 100;
        case Unit::Vh: return value * env.height / 100;
        case Unit::Vmin: return value * std::min(env.width, env.height) / 100;
        case Unit::Vmax: return value * std::max(env.width, env.height) / 100;
        default: return 0;
        }
    }
    Length fromCalc(const CalcNode& node) const override;
};

// Folds a calc() tree into px + percent leaves.  `number` tells whether the
// result is a plain number (for multiplication and division).
bool foldCalc(const CalcNode& n, const Resolver& r, CalcExpr* out, bool* number, int depth) {
    if (depth > kMaxCssNesting + 2) return false;
    *number = false;
    if (n.op == CalcNode::Value) {
        out->op = CalcNode::Value;
        if (n.unit == Unit::Number) {
            out->px = n.value;
            *number = true;
        } else if (n.unit == Unit::Percent) {
            out->percent = n.value;
        } else {
            out->px = r.toPx(n.value, n.unit);
        }
        return true;
    }
    std::vector<CalcExpr> args(n.args.size());
    std::vector<bool> numbers(n.args.size());
    for (size_t i = 0; i < n.args.size(); i++) {
        bool isNumber = false;
        if (!foldCalc(n.args[i], r, &args[i], &isNumber, depth + 1)) return false;
        numbers[i] = isNumber;
    }
    auto constant = [](const CalcExpr& e) { return e.op == CalcNode::Value; };
    auto scale = [&](CalcExpr& e, float k, auto&& self, int d) -> void {
        if (d > kMaxCssNesting + 4) return;
        if (e.op == CalcNode::Value) {
            e.px *= k;
            e.percent *= k;
            return;
        }
        if (k < 0 && e.op == CalcNode::Min) e.op = CalcNode::Max;
        else if (k < 0 && e.op == CalcNode::Max) e.op = CalcNode::Min;
        else if (k < 0 && e.op == CalcNode::Clamp && e.args.size() == 3) std::swap(e.args[0], e.args[2]);
        for (CalcExpr& a : e.args) self(a, k, self, d + 1);
    };
    switch (n.op) {
    case CalcNode::Add: case CalcNode::Sub:
        if (args.size() != 2 || numbers[0] != numbers[1]) return false;
        *number = numbers[0];
        if (constant(args[0]) && constant(args[1])) {
            float sign = n.op == CalcNode::Add ? 1.f : -1.f;
            out->px = args[0].px + sign * args[1].px;
            out->percent = args[0].percent + sign * args[1].percent;
            return true;
        }
        out->op = n.op;
        out->args = std::move(args);
        return true;
    case CalcNode::Mul:
        if (args.size() != 2) return false;
        if (numbers[0] && constant(args[0])) {
            *number = numbers[1];
            *out = std::move(args[1]);
            scale(*out, args[0].px, scale, 0);
            return true;
        }
        if (numbers[1] && constant(args[1])) {
            *out = std::move(args[0]);
            scale(*out, args[1].px, scale, 0);
            *number = numbers[0];
            return true;
        }
        return false;
    case CalcNode::Div:
        if (args.size() != 2 || !numbers[1] || !constant(args[1]) || args[1].px == 0) return false;
        *number = numbers[0];
        *out = std::move(args[0]);
        scale(*out, 1 / args[1].px, scale, 0);
        return true;
    case CalcNode::Min: case CalcNode::Max: case CalcNode::Clamp: {
        if (args.empty()) return false;
        *number = numbers[0];
        bool allConstant = true, anyPercent = false;
        for (const CalcExpr& a : args) {
            allConstant = allConstant && constant(a);
            anyPercent = anyPercent || a.percent != 0;
        }
        if (allConstant && !anyPercent) {
            float v = args[0].px;
            if (n.op == CalcNode::Clamp && args.size() == 3) v = std::max(args[0].px, std::min(args[1].px, args[2].px));
            else
                for (const CalcExpr& a : args) v = n.op == CalcNode::Min ? std::min(v, a.px) : std::max(v, a.px);
            out->px = v;
            return true;
        }
        out->op = n.op;
        out->args = std::move(args);
        return true;
    }
    default:
        return false;
    }
}

uint64_t hashExpr(const CalcExpr& e, uint64_t h = 1469598103934665603ull, int depth = 0) {
    uint32_t a, b;
    memcpy(&a, &e.px, 4);
    memcpy(&b, &e.percent, 4);
    h = (h ^ uint64_t(e.op)) * 1099511628211ull;
    h = (h ^ a) * 1099511628211ull;
    h = (h ^ b) * 1099511628211ull;
    if (depth < kMaxCssNesting + 4)
        for (const CalcExpr& k : e.args) h = hashExpr(k, h, depth + 1);
    return h;
}

Length Resolver::fromCalc(const CalcNode& node) const {
    CalcExpr e;
    bool number;
    if (!foldCalc(node, *this, &e, &number, 0)) return Length::px(0);
    if (e.op == CalcNode::Value) {
        if (e.percent == 0) return Length::px(e.px);
        if (e.px == 0) return Length::percent(e.percent);
    }
    // Reuse an equal expression: restyling must not grow the pool.
    uint64_t h = hashExpr(e);
    for (size_t i = pool->size(); i-- > 0 && pool->size() - i < 64;)
        if (hashExpr((*pool)[i]) == h) return {float(i), Length::Calc};
    if (pool->size() >= (1u << 22)) return Length::px(0);
    pool->push_back(std::move(e));
    return {float(pool->size() - 1), Length::Calc};
}

std::string dimensionAttr(sv value, bool allowPercent = true) {
    // "Rules for parsing dimension values"
    value = trimSpace(value);
    double v;
    size_t used = parseNumber(value, &v);
    if (!used || v < 0) return "";
    sv rest = value.substr(used);
    if (!rest.empty() && rest[0] == '%') return allowPercent ? formatNumber(v) + "%" : "";
    return formatNumber(v) + "px";
}

}  // namespace

StyleEngine::StyleEngine(Document* doc) : doc_(doc) {
    initial_.display = Display::Inline;
    ParseContext ctx = parseContext("");
    uaSheet_ = parseStylesheet(userAgentStylesheet(), ctx);
    uaSheet_->userAgent = true;
}

ParseContext StyleEngine::parseContext(const std::string& baseUrl) const {
    ParseContext ctx;
    ctx.atoms = &doc_->atoms;
    ctx.baseUrl = baseUrl;
    ctx.quirks = doc_->quirks == QuirksMode::Quirks;
    return ctx;
}

void StyleEngine::setEnvironment(const MediaEnvironment& env) { env_ = env; }
void StyleEngine::clearSheets() { sheets_.clear(); }
void StyleEngine::addSheet(std::shared_ptr<Stylesheet> sheet) { sheets_.push_back(std::move(sheet)); }

static void scanSelector(const Selector& s, uint16_t* states, bool* siblings, bool* styleAttr, int depth = 0) {
    if (depth > 10) {
        *styleAttr = true;
        return;
    }
    for (const CompoundSelector& c : s.compounds) {
        if (c.combinator == Combinator::NextSibling || c.combinator == Combinator::LaterSibling) *siblings = true;
        for (const SimpleSelector& simple : c.simples) {
            if (simple.kind == SimpleSelector::Attribute && simple.name && *simple.name == "style")
                *styleAttr = true;
            if (simple.kind != SimpleSelector::PseudoClass) continue;
            switch (simple.pseudo) {
            case Pseudo::Hover: *states |= ES_HOVER; break;
            case Pseudo::Active: *states |= ES_ACTIVE; break;
            case Pseudo::Focus: *states |= ES_FOCUS; break;
            case Pseudo::FocusVisible: *states |= ES_FOCUS_VISIBLE; break;
            case Pseudo::FocusWithin: *states |= ES_FOCUS_WITHIN; break;
            case Pseudo::Checked: *states |= ES_CHECKED; break;
            case Pseudo::PlaceholderShown: *states |= ES_PLACEHOLDER; break;
            default: break;
            }
            if (simple.args)
                for (const Selector& a : *simple.args) scanSelector(a, states, siblings, styleAttr, depth + 1);
        }
    }
}

void StyleEngine::addRule(const StyleRule& rule, bool ua) {
    for (const Selector& sel : rule.selectors) {
        if (sel.pseudoElement == PseudoElement::Unsupported || sel.compounds.empty()) continue;
        if (sel.pseudoElement == PseudoElement::Selection) {
            // Only the document-wide form "::selection" is honoured.
            if (sel.compounds.size() == 1 && sel.compounds[0].simples.empty()) {
                for (const Declaration& d : rule.block->decls) {
                    if (d.kind != Declaration::ColorValue) continue;
                    if (d.prop == P_background_color) selectionBg_ = d.color, hasSelectionColors_ = true;
                    if (d.prop == P_color) selectionFg_ = d.color, hasSelectionColors_ = true;
                }
            }
            continue;
        }
        uint32_t index = uint32_t(rules_.size());
        rules_.push_back({&sel, rule.block.get(), index, ua});
        uint16_t states = 0;
        scanSelector(sel, &states, &siblingRules_, &styleAttributeRules_);
        if (states) {
            usedStates_ |= states;
            stateSelectors_.push_back(&sel);
        }
        const CompoundSelector& subject = sel.compounds[0];
        const SimpleSelector* id = nullptr;
        const SimpleSelector* cls = nullptr;
        const SimpleSelector* tag = nullptr;
        for (const SimpleSelector& s : subject.simples) {
            if (s.kind == SimpleSelector::Id && !id) id = &s;
            else if (s.kind == SimpleSelector::Class && !cls) cls = &s;
            else if (s.kind == SimpleSelector::Type && !tag) tag = &s;
        }
        if (id) byId_[id->name].push_back(index);
        else if (cls) byClass_[cls->name].push_back(index);
        else if (tag) byTag_[tag->name].push_back(index);
        else universal_.push_back(index);
    }
}

void StyleEngine::collectSheet(const std::shared_ptr<Stylesheet>& sheet, bool ua, int depth) {
    if (!sheet || depth > 8 || !mediaMatches(sheet->media, env_)) return;
    for (const ImportRule& imp : sheet->imports)
        if (imp.sheet && mediaMatches(imp.media, env_)) collectSheet(imp.sheet, ua, depth + 1);
    for (const StyleRule& rule : sheet->rules) {
        bool active = true;
        for (uint32_t m : rule.media) active = active && mediaMatches(sheet->mediaLists[m], env_);
        if (active) addRule(rule, ua);
    }
}

void StyleEngine::rebuild() {
    rules_.clear();
    byId_.clear();
    byClass_.clear();
    byTag_.clear();
    universal_.clear();
    stateSelectors_.clear();
    siblingRules_ = false;
    styleAttributeRules_ = false;
    usedStates_ = 0;
    hasSelectionColors_ = false;
    selectionBg_ = selectionFg_ = Color{0, true};
    collectSheet(uaSheet_, true, 0);
    static const char* const kExtra[] = {quirksStylesheet(), darkStylesheet()};
    bool use[2] = {doc_->quirks == QuirksMode::Quirks, env_.dark && pageSupportsDark_};
    for (int i = 0; i < 2; i++) {
        if (!use[i]) continue;
        if (!extraSheets_[i]) {
            extraSheets_[i] = parseStylesheet(kExtra[i], parseContext(""));
            extraSheets_[i]->userAgent = true;
        }
        collectSheet(extraSheets_[i], true, 0);
    }
    for (const auto& sheet : sheets_) collectSheet(sheet, false, 0);
}

bool StyleEngine::selectionColors(Color* background, Color* text) const {
    if (!hasSelectionColors_) return false;
    *background = selectionBg_;
    *text = selectionFg_;
    return true;
}

float StyleEngine::resolve(const Length& l, float base) const {
    switch (l.kind) {
    case Length::Px: return l.v;
    case Length::Percent: return l.v * base / 100;
    case Length::Calc: {
        size_t index = size_t(l.v);
        return index < calcPool_.size() ? evalCalc(calcPool_[index], base) : 0;
    }
    default: return 0;
    }
}

float StyleEngine::evalCalc(const CalcExpr& e, float base, int depth) const {
    if (depth > kMaxCssNesting + 4) return 0;
    if (e.op == CalcNode::Value) return e.px + e.percent * base / 100;
    float v = e.args.empty() ? 0 : evalCalc(e.args[0], base, depth + 1);
    switch (e.op) {
    case CalcNode::Add: return v + (e.args.size() > 1 ? evalCalc(e.args[1], base, depth + 1) : 0);
    case CalcNode::Sub: return v - (e.args.size() > 1 ? evalCalc(e.args[1], base, depth + 1) : 0);
    case CalcNode::Min:
        for (size_t i = 1; i < e.args.size(); i++) v = std::min(v, evalCalc(e.args[i], base, depth + 1));
        return v;
    case CalcNode::Max:
        for (size_t i = 1; i < e.args.size(); i++) v = std::max(v, evalCalc(e.args[i], base, depth + 1));
        return v;
    case CalcNode::Clamp:
        if (e.args.size() != 3) return v;
        return std::max(v, std::min(evalCalc(e.args[1], base, depth + 1), evalCalc(e.args[2], base, depth + 1)));
    default: return v;
    }
}

Length StyleEngine::computeLength(const Declaration& d, const ComputedStyle& s, float emBase) const {
    if (d.lengthKind != Length::Px && d.lengthKind != Length::Calc) return {0, d.lengthKind};
    Resolver r;
    r.engine = this;
    r.fontSize = emBase;
    r.family = s.fontFamily;
    r.rootFontSize = rootFontSize_;
    r.pool = &calcPool_;
    if (d.lengthKind == Length::Calc) return r.fromCalc(static_cast<Ref<CalcNode>*>(d.ref.get())->value);
    if (d.unit == Unit::Percent) return Length::percent(d.number);
    return Length::px(r.toPx(d.number, d.unit));
}

ComputedStyle StyleEngine::anonymousStyle(const ComputedStyle& parent, Display display) const {
    ComputedStyle s;
    static_cast<InheritedStyle&>(s) = parent;
    s.display = display;
    return s;
}

// Replaces var() and env() in `in`.  False: a variable is missing and has no
// fallback, or the result is too large (the declaration becomes invalid).
bool StyleEngine::substitute(const std::vector<CssToken>& in, const VarMap* vars,
                             std::vector<CssToken>* out, int depth) const {
    if (depth > 16) return false;
    for (size_t i = 0; i < in.size(); i++) {
        const CssToken& t = in[i];
        bool isVar = t.isFunction("var"), isEnv = t.isFunction("env");
        if (!isVar && !isEnv) {
            out->push_back(t);
            if (out->size() > 20000) return false;
            continue;
        }
        const CssToken* begin = in.data() + i;
        const CssToken* end = in.data() + in.size();
        const CssToken* close = matchingClose(begin, end);
        const CssToken* name = begin + 1;
        while (name < close && name->type == CssToken::Whitespace) name++;
        const CssToken* comma = name;
        while (comma < close && comma->type != CssToken::Comma) {
            if (comma->type == CssToken::Function || comma->type == CssToken::LParen)
                comma = matchingClose(comma, close);
            if (comma < close) comma++;
        }
        bool done = false;
        if (isVar && name < close && name->type == CssToken::Ident && vars) {
            Atom atom = doc_->atoms.find(name->text);
            auto it = atom ? vars->find(atom) : vars->end();
            if (it != vars->end() && it->second) {
                std::vector<CssToken> value;
                if (substitute(it->second->value, vars, &value, depth + 1) && !value.empty()) {
                    out->insert(out->end(), value.begin(), value.end());
                    done = true;
                }
            }
        }
        if (!done) {
            if (comma < close) {
                std::vector<CssToken> fallback(comma + 1, close);
                if (!substitute(fallback, vars, out, depth + 1)) return false;
            } else if (isEnv) {
                CssToken zero;
                zero.type = CssToken::Dimension;
                zero.text = "px";
                out->push_back(zero);
            } else {
                return false;
            }
        }
        if (out->size() > 20000) return false;
        i = size_t(close - in.data());
    }
    return true;
}

void StyleEngine::applyVariable(ComputedStyle& s, const ComputedStyle* parent, const Declaration& d,
                                const Element* e, int pass) {
    auto* list = static_cast<TokenList*>(d.ref.get());
    std::vector<CssToken> tokens;
    if (!substitute(list->value, s.vars.get(), &tokens, 0)) return;
    // Trim white space left by empty substitutions.
    while (!tokens.empty() && tokens.back().type == CssToken::Whitespace) tokens.pop_back();
    size_t first = 0;
    while (first < tokens.size() && tokens[first].type == CssToken::Whitespace) first++;
    if (first >= tokens.size()) return;
    uint32_t fs, pfs;
    float parentSize = parent ? parent->fontSize : 16;
    memcpy(&fs, &s.fontSize, 4);
    memcpy(&pfs, &parentSize, 4);
    uint64_t key = hashTokens(tokens, 1469598103934665603ull ^ fs ^ (uint64_t(pfs) << 32) ^
                                          (uint64_t(styleGeneration_) << 20) ^ uint64_t(s.fontFamily));
    if (key == 0) key = 1;
    if (list->cacheKey != key) {
        list->cached.clear();
        Resolver r;
        r.engine = this;
        r.fontSize = s.fontSize;
        r.family = s.fontFamily;
        r.rootFontSize = rootFontSize_;
        r.pool = &calcPool_;
        ParseContext ctx = parseContext(list->baseUrl);
        ctx.resolver = &r;
        parsePropertyValue(d.prop, tokens.data() + first, tokens.data() + tokens.size(), ctx, d.important,
                           &list->cached);
        list->cacheKey = key;
    }
    for (const Declaration& parsed : list->cached) {
        if (parsed.kind == Declaration::Variable) continue;
        bool early = (propertyFlags(parsed.prop) & PF_EARLY) != 0;
        if (early == (pass == 1)) applyDeclaration(s, parent, parsed, e);
    }
    s.layoutHash = mix(s.layoutHash, key);
}

static bool inlinePaintProperty(PropId prop) {
    return prop == P_opacity || prop == P_transform || prop == P_background_color;
}

void StyleEngine::applyDeclaration(ComputedStyle& s, const ComputedStyle* parent, const Declaration& d,
                                   const Element* e) {
    PropId prop = d.prop;
    if (prop >= P_LONGHAND_COUNT) return;
    bool inherited = (propertyFlags(prop) & PF_INHERITED) != 0;
    if (d.kind == Declaration::Inherit || (d.kind == Declaration::Unset && inherited)) {
        if (e && e->extra && inlinePaintProperty(prop)) styleData(e)->inheritsInlinePaint = true;
        copyProperty(prop, s, parent ? *parent : initial_);
        return;
    }
    if (d.kind == Declaration::Initial || d.kind == Declaration::Unset) {
        copyProperty(prop, s, initial_);
        return;
    }
    float parentFont = parent ? parent->fontSize : 16;
    auto len = [&] { return computeLength(d, s, s.fontSize); };
    auto px = [&] { return resolve(computeLength(d, s, s.fontSize), 0); };
    auto background = [&]() -> Background& {
        auto copy = std::make_shared<Ref<Background>>(s.background ? s.background->value : Background());
        s.background = copy;
        return copy->value;
    };
    auto grid = [&]() -> GridStyle& {
        auto copy = std::make_shared<Ref<GridStyle>>(s.gridStyle());
        s.grid = copy;
        return copy->value;
    };
    auto ref = [&](auto* out) {
        using T = typename std::remove_reference<decltype(**out)>::type;
        *out = d.kind == Declaration::Reference ? std::static_pointer_cast<T>(d.ref) : nullptr;
    };
    const Background* bgValue = d.kind == Declaration::Reference && prop >= P_background_image &&
                                        prop <= P_background_attachment
                                    ? &static_cast<Ref<Background>*>(d.ref.get())->value : nullptr;
    switch (prop) {
    case P_color: s.color = d.color.current ? (parent ? parent->color : initial_.color) : d.color; break;
    case P_font_size:
        if (d.kind == Declaration::Keyword) {
            s.fontSizeKeyword = 0;
            if (d.keyword == 20) s.fontSize = parentFont * 1.2f;
            else if (d.keyword == 21) s.fontSize = parentFont / 1.2f;
            else {
                s.fontSizeKeyword = uint8_t(std::min(7, std::max(0, d.keyword)) + 1);
                s.fontSize = kFontSizes[s.fontSizeKeyword - 1];
            }
        } else {
            s.fontSizeKeyword = 0;
            Length l = computeLength(d, s, parentFont);
            s.fontSize = std::max(0.f, resolve(l, parentFont));
        }
        s.fontSize = std::min(s.fontSize, 10000.f);
        break;
    case P_font_family:
        s.fontFamily = FontFamily(d.keyword & 1);
        s.monospaceGeneric = (d.keyword & 2) != 0;
        break;
    case P_font_weight:
        if (d.kind == Declaration::Number) s.fontWeight = uint16_t(d.number);
        else {
            int w = parent ? parent->fontWeight : 400;
            if (d.keyword == 1) s.fontWeight = uint16_t(w < 350 ? 400 : w < 550 ? 700 : 900);
            else s.fontWeight = uint16_t(w < 550 ? 100 : w < 750 ? 400 : 700);
        }
        break;
    case P_font_style: s.italic = d.keyword != 0; break;
    case P_font_variant_caps: s.smallCaps = d.keyword != 0; break;
    case P_line_height:
        if (d.kind == Declaration::Number) s.lineHeight = {d.number, Length::None};
        else if (d.lengthKind == Length::Normal) s.lineHeight = {0, Length::Normal};
        else s.lineHeight = Length::px(resolve(len(), s.fontSize));
        break;
    case P_letter_spacing: s.letterSpacing = px(); break;
    case P_word_spacing: s.wordSpacing = px(); break;
    case P_text_align: s.textAlign = TextAlign(d.keyword); break;
    case P_text_indent: s.textIndent = len(); break;
    case P_text_transform: s.textTransform = TextTransform(d.keyword); break;
    case P_white_space: s.whiteSpace = WhiteSpace(d.keyword); break;
    case P_word_break: s.wordBreak = WordBreak(d.keyword); break;
    case P_overflow_wrap: s.overflowWrap = OverflowWrap(d.keyword); break;
    case P_visibility: s.visibility = Visibility(d.keyword); break;
    case P_cursor: s.cursor = Cursor(d.keyword); break;
    case P_list_style_type: s.listStyleType = ListType(d.keyword); break;
    case P_list_style_position: s.listStyleInside = d.keyword != 0; break;
    case P_list_style_image: ref(&s.listStyleImage); break;
    case P_border_collapse: s.borderCollapse = d.keyword != 0; break;
    case P_border_spacing_x: s.borderSpacingX = px(); break;
    case P_border_spacing_y: s.borderSpacingY = px(); break;
    case P_caption_side: s.captionBottom = d.keyword != 0; break;
    case P_empty_cells: s.emptyCellsHide = d.keyword != 0; break;
    case P_direction: s.rtl = d.keyword != 0; break;
    case P_pointer_events: s.pointerEventsNone = d.keyword != 0; break;
    case P_user_select: s.userSelectNone = d.keyword != 0; break;
    case P_tab_size: s.tabSize = d.number; break;
    case P_accent_color: s.accentColor = d.color; break;
    case P_text_shadow: ref(&s.textShadow); break;
    case P_display: s.display = Display(d.keyword); break;
    case P_position: s.position = Position(d.keyword); break;
    case P_float_: s.floating = Float(d.keyword); break;
    case P_clear: s.clear = Clear(d.keyword); break;
    case P_overflow_x: s.overflowX = Overflow(d.keyword); break;
    case P_overflow_y: s.overflowY = Overflow(d.keyword); break;
    case P_box_sizing: s.boxSizing = BoxSizing(d.keyword); break;
    case P_vertical_align:
        if (d.kind == Declaration::Keyword) s.verticalAlign = VAlign(d.keyword);
        else {
            s.verticalAlign = VAlign::Length;
            s.verticalAlignLength = len();
        }
        break;
    case P_table_layout: s.tableLayoutFixed = d.keyword != 0; break;
    case P_text_overflow: s.textOverflowEllipsis = d.keyword != 0; break;
    case P_isolation: s.isolate = d.keyword != 0; break;
    case P_appearance: s.appearanceNone = d.keyword != 0; break;
    case P_z_index:
        s.zAuto = d.kind == Declaration::Keyword;
        s.zIndex = s.zAuto ? 0 : int(d.number);
        break;
    case P_width: s.width = len(); break;
    case P_height: s.height = len(); break;
    case P_min_width: s.minWidth = len(); break;
    case P_min_height: s.minHeight = len(); break;
    case P_max_width: s.maxWidth = len(); break;
    case P_max_height: s.maxHeight = len(); break;
    case P_top: s.top = len(); break;
    case P_right: s.right = len(); break;
    case P_bottom: s.bottom = len(); break;
    case P_left: s.left = len(); break;
    case P_margin_top: case P_margin_right: case P_margin_bottom: case P_margin_left:
        s.margin[prop - P_margin_top] = len();
        break;
    case P_padding_top: case P_padding_right: case P_padding_bottom: case P_padding_left:
        s.padding[prop - P_padding_top] = len();
        break;
    case P_border_top_width: case P_border_right_width: case P_border_bottom_width: case P_border_left_width:
        s.borderWidth[prop - P_border_top_width] = std::max(0.f, px());
        break;
    case P_border_top_style: case P_border_right_style: case P_border_bottom_style: case P_border_left_style:
        s.borderStyle[prop - P_border_top_style] = BorderStyle(d.keyword);
        break;
    case P_border_top_color: case P_border_right_color: case P_border_bottom_color: case P_border_left_color:
        s.borderColor[prop - P_border_top_color] = d.color;
        break;
    case P_border_top_left_radius: case P_border_top_right_radius: case P_border_bottom_right_radius:
    case P_border_bottom_left_radius:
        s.radius[prop - P_border_top_left_radius] = len();
        break;
    case P_background_color: s.backgroundColor = d.color; break;
    case P_background_image: if (bgValue) background().images = bgValue->images; break;
    case P_background_position: if (bgValue) background().positions = bgValue->positions; break;
    case P_background_size: if (bgValue) background().sizes = bgValue->sizes; break;
    case P_background_repeat: if (bgValue) background().repeats = bgValue->repeats; break;
    case P_background_origin: if (bgValue) background().origins = bgValue->origins; break;
    case P_background_clip: if (bgValue) background().clips = bgValue->clips; break;
    case P_background_attachment: if (bgValue) background().fixed = bgValue->fixed; break;
    case P_opacity: s.opacity = d.number; break;
    case P_box_shadow: ref(&s.boxShadow); break;
    case P_outline_width: s.outlineWidth = std::max(0.f, px()); break;
    case P_outline_style: s.outlineStyle = BorderStyle(d.keyword); break;
    case P_outline_color: s.outlineColor = d.color; break;
    case P_outline_offset: s.outlineOffset = px(); break;
    case P_text_decoration_line: s.textDecoration = uint8_t(d.keyword); break;
    case P_text_decoration_style: s.textDecorationStyle = DecorationStyle(d.keyword); break;
    case P_text_decoration_color: s.textDecorationColor = d.color; break;
    case P_transform: ref(&s.transform); break;
    case P_transform_origin_x: if (d.ref) s.transformOriginX = static_cast<Ref<Length>*>(d.ref.get())->value; break;
    case P_transform_origin_y: if (d.ref) s.transformOriginY = static_cast<Ref<Length>*>(d.ref.get())->value; break;
    case P_object_position_x: if (d.ref) s.objectPositionX = static_cast<Ref<Length>*>(d.ref.get())->value; break;
    case P_object_position_y: if (d.ref) s.objectPositionY = static_cast<Ref<Length>*>(d.ref.get())->value; break;
    case P_content: ref(&s.content); break;
    case P_counter_reset: ref(&s.counterReset); break;
    case P_counter_increment: ref(&s.counterIncrement); break;
    case P_counter_set: ref(&s.counterSet); break;
    case P_flex_direction: s.flexDirection = FlexDirection(d.keyword); break;
    case P_flex_wrap: s.flexWrap = FlexWrap(d.keyword); break;
    case P_flex_grow: s.flexGrow = d.number; break;
    case P_flex_shrink: s.flexShrink = d.number; break;
    case P_flex_basis: s.flexBasis = len(); break;
    case P_justify_content: s.justifyContent = Align(d.keyword); break;
    case P_align_items: s.alignItems = Align(d.keyword); break;
    case P_align_self: s.alignSelf = Align(d.keyword); break;
    case P_align_content: s.alignContent = Align(d.keyword); break;
    case P_justify_items: s.justifyItems = Align(d.keyword); break;
    case P_justify_self: s.justifySelf = Align(d.keyword); break;
    case P_order: s.order = int(d.number); break;
    case P_row_gap: s.rowGap = len(); break;
    case P_column_gap: s.columnGap = len(); break;
    case P_grid_template_columns: if (d.ref) grid().columns = static_cast<Ref<GridTemplate>*>(d.ref.get())->value; break;
    case P_grid_template_rows: if (d.ref) grid().rows = static_cast<Ref<GridTemplate>*>(d.ref.get())->value; break;
    case P_grid_template_areas:
        if (d.ref) grid().areas = static_cast<Ref<std::vector<std::vector<std::string>>>*>(d.ref.get())->value;
        break;
    case P_grid_auto_columns: if (d.ref) grid().autoColumns = static_cast<Ref<std::vector<GridTrack>>*>(d.ref.get())->value; break;
    case P_grid_auto_rows: if (d.ref) grid().autoRows = static_cast<Ref<std::vector<GridTrack>>*>(d.ref.get())->value; break;
    case P_grid_auto_flow: {
        GridStyle& g = grid();
        g.autoFlowColumn = (d.keyword & 1) != 0;
        g.autoFlowDense = (d.keyword & 2) != 0;
        break;
    }
    case P_grid_column_start: if (d.ref) grid().columnStart = static_cast<Ref<GridLine>*>(d.ref.get())->value; break;
    case P_grid_column_end: if (d.ref) grid().columnEnd = static_cast<Ref<GridLine>*>(d.ref.get())->value; break;
    case P_grid_row_start: if (d.ref) grid().rowStart = static_cast<Ref<GridLine>*>(d.ref.get())->value; break;
    case P_grid_row_end: if (d.ref) grid().rowEnd = static_cast<Ref<GridLine>*>(d.ref.get())->value; break;
    case P_aspect_ratio: s.aspectRatio = d.number; break;
    case P_object_fit: s.objectFit = ObjectFit(d.keyword); break;
    default: break;
    }
}

void StyleEngine::cascade(ComputedStyle& s, const ComputedStyle* parent,
                          std::vector<const Declaration*>& seq, const Element* e) {
    // Pass 0: custom properties.
    std::vector<Atom> declared;
    for (const Declaration* d : seq) {
        if (d->kind != Declaration::Custom) continue;
        if (declared.empty()) s.vars = std::make_shared<VarMap>(s.vars ? *s.vars : VarMap());
        (*s.vars)[d->name] = std::static_pointer_cast<TokenList>(d->ref);
        declared.push_back(d->name);
        s.paintHash = mix(s.paintHash, uint64_t(reinterpret_cast<uintptr_t>(d)));
    }
    // Values are computed where they are declared: references to other
    // variables are replaced now, not where the property is used.
    if (!declared.empty() && s.vars->size() <= 4096) {
        std::vector<std::pair<Atom, std::shared_ptr<TokenList>>> resolved;
        for (Atom name : declared) {
            auto& value = (*s.vars)[name];
            bool hasVar = false;
            for (const CssToken& t : value->value) hasVar = hasVar || t.isFunction("var") || t.isFunction("env");
            if (!hasVar) continue;
            std::vector<CssToken> out;
            if (substitute(value->value, s.vars.get(), &out, 0))
                resolved.push_back({name, std::make_shared<TokenList>(std::move(out))});
            else
                resolved.push_back({name, nullptr});
        }
        for (auto& r : resolved) {
            if (r.second) (*s.vars)[r.first] = r.second;
            else s.vars->erase(r.first);
        }
    }
    for (int pass = 1; pass <= 2; pass++) {
        for (const Declaration* d : seq) {
            if (d->kind == Declaration::Custom) continue;
            if (d->kind == Declaration::Variable) {
                applyVariable(s, parent, *d, e, pass);
                continue;
            }
            uint8_t flags = propertyFlags(d->prop);
            if (((flags & PF_EARLY) != 0) != (pass == 1)) continue;
            applyDeclaration(s, parent, *d, e);
            uint64_t id = uint64_t(reinterpret_cast<uintptr_t>(d));
            if (flags & PF_LAYOUT) s.layoutHash = mix(s.layoutHash, id);
            else s.paintHash = mix(s.paintHash, id);
        }
        if (pass == 1 && s.fontSizeKeyword)
            s.fontSize = kFontSizes[s.fontSizeKeyword - 1] * (s.monospaceGeneric ? 13.f / 16 : 1.f);
    }
}

void StyleEngine::finishStyle(ComputedStyle& s, const ComputedStyle* parent, const Element* e, bool pseudo) {
    auto fix = [&](Color& c) {
        if (c.current) c = s.color;
    };
    for (Color& c : s.borderColor) fix(c);
    fix(s.outlineColor);
    fix(s.textDecorationColor);
    fix(s.backgroundColor);
    // Decorations are drawn through the text of descendants, except through
    // boxes that are taken out of the line.
    bool cutsDecoration = s.isFloating() || s.isOutOfFlow() || s.display == Display::InlineBlock ||
                          s.display == Display::InlineTable || s.display == Display::InlineFlex ||
                          s.display == Display::InlineGrid;
    if (cutsDecoration) s.inheritedDecorations = 0;
    if (s.textDecoration) {
        s.inheritedDecorations |= s.textDecoration;
        s.inheritedDecorationColor = s.textDecorationColor;
    }
    if (s.isOutOfFlow()) s.floating = Float::None;
    bool root = e && !pseudo && e->parent && e->parent->type == NodeType::Document;
    bool flexItem = parent && (parent->display == Display::Flex || parent->display == Display::InlineFlex ||
                               parent->display == Display::Grid || parent->display == Display::InlineGrid);
    if (s.display != Display::None && s.display != Display::Contents &&
        (s.isOutOfFlow() || s.isFloating() || root || flexItem)) {
        switch (s.display) {
        case Display::Inline: case Display::InlineBlock: case Display::TableRowGroup:
        case Display::TableHeaderGroup: case Display::TableFooterGroup: case Display::TableRow:
        case Display::TableCell: case Display::TableColumn: case Display::TableColumnGroup:
        case Display::TableCaption:
            s.display = Display::Block;
            break;
        case Display::InlineTable: s.display = Display::Table; break;
        case Display::InlineFlex: s.display = Display::Flex; break;
        case Display::InlineGrid: s.display = Display::Grid; break;
        default: break;
        }
    }
    if (root && s.display == Display::Contents) s.display = Display::Block;
    // "visible" next to a scrolling axis computes to "auto".
    if ((s.overflowX == Overflow::Visible) != (s.overflowY == Overflow::Visible)) {
        auto promote = [](Overflow& o, Overflow other) {
            if (o == Overflow::Visible) o = other == Overflow::Clip ? Overflow::Visible : Overflow::Auto;
        };
        Overflow x = s.overflowX, y = s.overflowY;
        promote(s.overflowX, y);
        promote(s.overflowY, x);
    }
}

void StyleEngine::presentationalHints(const Element* e, DeclarationBlock* out) const {
    if (e->ns != NS_HTML) {
        if (e->tag == T_svg && e->ns == NS_SVG) {
            std::string css;
            std::string w = dimensionAttr(e->attrValue("width")), h = dimensionAttr(e->attrValue("height"));
            if (!w.empty()) css += "width:" + w + ";";
            if (!h.empty()) css += "height:" + h + ";";
            if (!css.empty()) parseStyleAttribute(css, parseContext(""), out);
        }
        return;
    }
    std::string css;
    auto attr = [&](sv name) { return e->attrValue(name); };
    auto color = [&](sv name, const char* prop) {
        Color c;
        if (e->hasAttr(name) && parseLegacyColor(attr(name), &c)) {
            char buf[64];
            snprintf(buf, sizeof buf, "%s:#%06x;", prop, c.argb & 0xffffff);
            css += buf;
        }
    };
    auto dimension = [&](sv name, const char* prop, bool nonZero = false) {
        std::string v = dimensionAttr(attr(name));
        if (!v.empty() && !(nonZero && (v == "0px" || v == "0%"))) css += std::string(prop) + ":" + v + ";";
    };
    auto background = [&] {
        sv url = trimSpace(attr("background"));
        if (!url.empty() && url.find_first_of("\"\\\n") == sv::npos)
            css += "background-image:url(\"" + std::string(url) + "\");";
    };
    auto align = [&](bool block) {
        std::string a = lowerAscii(trimSpace(attr("align")));
        if (a == "left") css += block ? "text-align:-webkit-left;" : "text-align:left;";
        else if (a == "right") css += block ? "text-align:-webkit-right;" : "text-align:right;";
        else if (a == "center" || a == "middle") css += block ? "text-align:-webkit-center;" : "text-align:center;";
        else if (a == "justify") css += "text-align:justify;";
    };
    auto valign = [&] {
        std::string v = lowerAscii(trimSpace(attr("valign")));
        if (v == "top" || v == "middle" || v == "bottom" || v == "baseline") css += "vertical-align:" + v + ";";
    };
    switch (e->tag) {
    case T_body:
        color("bgcolor", "background-color");
        color("text", "color");
        background();
        dimension("marginwidth", "margin-left");
        dimension("marginwidth", "margin-right");
        dimension("leftmargin", "margin-left");
        dimension("rightmargin", "margin-right");
        dimension("marginheight", "margin-top");
        dimension("marginheight", "margin-bottom");
        dimension("topmargin", "margin-top");
        dimension("bottommargin", "margin-bottom");
        break;
    case T_font: {
        color("color", "color");
        if (e->hasAttr("face")) {
            std::string face(attr("face"));
            if (face.find_first_of(";{}\\\n") == std::string::npos) css += "font-family:" + face + ";";
        }
        sv size = trimSpace(attr("size"));
        int n;
        if (!size.empty() && parseInteger(size, &n)) {
            if (size[0] == '+' || size[0] == '-') n += 3;
            n = std::max(1, std::min(7, n));
            static const char* const kSizes[] = {"x-small", "small", "medium", "large", "x-large", "xx-large", "xxx-large"};
            css += std::string("font-size:") + kSizes[n - 1] + ";";
        }
        break;
    }
    case T_table: {
        dimension("width", "width", true);
        dimension("height", "height");
        color("bgcolor", "background-color");
        color("bordercolor", "border-color");
        background();
        std::string a = lowerAscii(trimSpace(attr("align")));
        if (a == "left" || a == "right") css += "float:" + a + ";";
        else if (a == "center") css += "margin-left:auto;margin-right:auto;";
        if (e->hasAttr("cellspacing")) {
            std::string v = dimensionAttr(attr("cellspacing"), false);
            if (!v.empty()) css += "border-spacing:" + v + ";";
        }
        if (e->hasAttr("border")) {
            int n = 1;
            parseInteger(attr("border"), &n);
            if (n < 0) n = 1;
            css += "border-width:" + std::to_string(std::min(n, 1000)) + "px;border-style:outset;";
        }
        dimension("hspace", "margin-left");
        dimension("hspace", "margin-right");
        dimension("vspace", "margin-top");
        dimension("vspace", "margin-bottom");
        break;
    }
    case T_td: case T_th: {
        dimension("width", "width", true);
        dimension("height", "height", true);
        color("bgcolor", "background-color");
        background();
        align(true);
        valign();
        if (e->hasAttr("nowrap")) css += "white-space:nowrap;";
        // cellpadding and border of the table apply to its cells
        for (const Node* p = e->parent; p && p->isElement(); p = p->parent) {
            auto* t = static_cast<const Element*>(p);
            if (!t->is(T_table)) continue;
            if (t->hasAttr("cellpadding")) {
                std::string v = dimensionAttr(t->attrValue("cellpadding"), false);
                if (!v.empty()) css += "padding:" + v + ";";
            }
            int border = 0;
            if (t->hasAttr("border") && (!parseInteger(t->attrValue("border"), &border) || border != 0)) {
                css += "border-width:1px;border-style:inset;";
                Color c;
                if (t->hasAttr("bordercolor") && parseLegacyColor(t->attrValue("bordercolor"), &c)) {
                    char buf[40];
                    snprintf(buf, sizeof buf, "border-color:#%06x;", c.argb & 0xffffff);
                    css += buf;
                }
            }
            break;
        }
        break;
    }
    case T_tr: case T_thead: case T_tbody: case T_tfoot:
        color("bgcolor", "background-color");
        background();
        align(true);
        valign();
        if (e->tag == T_tr) dimension("height", "height");
        break;
    case T_col: case T_colgroup:
        dimension("width", "width");
        break;
    case T_caption:
        if (equalsIgnoreCase(trimSpace(attr("align")), "bottom")) css += "caption-side:bottom;";
        break;
    case T_img: case T_iframe: case T_embed: case T_object: case T_video: case T_canvas:
    case T_input: case T_marquee: {
        dimension("width", "width");
        dimension("height", "height");
        if (e->tag == T_input && !equalsIgnoreCase(attr("type"), "image")) css.clear();
        dimension("hspace", "margin-left");
        dimension("hspace", "margin-right");
        dimension("vspace", "margin-top");
        dimension("vspace", "margin-bottom");
        std::string a = lowerAscii(trimSpace(attr("align")));
        if (a == "left" || a == "right") css += "float:" + a + ";";
        else if (a == "top" || a == "texttop") css += "vertical-align:top;";
        else if (a == "middle" || a == "absmiddle" || a == "center" || a == "abscenter") css += "vertical-align:middle;";
        else if (a == "bottom" || a == "absbottom") css += "vertical-align:baseline;";
        if (e->tag == T_img && e->hasAttr("border")) {
            std::string v = dimensionAttr(attr("border"), false);
            if (!v.empty()) css += "border:" + v + " solid;";
        }
        if (e->tag == T_iframe && (attr("frameborder") == "0" || equalsIgnoreCase(attr("frameborder"), "no")))
            css += "border:none;";
        break;
    }
    case T_hr: {
        std::string a = lowerAscii(trimSpace(attr("align")));
        if (a == "left") css += "margin-left:0;margin-right:auto;";
        else if (a == "right") css += "margin-left:auto;margin-right:0;";
        dimension("width", "width");
        color("color", "color");
        int size;
        if (e->hasAttr("color") || e->hasAttr("noshade")) css += "border-style:solid;";
        if (e->hasAttr("size") && parseInteger(attr("size"), &size) && size > 0) {
            if (e->hasAttr("color") || e->hasAttr("noshade"))
                css += "border-width:" + std::to_string(std::min(size, 2000) / 2.0) + "px;";
            else if (size >= 2)
                css += "height:" + std::to_string(std::min(size, 2000) - 2) + "px;";
            else css += "border-bottom-width:0;";
        }
        break;
    }
    case T_p: case T_h1: case T_h2: case T_h3: case T_h4: case T_h5: case T_h6:
        align(false);
        break;
    case T_div:
        align(true);
        break;
    case T_br: {
        std::string c = lowerAscii(trimSpace(attr("clear")));
        if (c == "left" || c == "right") css += "clear:" + c + ";";
        else if (c == "all" || c == "both") css += "clear:both;";
        break;
    }
    case T_ul: case T_ol: case T_li: {
        std::string t(trimSpace(attr("type")));
        std::string lower = lowerAscii(t);
        if (t == "1") css += "list-style-type:decimal;";
        else if (t == "a") css += "list-style-type:lower-alpha;";
        else if (t == "A") css += "list-style-type:upper-alpha;";
        else if (t == "i") css += "list-style-type:lower-roman;";
        else if (t == "I") css += "list-style-type:upper-roman;";
        else if (lower == "disc" || lower == "circle" || lower == "square" || lower == "none")
            css += "list-style-type:" + lower + ";";
        break;
    }
    case T_pre:
        if (e->hasAttr("wrap")) css += "white-space:pre-wrap;";
        break;
    case T_textarea:
        if (equalsIgnoreCase(attr("wrap"), "off")) css += "white-space:pre;";
        break;
    default:
        break;
    }
    if (!css.empty()) parseStyleAttribute(css, parseContext(baseUrl_), out);
}

static bool visitedThunk(const Element* e, void* data) {
    return static_cast<StyleHost*>(data)->isLinkVisited(e);
}

void StyleEngine::matchRules(const Element* e, std::vector<const RuleRef*>* normal,
                             std::vector<const RuleRef*>* pseudo, uint16_t* stateDeps) {
    MatchContext ctx;
    ctx.target = target_;
    if (host_) {
        ctx.visited = visitedThunk;
        ctx.visitedData = host_;
    }
    auto consider = [&](const std::vector<uint32_t>& bucket) {
        for (uint32_t index : bucket) {
            const RuleRef& rule = rules_[index];
            ctx.steps = 0;
            if (!matchesSelector(*rule.selector, e, ctx)) continue;
            (rule.selector->pseudoElement == PseudoElement::None ? normal : pseudo)->push_back(&rule);
        }
    };
    if (e->id) {
        auto it = byId_.find(e->id);
        if (it != byId_.end()) consider(it->second);
    }
    for (Atom cls : e->classes) {
        auto it = byClass_.find(cls);
        if (it != byClass_.end()) consider(it->second);
    }
    auto it = byTag_.find(e->name);
    if (it != byTag_.end()) consider(it->second);
    consider(universal_);
    *stateDeps = ctx.dependsOnState;
    auto order = [](const RuleRef* a, const RuleRef* b) {
        if (a->userAgent != b->userAgent) return a->userAgent;
        if (a->selector->specificity != b->selector->specificity)
            return a->selector->specificity < b->selector->specificity;
        return a->order < b->order;
    };
    std::sort(normal->begin(), normal->end(), order);
    std::sort(pseudo->begin(), pseudo->end(), order);
    // A rule can match through several of its selectors or buckets.
    normal->erase(std::unique(normal->begin(), normal->end()), normal->end());
}

void StyleEngine::computePseudo(Element* e, PseudoElement which, const ComputedStyle& elementStyle,
                                const std::vector<const RuleRef*>& matched,
                                std::unique_ptr<ComputedStyle>* out) {
    std::vector<const Declaration*> seq, important;
    for (const RuleRef* r : matched) {
        if (r->selector->pseudoElement != which) continue;
        for (const Declaration& d : r->block->decls) (d.important ? important : seq).push_back(&d);
    }
    if (seq.empty() && important.empty()) {
        out->reset();
        return;
    }
    seq.insert(seq.end(), important.begin(), important.end());
    auto s = std::make_unique<ComputedStyle>();
    static_cast<InheritedStyle&>(*s) = elementStyle;
    s->display = Display::Inline;
    cascade(*s, &elementStyle, seq, e);
    finishStyle(*s, &elementStyle, e, true);
    // ::before and ::after exist only with content.
    if ((which == PseudoElement::Before || which == PseudoElement::After) &&
        (!s->content || s->content->value.empty() || s->display == Display::None)) {
        out->reset();
        return;
    }
    *out = std::move(s);
}

void StyleEngine::computeElement(Element* e, const ComputedStyle* parent) {
    if (!e->extra) e->extra = std::make_unique<ElementStyle>();
    ElementStyle* data = styleData(e);
    data->inheritsInlinePaint = false;
    ComputedStyle s;
    if (parent) static_cast<InheritedStyle&>(s) = *parent;
    std::vector<const RuleRef*> matched, pseudo;
    uint16_t deps = 0;
    matchRules(e, &matched, &pseudo, &deps);
    if (!data->hintsParsed) {
        data->hintsParsed = true;
        auto block = std::make_shared<DeclarationBlock>();
        presentationalHints(e, block.get());
        if (!block->decls.empty()) data->hints = block;
    }
    if (!data->inlineStyleParsed) {
        data->inlineStyleParsed = true;
        const std::string* style = e->attr("style");
        if (style && !style->empty()) {
            auto block = std::make_shared<DeclarationBlock>();
            ParseContext ctx = parseContext(baseUrl_);
            parseStyleAttribute(*style, ctx, block.get());
            if (!block->decls.empty()) data->inlineStyle = block;
        }
    }
    // Normal declarations in ascending priority, then the important ones.
    std::vector<const Declaration*> seq, authorImportant, inlineImportant, uaImportant;
    auto addRules = [&](bool ua) {
        for (const RuleRef* r : matched) {
            if (r->userAgent != ua) continue;
            for (const Declaration& d : r->block->decls) {
                if (!d.important) seq.push_back(&d);
                else (ua ? uaImportant : authorImportant).push_back(&d);
            }
        }
    };
    addRules(true);
    if (data->hints)
        for (const Declaration& d : data->hints->decls) seq.push_back(&d);
    addRules(false);
    if (data->inlineStyle)
        for (const Declaration& d : data->inlineStyle->decls) (d.important ? inlineImportant : seq).push_back(&d);
    seq.insert(seq.end(), authorImportant.begin(), authorImportant.end());
    seq.insert(seq.end(), inlineImportant.begin(), inlineImportant.end());
    seq.insert(seq.end(), uaImportant.begin(), uaImportant.end());
    cascade(s, parent, seq, e);
    finishStyle(s, parent, e, false);
    s.stateDependencies = deps;
    if (e->parent && e->parent->type == NodeType::Document) rootFontSize_ = s.fontSize;
    // Pseudo-elements
    computePseudo(e, PseudoElement::Before, s, pseudo, &data->before);
    computePseudo(e, PseudoElement::After, s, pseudo, &data->after);
    computePseudo(e, PseudoElement::Marker, s, pseudo, &data->marker);
    computePseudo(e, PseudoElement::Placeholder, s, pseudo, &data->placeholder);
    for (const auto* p : {data->before.get(), data->after.get(), data->marker.get(), data->placeholder.get()}) {
        s.layoutHash = mix(s.layoutHash, p ? uint64_t(p->layoutHash) + 1 : 0);
        s.paintHash = mix(s.paintHash, p ? uint64_t(p->paintHash) + 1 : 0);
    }
    data->style = std::move(s);
}

bool StyleEngine::refreshPaintAttribute(Element* e) {
    if (!e || !e->extra || styleAttributeRules_ || calcPool_.size() > 4096) return false;
    auto* data = styleData(e);
    // Generated boxes own references to their pseudo styles. A normal
    // layout must discard those boxes before recomputing their styles.
    if (data->before || data->after || data->marker || data->placeholder || !data->inlineStyleParsed)
        return false;
    // These properties normally stay local. Explicit 'inherit' on a
    // child (including a resolved var()) also changes the child's style.
    for (auto* child = e->firstChildElement(); child; child = child->nextElement())
        if (!child->extra || styleData(child)->inheritsInlinePaint) return false;
    auto paintOnly = [](const std::shared_ptr<DeclarationBlock>& block) {
        if (!block) return true;
        for (const auto& d : block->decls) {
            if (d.kind == Declaration::Custom || d.kind == Declaration::Variable) return false;
            if (!inlinePaintProperty(d.prop)) return false;
        }
        return true;
    };
    if (!paintOnly(data->inlineStyle)) return false;
    auto next = std::make_shared<DeclarationBlock>();
    if (auto* text = e->attr("style")) {
        auto context = parseContext(baseUrl_);
        parseStyleAttribute(*text, context, next.get());
    }
    if (!paintOnly(next)) return false;
    auto* parent = e->parentElement();
    bool transformed = bool(data->style.transform);
    auto layoutHash = data->style.layoutHash;
    data->inlineStyle = std::move(next);
    computeElement(e, parent ? styleOf(parent) : nullptr);
    // Adding/removing a transform changes the containing block for
    // positioned descendants, even if dimensions haven't changed.
    return transformed == bool(data->style.transform) && layoutHash == data->style.layoutHash;
}

void StyleEngine::resolveAll() {
    calcPool_.clear();
    styleGeneration_++;
    rootFontSize_ = 16;
    Element* root = doc_->documentElement();
    if (!root) return;
    // The root's own rem units refer to its computed font size: two rounds.
    computeElement(root, nullptr);
    restyleSubtree(root);
}

int StyleEngine::restyleSubtree(Element* root) {
    int change = 0;
    for (Node* n = root; n; n = n->nextInOrder(root)) {
        if (!n->isElement()) continue;
        Element* e = static_cast<Element*>(n);
        const Element* parent = e->parentElement();
        const ComputedStyle* parentStyle = parent ? styleOf(parent) : nullptr;
        bool had = e->extra != nullptr;
        uint32_t oldLayout = had ? styleData(e)->style.layoutHash : 0;
        uint32_t oldPaint = had ? styleData(e)->style.paintHash : 0;
        float oldFont = had ? styleData(e)->style.fontSize : 0;
        computeElement(e, parentStyle);
        const ComputedStyle& s = styleData(e)->style;
        if (!had || s.layoutHash != oldLayout || s.fontSize != oldFont) change |= PF_LAYOUT;
        else if (s.paintHash != oldPaint) change |= 1;
        // Nothing below a display:none element is rendered, but its styles
        // are still computed: they are cheap and keep the walk simple.
    }
    return change;
}

bool StyleEngine::stateMatters(const Element* e, uint16_t state) const {
    if (!(usedStates_ & state)) return false;
    const ComputedStyle* s = styleOf(e);
    if (s && (s->stateDependencies & state)) return true;
    // The element's style did not look at the state, but a selector with the
    // state on an ancestor or sibling compound may: test them with the state
    // assumed on.
    MatchContext ctx;
    ctx.assumeState = state;
    for (const Selector* sel : stateSelectors_) {
        for (size_t i = 0; i < sel->compounds.size(); i++) {
            Selector probe;
            probe.compounds.push_back(sel->compounds[i]);
            probe.compounds[0].combinator = Combinator::None;
            ctx.dependsOnState = 0;
            ctx.steps = 0;
            if (matchesSelector(probe, e, ctx) && (ctx.dependsOnState & state)) return true;
        }
    }
    return false;
}

}  // namespace web
