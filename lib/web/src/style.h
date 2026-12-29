// Computed style, the property table and the cascade.
#pragma once

#include <map>

#include "css.h"

namespace web {

// --- Keyword values --------------------------------------------------------------
enum class Display : uint8_t {
    None, Block, Inline, InlineBlock, ListItem, Flex, InlineFlex, Grid, InlineGrid, Table,
    InlineTable, TableRowGroup, TableHeaderGroup, TableFooterGroup, TableRow, TableCell,
    TableColumn, TableColumnGroup, TableCaption, Contents, FlowRoot,
};
enum class Position : uint8_t { Static, Relative, Absolute, Fixed, Sticky };
enum class Float : uint8_t { None, Left, Right };
enum class Clear : uint8_t { None, Left, Right, Both };
enum class Overflow : uint8_t { Visible, Hidden, Scroll, Auto, Clip };
enum class BoxSizing : uint8_t { ContentBox, BorderBox };
enum class TextAlign : uint8_t { Start, Left, Right, Center, Justify, End, BlockLeft, BlockCenter, BlockRight };
enum class VAlign : uint8_t { Baseline, Sub, Super, Top, TextTop, Middle, Bottom, TextBottom, Length };
enum class WhiteSpace : uint8_t { Normal, Nowrap, Pre, PreWrap, PreLine, BreakSpaces };
enum class WordBreak : uint8_t { Normal, BreakAll, KeepAll, BreakWord };
enum class OverflowWrap : uint8_t { Normal, BreakWord, Anywhere };
enum class TextTransform : uint8_t { None, Uppercase, Lowercase, Capitalize };
enum class Visibility : uint8_t { Visible, Hidden, Collapse };
enum class BorderStyle : uint8_t { None, Hidden, Solid, Dashed, Dotted, Double, Groove, Ridge, Inset, Outset };
enum class ListType : uint8_t {
    Disc, Circle, Square, Decimal, DecimalLeadingZero, LowerAlpha, UpperAlpha, LowerRoman,
    UpperRoman, LowerGreek, None, DisclosureOpen, DisclosureClosed,
};
enum class Cursor : uint8_t {
    Auto, Default, Pointer, Text, Wait, Progress, Crosshair, Move, NotAllowed, Grab, Grabbing,
    EwResize, NsResize, NeswResize, NwseResize, Help, ZoomIn, ZoomOut, None,
};
enum class FlexDirection : uint8_t { Row, RowReverse, Column, ColumnReverse };
enum class FlexWrap : uint8_t { Nowrap, Wrap, WrapReverse };
// One enum for justify-content, align-items, align-self, align-content, ...
enum class Align : uint8_t {
    Auto, Normal, Stretch, Start, End, Center, FlexStart, FlexEnd, Baseline, SpaceBetween,
    SpaceAround, SpaceEvenly, Left, Right,
};
enum class ObjectFit : uint8_t { Fill, Contain, Cover, None, ScaleDown };
enum class FontFamily : uint8_t { Sans, Mono };
enum TextDecoration : uint8_t { TD_UNDERLINE = 1, TD_OVERLINE = 2, TD_LINE_THROUGH = 4 };
enum class DecorationStyle : uint8_t { Solid, Double, Dotted, Dashed, Wavy };

// --- Structured values -------------------------------------------------------------
struct GradientStop {
    Color color;
    Length position;            // Auto = not given
};
struct Gradient {
    enum Kind : uint8_t { Linear, Radial, Conic } kind = Linear;
    bool repeating = false;
    // linear
    float angle = 180;          // degrees, CSS convention (0 = to top)
    int8_t toX = 0, toY = 0;    // "to right bottom": signs; (0,0) = use angle
    // radial / conic
    bool circle = false;
    uint8_t extent = 3;         // 0 closest-side, 1 closest-corner, 2 farthest-side, 3 farthest-corner
    bool explicitSize = false;
    Length sizeX, sizeY;
    Length centerX = Length::percent(50), centerY = Length::percent(50);
    std::vector<GradientStop> stops;
};
struct BgImage {
    enum Kind : uint8_t { None, Url, GradientImage } kind = None;
    std::string url;            // absolute
    std::shared_ptr<Gradient> gradient;
};
struct BgSize {
    enum Kind : uint8_t { Auto, Cover, Contain, Explicit } kind = Auto;
    Length w, h;                // Auto allowed
};
enum class BgRepeat : uint8_t { Repeat, NoRepeat, Space, Round };
enum class BgBox : uint8_t { BorderBox, PaddingBox, ContentBox, Text };
struct BgLayer {
    BgImage image;
    Length x = Length::percent(0), y = Length::percent(0);
    bool fromRight = false, fromBottom = false;     // offsets measured from the far edge
    BgSize size;
    BgRepeat repeatX = BgRepeat::Repeat, repeatY = BgRepeat::Repeat;
    BgBox origin = BgBox::PaddingBox, clip = BgBox::BorderBox;
    bool fixed = false;
};
struct Background {
    // Longhands are lists; layers are formed by repeating shorter lists.
    std::vector<BgImage> images;
    std::vector<BgLayer> positions;     // only x, y, fromRight, fromBottom used
    std::vector<BgSize> sizes;
    std::vector<std::pair<BgRepeat, BgRepeat>> repeats;
    std::vector<BgBox> origins, clips;
    std::vector<bool> fixed;
    std::vector<BgLayer> layers() const;
};
struct Shadow {
    float x = 0, y = 0, blur = 0, spread = 0;
    Color color{0, true};
    bool inset = false;
};
struct TransformOp {
    enum Kind : uint8_t { Translate, Scale, Rotate, Skew, Matrix } kind = Translate;
    Length x = Length::px(0), y = Length::px(0);    // translate (percent of the box)
    float a = 1, b = 0, c = 0, d = 1, e = 0, f = 0; // scale: a, d; rotate: a = degrees; skew: a, b
};
struct ContentItem {
    enum Kind : uint8_t { Text, Counter, Counters, OpenQuote, CloseQuote, Attr, Image } kind = Text;
    std::string text;           // string, counter name, attribute name or url
    std::string separator;      // counters()
    ListType style = ListType::Decimal;
};
struct CounterOp {
    Atom name;
    int value;
};
struct GridTrack {
    enum Kind : uint8_t { Fixed, Fr, Auto, MinContent, MaxContent, FitContent } minKind = Auto, maxKind = Auto;
    Length min, max;            // Fixed: length/percent; Fr: v = factor
};
struct GridTemplate {
    std::vector<GridTrack> tracks;                  // repeat() expanded
    // auto-fill / auto-fit: tracks[autoStart, autoStart + autoCount) repeat
    int autoStart = -1, autoCount = 0;
    bool autoFit = false;
    std::vector<std::pair<std::string, int>> lineNames;     // name, line index (0-based)
};
struct GridLine {
    enum Kind : uint8_t { Auto, Line, Span, Name } kind = Auto;
    int value = 0;
    std::string name;
};
struct GridStyle {
    GridTemplate columns, rows;
    std::vector<GridTrack> autoColumns, autoRows;
    std::vector<std::vector<std::string>> areas;
    bool autoFlowColumn = false, autoFlowDense = false;
    GridLine columnStart, columnEnd, rowStart, rowEnd;
};
using VarMap = std::map<Atom, std::shared_ptr<TokenList>>;

// --- Computed style ------------------------------------------------------------------
struct InheritedStyle {
    Color color = Color::rgb(0);
    float fontSize = 16;
    uint16_t fontWeight = 400;
    bool italic = false;
    FontFamily fontFamily = FontFamily::Sans;
    // Keyword font sizes (index + 1, 0 = a length) shrink in a font-family
    // that is exactly "monospace", as in other browsers.
    uint8_t fontSizeKeyword = 4;
    bool monospaceGeneric = false;
    Length lineHeight{0, Length::Normal};   // Normal, Number (kind None: v = factor) or Px
    float letterSpacing = 0, wordSpacing = 0;
    TextAlign textAlign = TextAlign::Start;
    Length textIndent = Length::px(0);
    TextTransform textTransform = TextTransform::None;
    WhiteSpace whiteSpace = WhiteSpace::Normal;
    WordBreak wordBreak = WordBreak::Normal;
    OverflowWrap overflowWrap = OverflowWrap::Normal;
    Visibility visibility = Visibility::Visible;
    Cursor cursor = Cursor::Auto;
    ListType listStyleType = ListType::Disc;
    bool listStyleInside = false;
    bool borderCollapse = false;
    bool captionBottom = false;
    bool emptyCellsHide = false;
    bool rtl = false;
    bool pointerEventsNone = false;
    bool userSelectNone = false;
    bool smallCaps = false;
    float borderSpacingX = 0, borderSpacingY = 0;
    float tabSize = 8;
    Color accentColor{0, true};         // current = auto
    std::shared_ptr<Ref<std::string>> listStyleImage;
    std::shared_ptr<Ref<std::vector<Shadow>>> textShadow;
    std::shared_ptr<VarMap> vars;
    // Decorations of ancestors that are drawn through this box's text.
    uint8_t inheritedDecorations = 0;
    Color inheritedDecorationColor{0, true};
};

struct BoxStyle {
    Display display = Display::Inline;
    Position position = Position::Static;
    Float floating = Float::None;
    Clear clear = Clear::None;
    Overflow overflowX = Overflow::Visible, overflowY = Overflow::Visible;
    BoxSizing boxSizing = BoxSizing::ContentBox;
    VAlign verticalAlign = VAlign::Baseline;
    Length verticalAlignLength = Length::px(0);
    bool tableLayoutFixed = false;
    bool textOverflowEllipsis = false;
    bool isolate = false;
    bool appearanceNone = false;
    bool zAuto = true;
    int zIndex = 0;
    Length width, height, minWidth, minHeight;
    Length maxWidth{0, Length::None}, maxHeight{0, Length::None};
    Length top, right, bottom, left;
    Length margin[4] = {Length::px(0), Length::px(0), Length::px(0), Length::px(0)};
    Length padding[4] = {Length::px(0), Length::px(0), Length::px(0), Length::px(0)};
    float borderWidth[4] = {3, 3, 3, 3};        // used value is 0 when the style is none
    BorderStyle borderStyle[4] = {};
    Color borderColor[4] = {{0, true}, {0, true}, {0, true}, {0, true}};
    Length radius[4] = {Length::px(0), Length::px(0), Length::px(0), Length::px(0)};   // tl tr br bl
    Color backgroundColor{0, false};
    std::shared_ptr<Ref<Background>> background;
    float opacity = 1;
    std::shared_ptr<Ref<std::vector<Shadow>>> boxShadow;
    float outlineWidth = 3, outlineOffset = 0;
    BorderStyle outlineStyle = BorderStyle::None;
    Color outlineColor{0, true};
    uint8_t textDecoration = 0;
    DecorationStyle textDecorationStyle = DecorationStyle::Solid;
    Color textDecorationColor{0, true};
    std::shared_ptr<Ref<std::vector<TransformOp>>> transform;
    Length transformOriginX = Length::percent(50), transformOriginY = Length::percent(50);
    // content: nullptr = normal; an empty list = none
    std::shared_ptr<Ref<std::vector<ContentItem>>> content;
    std::shared_ptr<Ref<std::vector<CounterOp>>> counterReset, counterIncrement, counterSet;
    FlexDirection flexDirection = FlexDirection::Row;
    FlexWrap flexWrap = FlexWrap::Nowrap;
    float flexGrow = 0, flexShrink = 1;
    Length flexBasis;
    Align justifyContent = Align::Normal, alignItems = Align::Normal, alignSelf = Align::Auto;
    Align alignContent = Align::Normal, justifyItems = Align::Normal, justifySelf = Align::Auto;
    int order = 0;
    Length rowGap{0, Length::Normal}, columnGap{0, Length::Normal};
    std::shared_ptr<Ref<GridStyle>> grid;
    float aspectRatio = 0;      // width / height; 0 = auto
    ObjectFit objectFit = ObjectFit::Fill;
    Length objectPositionX = Length::percent(50), objectPositionY = Length::percent(50);
};

struct ComputedStyle : InheritedStyle, BoxStyle {
    // Hashes of the declarations that formed this style: equal hashes mean
    // nothing that affects layout (or painting) changed.
    uint32_t layoutHash = 0, paintHash = 0;
    // The state this style depends on (ElementState bits).
    uint16_t stateDependencies = 0;

