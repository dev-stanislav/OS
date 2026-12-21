// Flexible box layout (CSS Flexbox, section 9 "Flex Layout Algorithm").
#include "layout_impl.h"

namespace web {

namespace {

struct FlexItem {
    Box* box;
    float base = 0, hypothetical = 0;   // content box main sizes
    float minMain = 0, maxMain = 1e30f;
    float target = 0;
    float mainPb = 0, mainMargin = 0, crossPb = 0, crossMargin = 0;
    float crossSize = 0;                // border box
    float mainPos = 0, crossPos = 0;    // border box position in the line
    float grow = 0, shrink = 1;
    bool frozen = false;
    bool autoMainStart = false, autoMainEnd = false, autoCrossStart = false, autoCrossEnd = false;
    Align align = Align::Stretch;
    float baseline = 0;
    float outerHypothetical() const { return hypothetical + mainPb + mainMargin; }
};

struct FlexLine {
    size_t first, count;
    float crossSize = 0, crossPos = 0, baseline = 0;
};

}  // namespace

void Layout::layoutFlex(Box* box, const LayoutInput& in) {
    const ComputedStyle& s = *box->style;
    float cbW = in.availWidth;
    resolveEdges(box, cbW);
    float pbW = box->padding[1] + box->padding[3] + box->border[1] + box->border[3];
    float pbH = box->padding[0] + box->padding[2] + box->border[0] + box->border[2];
    bool inFlow = !isFloating(box) && !isOutOfFlow(box) && !box->inlineLevel;
    float contentW;
    if (in.forceWidth >= 0) {
        contentW = std::max(0.f, in.forceWidth - pbW);
    } else {
        float fill = std::max(0.f, cbW - box->margin[1] - box->margin[3] - pbW);
        if (s.width.kind == Length::Px || s.width.hasPercent()) contentW = contentWidthFor(box, s.width, cbW);
        else if (s.width.kind == Length::MinContent) { intrinsic(box); contentW = box->minContent; }
        else if (s.width.kind == Length::MaxContent) { intrinsic(box); contentW = box->maxContent; }
        else if (in.shrinkToFit || s.width.kind == Length::FitContent || box->inlineLevel) contentW = shrinkToFit(box, fill);
        else contentW = fill;
        contentW = clampWidth(box, contentW, cbW);
    }
    box->w = contentW + pbW;
    if (inFlow && in.forceWidth < 0) {
        float free = cbW - box->w - box->margin[1] - box->margin[3];
        bool la = s.margin[3].isAuto(), ra = s.margin[1].isAuto();
        if (free > 0) {
            if (la && ra) box->margin[3] = box->margin[1] = free / 2;
            else if (la) box->margin[3] = free;
            else if (ra) box->margin[1] = free;
        }
    }
    float definiteH = -1;
    if (in.forceHeight >= 0) definiteH = std::max(0.f, in.forceHeight - pbH);
    else if (s.height.isFixed()) definiteH = clampHeight(box, contentHeightFor(box, s.height, 0), in.cbHeight);
    else if (s.height.hasPercent() && in.cbHeight >= 0)
        definiteH = clampHeight(box, contentHeightFor(box, s.height, in.cbHeight), in.cbHeight);
    else if (s.aspectRatio > 0 && s.height.isAuto()) definiteH = clampHeight(box, contentW / s.aspectRatio, in.cbHeight);

    bool isRow = s.flexDirection == FlexDirection::Row || s.flexDirection == FlexDirection::RowReverse;
    bool reverse = s.flexDirection == FlexDirection::RowReverse || s.flexDirection == FlexDirection::ColumnReverse;
    if (isRow && s.rtl) reverse = !reverse;
    bool wrap = s.flexWrap != FlexWrap::Nowrap;
    float colGap = s.columnGap.kind == Length::Normal ? 0 : resolve(s.columnGap, contentW);
    float rowGap = s.rowGap.kind == Length::Normal ? 0 : resolve(s.rowGap, std::max(0.f, definiteH));
    float mainGap = isRow ? colGap : rowGap, crossGap = isRow ? rowGap : colGap;
    float mainSize = isRow ? contentW : definiteH;      // -1: indefinite (column, auto height)
    float maxMainAuto = 1e30f;                          // max-height limits an auto column
    if (!isRow && definiteH < 0 && (s.maxHeight.isFixed() || (s.maxHeight.hasPercent() && in.cbHeight >= 0))) {
        Box tmp;
        tmp.style = &s;
        maxMainAuto = clampHeight(box, 1e30f, in.cbHeight);
    }

    // Items in order.
    std::vector<FlexItem> items;
    for (Box* c = box->firstChild; c; c = c->next) {
        if (c->type == BoxType::Marker) continue;
        if (isOutOfFlow(c)) {
            c->staticX = box->contentLeft();
            c->staticY = box->contentTop();
            registerPositioned(c);
            continue;
        }
        FlexItem it;
        it.box = c;
        items.push_back(it);
    }
    std::stable_sort(items.begin(), items.end(),
                     [](const FlexItem& a, const FlexItem& b) { return a.box->style->order < b.box->style->order; });

    auto layoutItem = [&](FlexItem& it, float mainContent, float crossBorderBox) {
        // Lays the item out with a given main size (content box) and, when
        // >= 0, a given cross size (border box).
        LayoutInput ci;
        ci.availWidth = contentW;
        ci.cbHeight = definiteH;
        if (isRow) {
            ci.forceWidth = mainContent + it.mainPb;
            ci.forceHeight = crossBorderBox;
        } else {
            ci.forceHeight = mainContent >= 0 ? mainContent + it.mainPb : -1;
            if (crossBorderBox >= 0) ci.forceWidth = crossBorderBox;
            else ci.shrinkToFit = true;
        }
        layoutBox(it.box, ci);
    };

    for (FlexItem& it : items) {
        Box* c = it.box;
        const ComputedStyle& cs = *c->style;
        resolveEdges(c, contentW);
        float pbMain = isRow ? c->padding[1] + c->padding[3] + c->border[1] + c->border[3]
                             : c->padding[0] + c->padding[2] + c->border[0] + c->border[2];
        float pbCross = isRow ? c->padding[0] + c->padding[2] + c->border[0] + c->border[2]
                              : c->padding[1] + c->padding[3] + c->border[1] + c->border[3];
        it.mainPb = pbMain;
        it.crossPb = pbCross;
        it.mainMargin = isRow ? c->margin[1] + c->margin[3] : c->margin[0] + c->margin[2];
        it.crossMargin = isRow ? c->margin[0] + c->margin[2] : c->margin[1] + c->margin[3];
        it.autoMainStart = cs.margin[isRow ? 3 : 0].isAuto();
        it.autoMainEnd = cs.margin[isRow ? 1 : 2].isAuto();
        it.autoCrossStart = cs.margin[isRow ? 0 : 3].isAuto();
        it.autoCrossEnd = cs.margin[isRow ? 2 : 1].isAuto();
        it.grow = cs.flexGrow;
        it.shrink = cs.flexShrink;
        Align a = cs.alignSelf == Align::Auto ? s.alignItems : cs.alignSelf;
        if (a == Align::Normal || a == Align::Auto) a = Align::Stretch;
        it.align = a;
        bool borderBox = cs.boxSizing == BoxSizing::BorderBox;
        auto contentSize = [&](float v) { return std::max(0.f, borderBox ? v - pbMain : v); };
        const Length& sizeProp = isRow ? cs.width : cs.height;
        Length basis = cs.flexBasis;
        if (basis.isAuto()) basis = sizeProp;
        bool definiteBasis = basis.isFixed() || (basis.hasPercent() && mainSize >= 0);
        // Content size in the main axis (also the automatic minimum).
        float contentMain = -1;
        auto measureContent = [&] {
            if (contentMain >= 0) return contentMain;
            if (isRow) {
                intrinsic(c);
                contentMain = c->maxContent;
                // Replaced items with a definite height keep their proportions.
                if (c->type == BoxType::Replaced && c->intrinsicRatio > 0 && cs.height.isFixed())
                    contentMain = cs.height.v * c->intrinsicRatio;
            } else {
                bool stretch = it.align == Align::Stretch && cs.width.isAuto() && !it.autoCrossStart && !it.autoCrossEnd;
                layoutItem(it, -1, stretch && !wrap ? contentW - it.crossMargin : -1);
                contentMain = std::max(0.f, c->h - pbMain);
            }
            return contentMain;
        };
        if (definiteBasis) it.base = contentSize(resolve(basis, std::max(0.f, mainSize)));
        else if (c->type == BoxType::Replaced && !isRow) {
            LayoutInput ci;
            ci.availWidth = contentW;
            ci.shrinkToFit = true;
            layoutBox(c, ci);
            it.base = std::max(0.f, c->h - pbMain);
        } else if (c->type == BoxType::Replaced && isRow && sizeProp.isAuto()) {
            LayoutInput ci;
            ci.availWidth = contentW;
            ci.shrinkToFit = true;
            layoutBox(c, ci);
            it.base = std::max(0.f, c->w - pbMain);
        } else it.base = measureContent();
        // min / max
        const Length& minProp = isRow ? cs.minWidth : cs.minHeight;
        const Length& maxProp = isRow ? cs.maxWidth : cs.maxHeight;
        if (minProp.isAuto()) {
            // Automatic minimum: the content size, unless the item scrolls.
            if (cs.clipsOverflow()) it.minMain = 0;
            else {
                float contentMin;
                if (isRow) {
                    intrinsic(c);
                    contentMin = c->minContent;
                    if (c->type == BoxType::Replaced) contentMin = std::min(c->maxContent, it.base);
                } else {
                    contentMin = c->type == BoxType::Replaced ? it.base : measureContent();
                }
                if (sizeProp.isFixed()) contentMin = std::min(contentMin, contentSize(sizeProp.v));
                if (maxProp.isFixed()) contentMin = std::min(contentMin, contentSize(maxProp.v));
                it.minMain = contentMin;
            }
        } else if (minProp.isFixed() || (minProp.hasPercent() && mainSize >= 0)) {
            it.minMain = contentSize(resolve(minProp, std::max(0.f, mainSize)));
        } else if (minProp.kind == Length::MinContent && isRow) {
            intrinsic(c);
            it.minMain = c->minContent;
        }
        if (maxProp.isFixed() || (maxProp.hasPercent() && mainSize >= 0))
            it.maxMain = contentSize(resolve(maxProp, std::max(0.f, mainSize)));
        it.hypothetical = std::max(it.minMain, std::min(it.base, it.maxMain));
    }

    // Collect the items into lines.
    std::vector<FlexLine> lines;
    if (!wrap || mainSize < 0) {
        lines.push_back({0, items.size()});
    } else {
        size_t start = 0;
        float sum = 0;
        for (size_t i = 0; i < items.size(); i++) {
            float outer = items[i].outerHypothetical();
            float gap = i > start ? mainGap : 0;
            if (i > start && sum + gap + outer > mainSize + 0.01f) {
                lines.push_back({start, i - start});
                start = i;
                sum = 0;
                gap = 0;
            }
            sum += gap + outer;
        }
        lines.push_back({start, items.size() - start});
    }
    if (mainSize < 0) {
        // Auto height column: the content decides.
        float sum = 0;
        for (size_t i = 0; i < items.size(); i++) sum += items[i].outerHypothetical() + (i ? mainGap : 0);
        float lo = 0;
        Box tmp;
        tmp.style = &s;
        mainSize = clampHeight(box, sum, in.cbHeight);
        (void)lo;
        mainSize = std::min(mainSize, maxMainAuto);
    }

    // Resolve flexible lengths.
    for (FlexLine& line : lines) {
        FlexItem* li = items.data() + line.first;
        size_t n = line.count;
        float gaps = n > 1 ? mainGap * float(n - 1) : 0;
        float sumHyp = gaps;
        for (size_t i = 0; i < n; i++) sumHyp += li[i].outerHypothetical();
        bool growing = sumHyp < mainSize;
        for (size_t i = 0; i < n; i++) {
            FlexItem& it = li[i];
            float factor = growing ? it.grow : it.shrink;
            it.frozen = factor == 0 || (growing && it.base > it.hypothetical) || (!growing && it.base < it.hypothetical);
            it.target = it.hypothetical;
        }
        float initialFree = mainSize - gaps;
        for (size_t i = 0; i < n; i++)
            initialFree -= (li[i].frozen ? li[i].target : li[i].base) + li[i].mainPb + li[i].mainMargin;
        for (size_t round = 0; round <= n; round++) {
            float free = mainSize - gaps, sumFactor = 0, sumScaled = 0;
            bool any = false;
            for (size_t i = 0; i < n; i++) {
                FlexItem& it = li[i];
                free -= (it.frozen ? it.target : it.base) + it.mainPb + it.mainMargin;
                if (it.frozen) continue;
                any = true;
                sumFactor += growing ? it.grow : it.shrink;
                sumScaled += it.shrink * it.base;
            }
            if (!any) break;
            if (sumFactor < 1) {
                float limited = initialFree * sumFactor;
                if (std::fabs(limited) < std::fabs(free)) free = limited;
            }
            float violation = 0;
            for (size_t i = 0; i < n; i++) {
                FlexItem& it = li[i];
                if (it.frozen) continue;
                float size = it.base;
                if (growing && sumFactor > 0) size = it.base + free * it.grow / sumFactor;
                else if (!growing && sumScaled > 0) size = it.base + free * (it.shrink * it.base) / sumScaled;
                float clamped = std::max(it.minMain, std::min(size, it.maxMain));
                clamped = std::max(0.f, clamped);
                violation += clamped - size;
                it.target = clamped;
                it.mainPos = clamped - size;        // remembered: sign of this item's violation
            }
            for (size_t i = 0; i < n; i++) {
                FlexItem& it = li[i];
                if (it.frozen) continue;
                if (violation == 0 || (violation > 0 && it.mainPos > 0) || (violation < 0 && it.mainPos < 0))
                    it.frozen = true;
            }
        }
    }

    // Cross sizes.
    float containerCross = isRow ? definiteH : contentW;    // -1 when indefinite (row, auto height)
    for (FlexItem& it : items) {
        Box* c = it.box;
        const ComputedStyle& cs = *c->style;
        const Length& crossProp = isRow ? cs.height : cs.width;
        float cross = -1;
        if (!isRow) {
            // Width of a column item: stretch, a given width or fit-content.
            bool stretch = it.align == Align::Stretch && crossProp.isAuto() && !it.autoCrossStart && !it.autoCrossEnd;
            if (stretch && lines.size() == 1) cross = std::max(0.f, contentW - it.crossMargin);
        }
        layoutItem(it, it.target, cross);
        it.crossSize = isRow ? c->h : c->w;
        it.baseline = c->hasBaseline ? c->baseline : (isRow ? c->h : 0);
    }
    for (FlexLine& line : lines) {
        FlexItem* li = items.data() + line.first;
        float maxAscent = 0, maxDescent = 0, tallest = 0;
        for (size_t i = 0; i < line.count; i++) {
            FlexItem& it = li[i];
            float outer = it.crossSize + it.crossMargin;
            if (isRow && it.align == Align::Baseline && !it.autoCrossStart && !it.autoCrossEnd) {
                float asc = it.box->margin[0] + it.baseline;
                maxAscent = std::max(maxAscent, asc);
                maxDescent = std::max(maxDescent, outer - asc);
            } else {
                tallest = std::max(tallest, outer);
            }
        }
        line.baseline = maxAscent;
        line.crossSize = std::max(tallest, maxAscent + maxDescent);
    }
    if (lines.size() == 1 && containerCross >= 0 && !wrap) lines[0].crossSize = containerCross;
    // Container cross size.
    float linesTotal = lines.empty() ? 0 : crossGap * float(lines.size() - 1);
    for (FlexLine& line : lines) linesTotal += line.crossSize;
    float crossSize = containerCross;
    if (crossSize < 0) crossSize = clampHeight(box, linesTotal, in.cbHeight);
    if (lines.size() == 1 && !wrap) lines[0].crossSize = crossSize;
    // align-content
    float crossFree = crossSize - linesTotal;
    float lineOffset = 0, lineSpacing = 0;
    Align ac = s.alignContent;
    if (lines.size() > 1 || wrap) {
        if ((ac == Align::Normal || ac == Align::Stretch) && crossFree > 0) {
            for (FlexLine& line : lines) line.crossSize += crossFree / float(lines.size());
        } else if (crossFree != 0) {
            float nl = float(lines.size());
            switch (ac) {
            case Align::FlexEnd: case Align::End: lineOffset = crossFree; break;
            case Align::Center: lineOffset = crossFree / 2; break;
            case Align::SpaceBetween: if (crossFree > 0 && nl > 1) lineSpacing = crossFree / (nl - 1); break;
            case Align::SpaceAround:
                if (crossFree > 0) { lineSpacing = crossFree / nl; lineOffset = lineSpacing / 2; }
                else lineOffset = crossFree / 2;
                break;
            case Align::SpaceEvenly:
                if (crossFree > 0) { lineSpacing = crossFree / (nl + 1); lineOffset = lineSpacing; }
                else lineOffset = crossFree / 2;
                break;
            default: break;
            }
        }
    }
    float crossCursor = lineOffset;
    for (FlexLine& line : lines) {
        line.crossPos = crossCursor;
        crossCursor += line.crossSize + crossGap + lineSpacing;
    }
    if (s.flexWrap == FlexWrap::WrapReverse)
        for (FlexLine& line : lines) line.crossPos = crossSize - line.crossPos - line.crossSize;

    // Stretch, then main and cross axis alignment.
    for (FlexLine& line : lines) {
        FlexItem* li = items.data() + line.first;
        size_t n = line.count;
        float used = n > 1 ? mainGap * float(n - 1) : 0;
        int autoMargins = 0;
        for (size_t i = 0; i < n; i++) {
            used += li[i].target + li[i].mainPb + li[i].mainMargin;
            autoMargins += li[i].autoMainStart + li[i].autoMainEnd;
        }
        float free = mainSize - used;
        float offset = 0, between = 0, autoShare = 0;
        if (autoMargins > 0 && free > 0) {
            autoShare = free / float(autoMargins);
        } else {
            Align jc = s.justifyContent;
            if (jc == Align::Normal || jc == Align::Stretch || jc == Align::Start || jc == Align::Left) jc = Align::FlexStart;
            if (jc == Align::End || jc == Align::Right) jc = Align::FlexEnd;
            // Left and right are physical in a row.
            if (isRow && s.justifyContent == Align::Left && reverse) jc = Align::FlexEnd;
            if (isRow && s.justifyContent == Align::Right && reverse) jc = Align::FlexStart;
            switch (jc) {
            case Align::FlexEnd: offset = free; break;
            case Align::Center: offset = free / 2; break;
            case Align::SpaceBetween: if (free > 0 && n > 1) between = free / float(n - 1); break;
            case Align::SpaceAround:
                if (free > 0 && n > 0) { between = free / float(n); offset = between / 2; }
                else offset = free / 2;
                break;
            case Align::SpaceEvenly:
                if (free > 0) { between = free / float(n + 1); offset = between; }
                else offset = free / 2;
                break;
            default: break;
            }
        }
        float cursor = offset;
        for (size_t i = 0; i < n; i++) {
            FlexItem& it = li[i];
            Box* c = it.box;
            const ComputedStyle& cs = *c->style;
            float marginStart = isRow ? c->margin[3] : c->margin[0];
            float marginEnd = isRow ? c->margin[1] : c->margin[2];
            if (it.autoMainStart) marginStart += autoShare;
            if (it.autoMainEnd) marginEnd += autoShare;
            it.mainPos = cursor + marginStart;
            cursor += marginStart + it.target + it.mainPb + marginEnd + mainGap + between;
            // cross axis
            const Length& crossProp = isRow ? cs.height : cs.width;
            float crossMarginStart = isRow ? c->margin[0] : c->margin[3];
            float crossMarginEnd = isRow ? c->margin[2] : c->margin[1];
            float lineCross = line.crossSize;
            bool stretch = it.align == Align::Stretch && crossProp.isAuto() && !it.autoCrossStart && !it.autoCrossEnd;
            if (stretch && c->type != BoxType::Replaced) {
                float want = std::max(0.f, lineCross - it.crossMargin);
                if (isRow) want = clampHeight(c, want - it.crossPb, definiteH) + it.crossPb;
                else want = clampWidth(c, want - it.crossPb, contentW) + it.crossPb;
                if (std::fabs(want - it.crossSize) > 0.01f) {
                    layoutItem(it, it.target, want);
                    it.crossSize = isRow ? c->h : c->w;
                }
            } else if (stretch && c->type == BoxType::Replaced && c->intrinsicRatio <= 0) {
                float want = std::max(0.f, lineCross - it.crossMargin);
                layoutItem(it, it.target, want);
                it.crossSize = isRow ? c->h : c->w;
            }
            float freeCross = lineCross - it.crossSize - it.crossMargin;
            float pos = crossMarginStart;
            if (it.autoCrossStart && it.autoCrossEnd) pos += std::max(0.f, freeCross) / 2;
            else if (it.autoCrossStart) pos += std::max(0.f, freeCross);
            else if (it.autoCrossEnd) (void)0;
            else {
                Align a = it.align;
                bool wrapReverse = s.flexWrap == FlexWrap::WrapReverse;
                if (a == Align::FlexStart && wrapReverse) a = Align::End;
                else if (a == Align::FlexEnd && wrapReverse) a = Align::Start;
                switch (a) {
                case Align::FlexEnd: case Align::End: pos += freeCross; break;
                case Align::Center: pos += freeCross / 2; break;
                case Align::Baseline:
                    if (isRow) pos = line.baseline - it.baseline;
                    break;
                default: break;
                }
            }
            (void)crossMarginEnd;
            it.crossPos = line.crossPos + pos;
        }
    }

    // Final positions in the container's border box.
    float left = box->contentLeft(), top = box->contentTop();
    for (FlexItem& it : items) {
        Box* c = it.box;
        float mainExtent = it.target + it.mainPb;
        float mainPos = reverse ? mainSize - it.mainPos - mainExtent : it.mainPos;
        if (isRow) {
            c->x = left + mainPos;
            c->y = top + it.crossPos;
        } else {
            c->x = left + it.crossPos;
            c->y = top + mainPos;
        }
        applyRelative(c, contentW, definiteH);
    }
    float contentH = isRow ? crossSize : mainSize;
    float height = definiteH >= 0 ? definiteH : clampHeight(box, contentH, in.cbHeight);
    box->h = height + pbH;
    box->marginBottomPos = std::max(0.f, box->margin[2]);
    box->marginBottomNeg = std::min(0.f, box->margin[2]);
    box->selfCollapsing = false;
    box->hasBaseline = false;
    // The baseline of the first item of the first line.
    if (!lines.empty() && lines[0].count > 0) {
        const FlexItem* pick = &items[lines[0].first];
        for (size_t i = 0; i < lines[0].count; i++)
            if (items[lines[0].first + i].align == Align::Baseline && isRow) {
                pick = &items[lines[0].first + i];
                break;
            }
        if (pick->box->hasBaseline) {
            box->baseline = pick->box->y + pick->box->baseline;
            box->lastBaseline = pick->box->y + pick->box->lastBaseline;
            box->hasBaseline = true;
        }
    }
}

}  // namespace web
