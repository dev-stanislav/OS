// The box tree and layout.  Geometry is in CSS pixels; a box's x/y are those of
// its border box relative to the border box of its parent box.
#pragma once

#include <gfx/gfx.h>

#include "style.h"

namespace web {

struct Box;
struct ImageResource;
struct FormControl;

// --- Fonts ------------------------------------------------------------------------
struct Font {
    gfx_font* face = nullptr;   // nullptr when the font files are missing
    float size = 16;
    bool slant = false;         // synthesised italic
    float ascent = 12, descent = 4, lineGap = 0, xHeight = 8;
    float spaceWidth = 4;
    float letterSpacing = 0, wordSpacing = 0;
    uint32_t key = 0;           // identifies face + size in the width cache
    float normalLineHeight() const { return ascent + descent + lineGap; }
};

class FontCache {
public:
    // Fonts are read from `directory` (Inter-*.ttf, JetBrainsMono-*.ttf).
    static void setDirectory(const std::string& directory);
    static Font get(const ComputedStyle& style);
    static Font get(FontFamily family, int weight, bool italic, float size);
    // Width of UTF-8 text including letter and word spacing.
    static float width(const Font& font, const char* text, size_t length);
    static void clearWidthCache();
};

// --- Boxes ------------------------------------------------------------------------
enum class BoxType : uint8_t {
    Block,          // block container (also list items, table cells, captions, inline-blocks)
    Inline,         // inline box (span, a, ...)
    Text,           // a run of text of one text node (or generated content)
    LineBreak,      // <br>
    Replaced,       // image, form control, embedded content
    Flex, Grid,
    Table,          // the table grid box
    TableRowGroup, TableRow, TableCell, TableCaption, TableColumnGroup, TableColumn,
    Marker,         // list item marker (outside)
};

enum class ReplacedKind : uint8_t {
    None, Image, Svg, TextInput, Checkbox, Radio, Select, TextArea, Range, Progress, Frame, Media, Color,
};

struct Fragment {       // a piece of inline content on one line
    Box* box;
    float x, y, w, h;   // relative to the border box of the block container
    float baseline;     // from the fragment's top to its baseline (text)
    uint32_t start = 0, length = 0;     // text: byte range in Box::text
    bool first = true, last = true;     // inline box: draws its left / right edge
    bool hyphen = false;                // text broken at a soft hyphen
    bool ellipsis = false;              // text-overflow: text is followed by an ellipsis
    float spacing = 0;                  // justification: extra width of every space
};

struct LineBox {
    float x, y, w, h;   // relative to the border box of the block container
    float baseline;     // from the line's top
    uint32_t firstFragment = 0, fragmentCount = 0;
    bool forcedBreak = false;
};

struct InlineItem {
    enum Type : uint8_t { Text, Open, Close, Atomic, Break, Float, Positioned, Block, Wbr } type;
    Box* box;
};

struct InlineRun {       // consecutive inline-level children of a block container
    Box* first;
    uint32_t itemBegin, itemEnd;
};
struct InlineContent {
    std::vector<InlineItem> items;      // collected once per box tree
    std::vector<InlineRun> runs;
    std::vector<LineBox> lines;         // rebuilt by every layout
    std::vector<Fragment> fragments;
};

struct TableCellInfo {
    int row = 0, column = 0, rowSpan = 1, colSpan = 1;
    // Collapsed borders (border-collapse: collapse): drawn centred on the
    // cell's edges; the cell itself has half of each as its border.
    bool collapsed = false;
    float collapsedWidth[4] = {};
    Color collapsedColor[4];
    BorderStyle collapsedStyle[4] = {};
};
struct BoxData {        // per box data of the table, flex and grid code
    virtual ~BoxData() {}
};

struct Box {
    BoxType type = BoxType::Block;
    ReplacedKind replaced = ReplacedKind::None;
    bool anonymous = false;         // generated box: `style` is owned by the box
    bool inlineLevel = false;       // participates in an inline formatting context
    bool hasInlineContent = false;  // block container with an inline formatting context
    bool isBfcRoot = false;         // establishes a block formatting context
    bool selfCollapsing = false;
    bool isPseudo = false;          // ::before / ::after box (node is the originating element)
    bool intrinsicValid = false;
    bool isScrollContainer = false;
    bool isListItem = false;
    bool continuation = false;
    uint8_t depth = 0;

    Node* node = nullptr;           // element or text node; nullptr for anonymous boxes
    const ComputedStyle* style = nullptr;
    Box* parent = nullptr;
    Box* firstChild = nullptr;
    Box* lastChild = nullptr;
    Box* next = nullptr;
    Box* prev = nullptr;