    float usedBorder(int side) const {
        return borderStyle[side] == BorderStyle::None || borderStyle[side] == BorderStyle::Hidden
                   ? 0 : borderWidth[side];
    }
    float usedOutline() const { return outlineStyle == BorderStyle::None ? 0 : outlineWidth; }
    bool isPositioned() const { return position != Position::Static; }
    bool isOutOfFlow() const { return position == Position::Absolute || position == Position::Fixed; }
    bool isFloating() const { return floating != Float::None && !isOutOfFlow(); }
    bool clipsOverflow() const { return overflowX != Overflow::Visible || overflowY != Overflow::Visible; }
    bool preservesNewlines() const {
        return whiteSpace == WhiteSpace::Pre || whiteSpace == WhiteSpace::PreWrap ||
               whiteSpace == WhiteSpace::PreLine || whiteSpace == WhiteSpace::BreakSpaces;
    }
    bool preservesSpaces() const {
        return whiteSpace == WhiteSpace::Pre || whiteSpace == WhiteSpace::PreWrap ||
               whiteSpace == WhiteSpace::BreakSpaces;
    }
    bool wraps() const { return whiteSpace != WhiteSpace::Nowrap && whiteSpace != WhiteSpace::Pre; }
    bool createsStackingContext() const {
        return (isPositioned() && !zAuto) || opacity < 1 || transform || isolate ||
               position == Position::Fixed || position == Position::Sticky;
    }
    const GridStyle& gridStyle() const;
};

enum PropId : uint16_t {
#define P(id, name, member, flags) P_##id,
#include "properties.inc"
#undef P
    P_LONGHAND_COUNT,
    // shorthands
    P_margin = P_LONGHAND_COUNT, P_padding, P_border, P_border_top, P_border_right,
    P_border_bottom, P_border_left, P_border_width, P_border_style, P_border_color,
    P_border_radius, P_background, P_font, P_list_style, P_outline, P_overflow,
    P_text_decoration, P_flex, P_flex_flow, P_gap, P_grid_column, P_grid_row, P_grid_area,
    P_grid_template, P_inset, P_place_items, P_place_content, P_place_self, P_margin_inline,
    P_margin_block, P_padding_inline, P_padding_block, P_inset_inline, P_inset_block,
    P_border_inline, P_border_block, P_background_position_x, P_background_position_y,
    P_white_space_collapse, P_text_wrap, P_all, P_ignored,
    P_UNKNOWN,
};
enum PropFlags : uint8_t {
    PF_INHERITED = 1,
    PF_EARLY = 2,       // applied before the properties that use em or currentColor
    PF_LAYOUT = 4,      // a change needs a new layout (otherwise only a repaint)
};
uint8_t propertyFlags(PropId id);

// --- Style resolution -----------------------------------------------------------------
struct CalcExpr {       // a calc() tree whose leaves are px + percent
    CalcNode::Op op = CalcNode::Value;
    float px = 0, percent = 0;
    std::vector<CalcExpr> args;
};

struct StyleHost {      // what the cascade needs to know from the page
    virtual ~StyleHost() {}
    virtual bool isLinkVisited(const Element*) const { return false; }
};

struct ElementStyle : ElementExtra {    // attached to Element::extra by the engine
    ComputedStyle style;
    std::unique_ptr<ComputedStyle> before, after, marker, placeholder;
    std::shared_ptr<DeclarationBlock> inlineStyle;      // parsed style attribute
    std::shared_ptr<DeclarationBlock> hints;            // presentational attributes
    bool inlineStyleParsed = false, hintsParsed = false;
    bool inheritsInlinePaint = false;
    void* box = nullptr;                // primary layout box (layout.h)
    std::unique_ptr<ElementExtra> control;      // form control state (forms.h)
};
inline ElementStyle* styleData(const Element* e) {
    return static_cast<ElementStyle*>(e->extra.get());
}
inline const ComputedStyle* styleOf(const Element* e) {
    return e->extra ? &styleData(e)->style : nullptr;
}

class StyleEngine {
public:
    explicit StyleEngine(Document* doc);
    Document* document() const { return doc_; }
    void setEnvironment(const MediaEnvironment& env);   // viewport in CSS px, colour scheme
    const MediaEnvironment& environment() const { return env_; }
    void setHost(StyleHost* host) { host_ = host; }
    void setTarget(const Element* target) { target_ = target; }
    // The document's base URL (style attributes, background attributes).
    void setBaseUrl(const std::string& url) { baseUrl_ = url; }
    // The page declared <meta name="color-scheme" content="... dark ...">.
    void setSupportsDark(bool supports) { pageSupportsDark_ = supports; }
    bool usesDarkScheme() const { return env_.dark && pageSupportsDark_; }

