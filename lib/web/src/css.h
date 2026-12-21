// CSS: tokens, selectors, declarations and style sheets.
#pragma once

#include <memory>

#include "dom.h"

namespace web {

// --- Tokens (CSS Syntax Module Level 3) ---------------------------------------
struct CssToken {
    enum Type : uint8_t {
        Ident, Function, AtKeyword, Hash, String, BadString, Url, BadUrl, Delim, Number,
        Percentage, Dimension, Whitespace, CDO, CDC, Colon, Semicolon, Comma, LBracket,
        RBracket, LParen, RParen, LBrace, RBrace, Eof,
    } type = Eof;
    char delim = 0;
    bool isId = false;          // Hash: a valid identifier
    bool isInteger = false;     // Number/Dimension
    bool hasSign = false;       // number written with + or -
    double number = 0;
    std::string text;           // name, string, url, hash or unit (units in lower case)
    bool isIdent(sv name) const { return type == Ident && equalsIgnoreCase(text, name); }
    bool isFunction(sv name) const { return type == Function && equalsIgnoreCase(text, name); }
    bool isDelim(char c) const { return type == Delim && delim == c; }
};
std::vector<CssToken> tokenizeCss(sv text);
// Compact text form of tokens (white space only where the source had some).
std::string serializeTokens(const CssToken* begin, const CssToken* end);
// Index of the token that closes the bracket or function opened at `open`
// (`end` when it is not closed).
const CssToken* matchingClose(const CssToken* open, const CssToken* end);

// --- Values ----------------------------------------------------------------------
enum class Unit : uint8_t {
    Px, Em, Rem, Ex, Ch, Vw, Vh, Vmin, Vmax, Percent, Number, Fr,
};

// A computed length.  `Calc` refers to an expression kept by the style engine.
struct Length {
    enum Kind : uint8_t { Auto, Px, Percent, Calc, None, MinContent, MaxContent, FitContent, Normal };
    float v = 0;
    Kind kind = Auto;
    static Length px(float v) { return {v, Px}; }
    static Length percent(float v) { return {v, Percent}; }
    bool isAuto() const { return kind == Auto; }
    bool isFixed() const { return kind == Px; }
    bool isZero() const { return kind == Px && v == 0; }
    // True when the value depends on the containing block.
    bool hasPercent() const { return kind == Percent || kind == Calc; }
    bool operator==(const Length& o) const { return kind == o.kind && v == o.v; }
};

struct Color {
    uint32_t argb = 0;          // 0xAARRGGBB, not premultiplied
    bool current = false;       // currentColor, resolved at the end of the cascade
    static Color rgb(uint32_t v) { return {0xff000000u | v, false}; }
    uint8_t a() const { return uint8_t(argb >> 24); }
    bool operator==(const Color& o) const { return argb == o.argb && current == o.current; }
};

struct CalcNode {
    enum Op : uint8_t { Value, Add, Sub, Mul, Div, Min, Max, Clamp } op = Value;
    float value = 0;
    Unit unit = Unit::Number;
    std::vector<CalcNode> args;
};

struct RefValue {               // base of the structured values of declarations
    virtual ~RefValue() {}
};
template <typename T>
struct Ref : RefValue {
    T value;
    explicit Ref(T v) : value(std::move(v)) {}
};

// --- Selectors ---------------------------------------------------------------------
enum class Pseudo : uint8_t {
    None, Hover, Active, Focus, FocusVisible, FocusWithin, Link, Visited, AnyLink, FirstChild,
    LastChild, OnlyChild, FirstOfType, LastOfType, OnlyOfType, NthChild, NthLastChild,
    NthOfType, NthLastOfType, Not, Is, Where, Has, Root, Empty, Checked, Disabled, Enabled,
    Required, Optional, ReadOnly, ReadWrite, Target, Lang, PlaceholderShown, Open, Default,
    Indeterminate, Never,
};
enum class PseudoElement : uint8_t { None, Before, After, Marker, Placeholder, Selection, Unsupported };
enum class Combinator : uint8_t { None, Descendant, Child, NextSibling, LaterSibling };

struct Selector;
struct SimpleSelector {
    enum Kind : uint8_t { Type, Universal, Id, Class, Attribute, PseudoClass } kind = Universal;
    Pseudo pseudo = Pseudo::None;
    char attrOp = 0;            // 0 exists, '=' '~' '|' '^' '$' '*'
    bool attrIgnoreCase = false;
    Atom name = nullptr;        // tag (lower case), id, class or attribute name
    std::string value;          // attribute value or :lang argument
    int a = 0, b = 0;           // an+b
    std::shared_ptr<std::vector<Selector>> args;    // :not, :is, :where, :has, "of S"
};
struct CompoundSelector {
    std::vector<SimpleSelector> simples;
    Combinator combinator = Combinator::None;   // relation to the compound on its left
};
struct Selector {
    std::vector<CompoundSelector> compounds;    // right to left: [0] is the subject
    uint32_t specificity = 0;                   // id << 16 | class << 8 | type
    PseudoElement pseudoElement = PseudoElement::None;
};

// Parses a selector list.  With `forgiving`, invalid selectors are dropped
// instead of invalidating the list.  False: the whole list is invalid.
bool parseSelectorList(const CssToken* begin, const CssToken* end, AtomTable& atoms,
                       std::vector<Selector>* out, bool forgiving = false, int depth = 0);

struct MatchContext {
    const Element* scope = nullptr;     // anchor of a :has() argument
    const Element* target = nullptr;    // the element addressed by the URL fragment
    bool (*visited)(const Element*, void*) = nullptr;
    void* visitedData = nullptr;
    // Dynamic state (ElementState bits) that selectors looked at.
    mutable uint16_t dependsOnState = 0;
    // Work budget: selectors that backtrack too much stop matching.
    mutable int steps = 0;
    // When set, the state bits in `ignoreState` are treated as matching (used
    // to find out whether a state change can affect an element).
    uint16_t assumeState = 0;
};
bool matchesSelector(const Selector& sel, const Element* e, const MatchContext& ctx);

// --- Declarations ------------------------------------------------------------------
enum PropId : uint16_t;

struct Declaration {
    enum Kind : uint8_t {
        Keyword, Len, Number, ColorValue, Reference, Inherit, Initial, Unset,
        // Unparsed tokens containing var(); `prop` may be a shorthand.
        Variable,
        // A custom property: `name` and its token text.
        Custom,
    };
    PropId prop;
    Kind kind = Keyword;
    bool important = false;
    Unit unit = Unit::Px;       // for Len
    Length::Kind lengthKind = Length::Px;
    int keyword = 0;
    float number = 0;
    Color color;
    Atom name = nullptr;        // Custom
    // Structured value; CalcNode for Len with calc(); the tokens of Variable
    // and Custom declarations.
    std::shared_ptr<RefValue> ref;
};
// Tokens of a custom property, or of a value that can only be parsed when the
// element is known (var(), or font-relative lengths inside structured values).
struct TokenList : RefValue {
    std::vector<CssToken> value;
    // The declarations of the last parse and what they were parsed for.
    uint64_t cacheKey = 0;
    std::vector<Declaration> cached;
    std::string baseUrl;
    explicit TokenList(std::vector<CssToken> v) : value(std::move(v)) {}
};

struct DeclarationBlock {
    std::vector<Declaration> decls;
};

// Turns lengths into computed lengths while parsing for a known element.
struct LengthResolver {
    virtual ~LengthResolver() {}
    virtual float toPx(float value, Unit unit) const = 0;
    virtual Length fromCalc(const CalcNode& node) const = 0;
};
struct ParseContext {
    AtomTable* atoms = nullptr;
    std::string baseUrl;        // resolves url() in this sheet
    bool quirks = false;        // unitless lengths, hash-less colours
    // Without a resolver, values whose structure contains font- or viewport-
    // relative lengths are kept as tokens and parsed again per element.
    const LengthResolver* resolver = nullptr;
};
// Parses "name: value; ..." (a style attribute or a rule body).
void parseDeclarations(const CssToken* begin, const CssToken* end, const ParseContext& ctx,
                       DeclarationBlock* out);
void parseStyleAttribute(sv text, const ParseContext& ctx, DeclarationBlock* out);
// Parses the value of one property (shorthands expand); false when invalid.
bool parsePropertyValue(PropId prop, const CssToken* begin, const CssToken* end,
                        const ParseContext& ctx, bool important, std::vector<Declaration>* out);
PropId propertyFromName(sv lowerName);          // P_UNKNOWN when unsupported
const char* propertyName(PropId id);

// --- Media queries -------------------------------------------------------------------
struct MediaFeature {
    enum Kind : uint8_t {
        Width, Height, AspectRatio, Orientation, ColorScheme, ReducedMotion, Hover, Pointer,
        Resolution, Color, Unknown,
    } kind = Unknown;
    enum Cmp : uint8_t { Eq, Min, Max, Lt, Gt, Bool } cmp = Bool;
    float value = 0;            // px, ratio or dppx
    int keyword = 0;            // orientation: 1 landscape; scheme: 1 dark; motion: 1 reduce ...
};
struct MediaCondition {
    enum Op : uint8_t { Feature, Not, And, Or } op = Feature;
    MediaFeature feature;
    std::vector<MediaCondition> children;
};
struct MediaQuery {
    bool negated = false;
    enum Type : uint8_t { All, Screen, Print, UnknownType } type = All;
    bool hasCondition = false;
    MediaCondition condition;
};
struct MediaList {
    std::vector<MediaQuery> queries;    // empty = always
};
struct MediaEnvironment {
    float width = 800, height = 600;    // CSS px
    bool dark = false, reducedMotion = false, print = false;
    float resolution = 1;               // dppx
};
MediaList parseMediaList(const CssToken* begin, const CssToken* end);
MediaList parseMediaList(sv text);
bool mediaMatches(const MediaList& list, const MediaEnvironment& env);

// --- Style sheets -------------------------------------------------------------------
struct StyleRule {
    std::vector<Selector> selectors;
    std::shared_ptr<DeclarationBlock> block;
    std::vector<uint32_t> media;        // indices into Stylesheet::mediaLists, all must match
};
struct ImportRule {
    std::string url;
    MediaList media;
    std::shared_ptr<struct Stylesheet> sheet;   // set when loaded
};
struct FontFaceRule {
    std::string family, url;
    int weight = 400;
    bool italic = false;
};
struct Stylesheet {
    std::vector<StyleRule> rules;
    std::vector<ImportRule> imports;
    std::vector<MediaList> mediaLists;
    std::vector<FontFaceRule> fontFaces;
    MediaList media;                    // of the <link>/<style> element or @import
    std::string baseUrl;
    bool userAgent = false;
    size_t ruleCount() const { return rules.size(); }
};
std::shared_ptr<Stylesheet> parseStylesheet(sv text, const ParseContext& ctx);

// Guards against hostile input.
constexpr size_t kMaxCssTokens = 4000000;
constexpr size_t kMaxSelectorCompounds = 64;
constexpr int kMaxCssNesting = 32;

}  // namespace web