    float x = 0, y = 0, w = 0, h = 0;
    float margin[4] = {}, padding[4] = {}, border[4] = {};      // top right bottom left
    float marginTopPos = 0, marginTopNeg = 0;                   // collapsed margins that
    float marginBottomPos = 0, marginBottomNeg = 0;             // stick out of the box
    float baseline = 0, lastBaseline = 0;   // first and last line, from the border box top
    bool hasBaseline = false;
    bool textReady = false;         // Text: `text`, `font` and `softBreaks` are computed
    bool collapsibleSpace = false;  // Text: only white space that collapses away between blocks
    float relX = 0, relY = 0;       // offset of relative positioning (already added to x, y)
    std::vector<uint32_t> softBreaks;       // Text: offsets where a soft hyphen or ZWSP was
    float minContent = 0, maxContent = 0;                       // content box, see intrinsicValid
    float scrollWidth = 0, scrollHeight = 0;                    // content extent of a scroll container
    float scrollX = 0, scrollY = 0;
    float staticX = 0, staticY = 0;                             // static position of a positioned box

    std::string text;               // Text: white space processed and transformed
    Font font;                      // Text and Marker
    std::unique_ptr<InlineContent> inlineContent;
    std::unique_ptr<TableCellInfo> cell;
    std::unique_ptr<BoxData> data;
    float gridTop = 0, gridHeight = 0;      // Table: the part below/above the captions
    std::unique_ptr<ComputedStyle> ownStyle;
    ImageResource* image = nullptr;
    FormControl* control = nullptr;
    float intrinsicWidth = 0, intrinsicHeight = 0, intrinsicRatio = 0;     // replaced content
    // The input of the last layout of a box with its own formatting context:
    // the same input gives the same result and is not computed twice.
    float cacheAvail = 0, cacheForceW = 0, cacheForceH = 0, cacheCbH = 0;
    bool cacheShrink = false;
    uint32_t cacheGeneration = 0;
    std::vector<Box*> positioned;   // absolutely positioned descendants this box contains
    Box* inlineContainingBlock = nullptr;   // positioned inline box that is the containing block

    Element* element() const { return node && node->isElement() ? static_cast<Element*>(node) : nullptr; }
    bool isBlockLevel() const { return !inlineLevel; }
    bool isTablePart() const { return type >= BoxType::TableRowGroup && type <= BoxType::TableColumn; }
    float contentWidth() const { return w - padding[1] - padding[3] - border[1] - border[3]; }
    float contentHeight() const { return h - padding[0] - padding[2] - border[0] - border[2]; }
    float contentLeft() const { return border[3] + padding[3]; }
    float contentTop() const { return border[0] + padding[0]; }
    float marginBoxWidth() const { return w + margin[1] + margin[3]; }
    float marginBoxHeight() const { return h + margin[0] + margin[2]; }
};

// Callbacks into the page for things layout cannot know by itself.
struct LayoutHost {
    virtual ~LayoutHost() {}
    virtual ImageResource* imageFor(Element*) { return nullptr; }
    virtual bool imageSize(ImageResource*, float* width, float* height) { return false; }
    virtual FormControl* controlFor(Element*) { return nullptr; }
    // Label of a control (button text, selected option), intrinsic sizes.
    virtual std::string controlLabel(Element*) { return std::string(); }
    virtual float controlIntrinsicWidth(Element*, const Font&) { return 0; }
    virtual bool isDetailsOpen(Element*) { return true; }
};

class LayoutTree {
public:
    LayoutTree(StyleEngine* engine, LayoutHost* host);
    ~LayoutTree();
    // Builds the box tree from the styled document (dropping an old one).
    void build();
    // Lays out for a viewport in CSS pixels.
    void layout(float viewportWidth, float viewportHeight);
    Box* root() const { return root_; }
    float documentWidth() const { return docWidth_; }
    float documentHeight() const { return docHeight_; }
    float viewportWidth() const { return viewportW_; }
    float viewportHeight() const { return viewportH_; }
    StyleEngine* engine() const { return engine_; }
    LayoutHost* host() const { return host_; }
    Box* boxFor(const Element* e) const;
    size_t boxCount() const { return boxes_.size(); }
    // Position of a box's border box in document coordinates (ignoring scroll
    // offsets of scroll containers when `withScroll` is false).
    void absolutePosition(const Box* box, float* x, float* y, bool withScroll = false) const;
    // Union of the border boxes of an element's fragments in document
    // coordinates (what getBoundingClientRect reports at scroll 0).
    bool elementRect(const Element* e, float* x, float* y, float* w, float* h) const;
    Box* newBox(BoxType type);

private:
    void destroy();
    StyleEngine* engine_;
    LayoutHost* host_;
    Box* root_ = nullptr;
    std::vector<Box*> boxes_;
    float viewportW_ = 800, viewportH_ = 600, docWidth_ = 0, docHeight_ = 0;
    uint32_t generation_ = 0;
};

// Limits
constexpr int kMaxBoxDepth = 250;
constexpr size_t kMaxBoxes = 4000000;

}  // namespace web