    // Author sheets in document order.  Call rebuild() after changing them or
    // after an @import finished loading.
    void clearSheets();
    void addSheet(std::shared_ptr<Stylesheet> sheet);
    void rebuild();
    ParseContext parseContext(const std::string& baseUrl) const;

    // Computes the style of every element (again).
    void resolveAll();
    // Recomputes the styles of a subtree; returns PF_LAYOUT when layout is
    // affected, 1 when only painting is, 0 when nothing changed.
    int restyleSubtree(Element* root);
    // Recompute an inline paint-only edit in place when no other box can
    // depend on it. False asks the caller for a normal style/layout pass.
    bool refreshPaintAttribute(Element* element);
    // True when some selector tests `state` (ES_HOVER, ...) so that a change
    // of that state on `e` can alter styles.
    bool stateMatters(const Element* e, uint16_t state) const;
    bool usesSiblingCombinators() const { return siblingRules_; }

    float resolve(const Length& l, float base) const;   // Auto/None/Normal give 0
    const ComputedStyle& initialStyle() const { return initial_; }
    // Style for an anonymous box: inherits from `parent`, everything else initial.
    ComputedStyle anonymousStyle(const ComputedStyle& parent, Display display) const;
    size_t ruleCount() const { return rules_.size(); }
    bool selectionColors(Color* background, Color* text) const;

private:
    struct RuleRef {
        const Selector* selector;
        const DeclarationBlock* block;
        uint32_t order;
        bool userAgent;
    };
    void collectSheet(const std::shared_ptr<Stylesheet>& sheet, bool ua, int depth);
    void addRule(const StyleRule& rule, bool ua);
    void computeElement(Element* e, const ComputedStyle* parent);
    void computePseudo(Element* e, PseudoElement which, const ComputedStyle& elementStyle,
                       const std::vector<const RuleRef*>& matched, std::unique_ptr<ComputedStyle>* out);
    void matchRules(const Element* e, std::vector<const RuleRef*>* normal,
                    std::vector<const RuleRef*>* pseudo, uint16_t* stateDeps);
    void cascade(ComputedStyle& style, const ComputedStyle* parent,
                 std::vector<const Declaration*>& decls, const Element* e);
    void applyDeclaration(ComputedStyle& s, const ComputedStyle* parent, const Declaration& d,
                          const Element* e);
    void applyVariable(ComputedStyle& s, const ComputedStyle* parent, const Declaration& d,
                       const Element* e, int pass);
    bool substitute(const std::vector<CssToken>& in, const VarMap* vars, std::vector<CssToken>* out,
                    int depth) const;
    void presentationalHints(const Element* e, DeclarationBlock* out) const;
    Length computeLength(const Declaration& d, const ComputedStyle& s, float emBase) const;
    float evalCalc(const CalcExpr& e, float base, int depth = 0) const;
    void finishStyle(ComputedStyle& s, const ComputedStyle* parent, const Element* e, bool pseudo);

