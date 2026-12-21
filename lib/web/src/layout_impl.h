// Internal interfaces of the layout code.
#pragma once

#include <algorithm>
#include <cmath>

#include "layout.h"

namespace web {

struct FloatRect {
    float x, y, w, h;   // margin box in the coordinates of the BFC root's border box
    bool left;
};

struct FloatContext {
    std::vector<FloatRect> floats;
    // Narrows [*left, *right] by the floats that intersect [y, y + h).
    void band(float y, float h, float* left, float* right) const;
    float clearY(Clear c) const;        // lowest bottom of the floats on that side (or -1e9)
    float nextBottom(float y) const;    // smallest float bottom above y, or y when there is none
    float bottom() const;
    float lastTop() const;              // floats may not be placed above earlier ones
};

struct LayoutInput {
    float availWidth = 0;       // width of the containing block
    float cbHeight = -1;        // its height when definite, else -1
    float forceWidth = -1;      // border box sizes imposed by the parent (flex, grid, table)
    float forceHeight = -1;
    bool shrinkToFit = false;   // width: auto means fit-content instead of fill
    FloatContext* floats = nullptr;     // floats of the enclosing block formatting context
    float bfcX = 0, bfcY = 0;   // the box's border box origin in that context
    const float* borderOverride = nullptr;      // collapsed table borders
};

struct Margins {    // collapsing margins: the largest positive and the most negative one
    float pos = 0, neg = 0;
    void add(float m) {
        if (m > 0) pos = std::max(pos, m);
        else neg = std::min(neg, m);
    }
    void add(const Margins& o) {
        pos = std::max(pos, o.pos);
        neg = std::min(neg, o.neg);
    }
    float value() const { return pos + neg; }
};

class Layout {
public:
    LayoutTree* tree;
    StyleEngine* engine;
    LayoutHost* host;
    float viewportW, viewportH;
    Box* icb;
    uint32_t generation;
    // Positioned boxes registered while a cached box was laid out; they are
    // registered again when the cached result is reused.
    std::vector<Box*> registrations;
    std::unordered_map<Box*, std::vector<Box*>> escaped;

    float resolve(const Length& l, float base) const { return engine->resolve(l, base); }
    // Padding, border and margins (auto margins become 0).
    void resolveEdges(Box* box, float cbWidth);
    // Content width for a specified width (not auto); handles box-sizing.
    float contentWidthFor(const Box* box, const Length& l, float cbWidth);
    float contentHeightFor(const Box* box, const Length& l, float cbHeight);
    float clampWidth(const Box* box, float content, float cbWidth);
    float clampHeight(const Box* box, float content, float cbHeight);

    void layoutBox(Box* box, const LayoutInput& in);
    void layoutBlock(Box* box, const LayoutInput& in);
    void layoutReplaced(Box* box, const LayoutInput& in);
    void layoutTable(Box* box, const LayoutInput& in);
    void layoutFlex(Box* box, const LayoutInput& in);
    void layoutGrid(Box* box, const LayoutInput& in);
    // Children of a block container; returns the content height.
    float layoutBlockChildren(Box* box, FloatContext* floats, float bfcX, float bfcY, float cbHeight,
                              bool topJoin, Margins* trailing);
    // A run of inline-level children starting at `first`; returns its height.
    float layoutInlineRun(Box* container, Box* first, Box** next, float y, FloatContext* floats, float bfcX,
                          float bfcY, bool firstRun);
    void intrinsicInlineRun(Box* container, Box* first, Box** next, float* min, float* max);
    void placeFloat(Box* box, Box* container, float y, FloatContext* floats, float bfcX, float bfcY);

    // Min- and max-content widths of the content box (cached in the box).
    void intrinsic(Box* box);
    void tableIntrinsic(Box* box);
    // The same for the margin box, honouring a specified width.
    void outerIntrinsic(Box* box, float* min, float* max);
    float shrinkToFit(Box* box, float available);

    void registerPositioned(Box* box);
    void layoutPositioned(Box* containingBlock);
    void applyRelative(Box* box, float cbWidth, float cbHeight);
    void finishScrollContainer(Box* box);
    Margins topMarginChain(Box* box, float cbWidth, int depth = 0);
    bool intrinsicSize(Box* box, float* w, float* h, float* ratio);
};

// Text segmentation shared by line breaking and intrinsic sizing.
void collectInlineItems(Layout& layout, Box* container, Box* first, InlineRun* run);
std::string formatCounter(int value, ListType type);

inline bool isOutOfFlow(const Box* b) { return b->style->isOutOfFlow(); }
inline bool isFloating(const Box* b) { return b->style->isFloating(); }

}  // namespace web