    Document* doc_;
    StyleHost* host_ = nullptr;
    const Element* target_ = nullptr;
    MediaEnvironment env_;
    std::shared_ptr<Stylesheet> uaSheet_;
    std::shared_ptr<Stylesheet> extraSheets_[2];    // quirks, dark
    bool pageSupportsDark_ = false;
    std::string baseUrl_;
    uint32_t styleGeneration_ = 0;
    std::vector<std::shared_ptr<Stylesheet>> sheets_;
    std::vector<RuleRef> rules_;
    // Buckets by the rightmost compound: id, class, tag, other.
    std::unordered_map<Atom, std::vector<uint32_t>> byId_, byClass_, byTag_;
    std::vector<uint32_t> universal_;
    std::vector<const Selector*> stateSelectors_;
    bool siblingRules_ = false;
    bool styleAttributeRules_ = false;
    uint16_t usedStates_ = 0;
    ComputedStyle initial_;
    float rootFontSize_ = 16;
    mutable std::vector<CalcExpr> calcPool_;
    std::vector<const Selector*> selectionRules_;
    Color selectionBg_{0, true}, selectionFg_{0, true};
    bool hasSelectionColors_ = false;
};

// Parsing helpers shared with the HTML attribute mapping.
bool parseColor(sv text, Color* out, bool quirks = false);
bool parseLegacyColor(sv text, Color* out);     // <font color>, bgcolor
const char* userAgentStylesheet();

}  // namespace web
