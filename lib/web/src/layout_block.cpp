// Block layout: widths and heights, margin collapsing, floats, positioned and
// replaced boxes, intrinsic sizes.
#include "layout_impl.h"

namespace web {

// --- Floats ---------------------------------------------------------------------
void FloatContext::band(float y, float h, float* left, float* right) const {
    float bottom = y + std::max(h, 0.01f);
    for (const FloatRect& f : floats) {
        if (f.y >= bottom || f.y + f.h <= y || f.w <= 0) continue;
        if (f.left) *left = std::max(*left, f.x + f.w);
        else *right = std::min(*right, f.x);
    }
}
float FloatContext::clearY(Clear c) const {
    float y = -1e9f;
    for (const FloatRect& f : floats)
        if (c == Clear::Both || (c == Clear::Left) == f.left) y = std::max(y, f.y + f.h);
    return y;
}
float FloatContext::nextBottom(float y) const {
    float best = 1e30f;
    for (const FloatRect& f : floats)
        if (f.y + f.h > y + 0.01f) best = std::min(best, f.y + f.h);
    return best > 1e29f ? y : best;
}
float FloatContext::bottom() const {
    float y = 0;
    for (const FloatRect& f : floats) y = std::max(y, f.y + f.h);
    return y;
}
float FloatContext::lastTop() const { return floats.empty() ? -1e9f : floats.back().y; }

// --- Sizes ----------------------------------------------------------------------
void Layout::resolveEdges(Box* box, float cbWidth) {
    const ComputedStyle& s = *box->style;
    for (int i = 0; i < 4; i++) {
        box->padding[i] = std::max(0.f, resolve(s.padding[i], cbWidth));
        box->border[i] = s.usedBorder(i);
        box->margin[i] = s.margin[i].isAuto() ? 0 : resolve(s.margin[i], cbWidth);
    }
    // Rows, row groups and columns have neither padding nor margins.
    if (box->isTablePart() && box->type != BoxType::TableCell && box->type != BoxType::TableCaption)
        for (int i = 0; i < 4; i++) box->padding[i] = box->margin[i] = 0;
}

float Layout::contentWidthFor(const Box* box, const Length& l, float cbWidth) {
    float v = resolve(l, cbWidth);
    if (box->style->boxSizing == BoxSizing::BorderBox)
        v -= box->padding[1] + box->padding[3] + box->border[1] + box->border[3];
    return std::max(0.f, v);
}

float Layout::contentHeightFor(const Box* box, const Length& l, float cbHeight) {
    float v = resolve(l, cbHeight);
    if (box->style->boxSizing == BoxSizing::BorderBox)
        v -= box->padding[0] + box->padding[2] + box->border[0] + box->border[2];
    return std::max(0.f, v);
}

float Layout::clampWidth(const Box* box, float content, float cbWidth) {
    const ComputedStyle& s = *box->style;
    auto limit = [&](const Length& l, float fallback) {
        switch (l.kind) {
        case Length::Px: case Length::Percent: case Length::Calc: return contentWidthFor(box, l, cbWidth);
        case Length::MinContent: const_cast<Layout*>(this)->intrinsic(const_cast<Box*>(box)); return box->minContent;
        case Length::MaxContent: case Length::FitContent:
            const_cast<Layout*>(this)->intrinsic(const_cast<Box*>(box));
            return box->maxContent;
        default: return fallback;
        }
    };
    float maxW = limit(s.maxWidth, 1e30f);
    float minW = limit(s.minWidth, 0);
    return std::max(minW, std::min(content, maxW));
}

float Layout::clampHeight(const Box* box, float content, float cbHeight) {
    const ComputedStyle& s = *box->style;
    auto limit = [&](const Length& l, float fallback) {
        if (l.kind == Length::Px) return contentHeightFor(box, l, 0);
        if ((l.kind == Length::Percent || l.kind == Length::Calc) && cbHeight >= 0)
            return contentHeightFor(box, l, cbHeight);
        return fallback;
    };
    float maxH = limit(s.maxHeight, 1e30f);
    float minH = limit(s.minHeight, 0);
    return std::max(minH, std::min(content, maxH));
}

// --- Intrinsic sizes ------------------------------------------------------------
bool Layout::intrinsicSize(Box* box, float* w, float* h, float* ratio) {
    *w = *h = *ratio = 0;
    Element* e = box->element();
    Font font = FontCache::get(*box->style);
    switch (box->replaced) {
    case ReplacedKind::Image: {
        float iw, ih;
        if (box->image && host->imageSize(box->image, &iw, &ih)) {
            *w = iw, *h = ih;
            *ratio = ih > 0 ? iw / ih : 0;
            return true;
        }
        // Not loaded: the width and height attributes give the proportions.
        double aw, ah;
        if (e && parseNumber(e->attrValue("width"), &aw) && parseNumber(e->attrValue("height"), &ah) && ah > 0)
            *ratio = float(aw / ah);
        if (e && e->is(T_img)) {
            sv alt = e->attrValue("alt");
            if (!alt.empty()) {
                *w = std::min(FontCache::width(font, alt.data(), alt.size()), 400.f);
                *h = font.normalLineHeight();
            }
        }
        return false;
    }
    case ReplacedKind::Svg: {
        double vw = 0, vh = 0;
        if (e) {
            std::vector<sv> parts;
            std::string viewBox(e->attrValue("viewBox"));
            for (char& c : viewBox)
                if (c == ',') c = ' ';
            parts = splitSpace(viewBox);
            if (parts.size() == 4) {
                parseNumber(parts[2], &vw);
                parseNumber(parts[3], &vh);
            }
            double aw = 0, ah = 0;
            bool hasW = parseNumber(e->attrValue("width"), &aw) && e->attrValue("width").find('%') == sv::npos;
            bool hasH = parseNumber(e->attrValue("height"), &ah) && e->attrValue("height").find('%') == sv::npos;
            if (vw > 0 && vh > 0) *ratio = float(vw / vh);
            if (hasW) *w = float(aw);
            if (hasH) *h = float(ah);
            if (hasW && hasH && ah > 0 && *ratio == 0) *ratio = float(aw / ah);
            if (!hasW && hasH && *ratio > 0) *w = *h * *ratio;
            if (hasW && !hasH && *ratio > 0) *h = *w / *ratio;
            if (!hasW && !hasH && vw > 0) {
                *w = 300;
                *h = *ratio > 0 ? 300 / *ratio : 150;
            }
        }
        if (*w == 0 && *h == 0) *w = 300, *h = 150;
        return true;
    }
    case ReplacedKind::TextInput:
        *w = e ? host->controlIntrinsicWidth(e, font) : 0;
        if (*w <= 0) *w = std::round(font.size * 12.4f);
        *h = font.normalLineHeight();
        return true;
    case ReplacedKind::Select:
        *w = e ? host->controlIntrinsicWidth(e, font) : 40;
        *h = font.normalLineHeight();
        return true;
    case ReplacedKind::TextArea: {
        int cols = 20, rows = 2;
        if (e) {
            if (!parseInteger(e->attrValue("cols"), &cols) || cols <= 0) cols = 20;
            if (!parseInteger(e->attrValue("rows"), &rows) || rows <= 0) rows = 2;
        }
        Font mono = FontCache::get(*box->style);
        float lh = box->style->lineHeight.kind == Length::Px ? box->style->lineHeight.v : mono.normalLineHeight();
        *w = std::round(std::min(cols, 1000) * FontCache::width(mono, "0", 1));
        *h = std::min(rows, 1000) * lh;
        return true;
    }
    case ReplacedKind::Checkbox: case ReplacedKind::Radio: *w = *h = 16; return true;
    case ReplacedKind::Range: *w = 130, *h = 20; return true;
    case ReplacedKind::Color: *w = 36, *h = 20; return true;
    case ReplacedKind::Progress: *w = 160, *h = 8; return true;
    case ReplacedKind::Frame: case ReplacedKind::Media: *w = 300, *h = 150; *ratio = 2; return true;
    default: return false;
    }
}

void Layout::intrinsic(Box* box) {
    if (box->intrinsicValid) return;
    box->intrinsicValid = true;     // set first: guards against cycles
    float minW = 0, maxW = 0;
    const ComputedStyle& s = *box->style;
    if (box->type == BoxType::Replaced) {
        float w, h, ratio;
        intrinsicSize(box, &w, &h, &ratio);
        if (s.aspectRatio > 0 && (ratio == 0 || box->replaced != ReplacedKind::Image)) ratio = s.aspectRatio;
        if (s.height.isFixed() && ratio > 0) {
            Box tmp;
            tmp.style = &s;
            for (int i = 0; i < 4; i++) tmp.padding[i] = std::max(0.f, resolve(s.padding[i], 0)), tmp.border[i] = s.usedBorder(i);
            w = contentHeightFor(&tmp, s.height, 0) * ratio;
        }
        minW = maxW = w;
        // Replaced boxes with a percentage size can shrink to nothing.
        if (s.width.kind == Length::Percent || s.maxWidth.kind == Length::Percent || s.width.kind == Length::Calc)
            minW = 0;
    } else if (box->type == BoxType::Table) {
        tableIntrinsic(box);
        return;
    } else if (box->type == BoxType::Flex || box->type == BoxType::Grid) {
        bool column = box->type == BoxType::Flex && (s.flexDirection == FlexDirection::Column ||
                                                      s.flexDirection == FlexDirection::ColumnReverse);
        bool wrap = box->type == BoxType::Flex && s.flexWrap != FlexWrap::Nowrap;
        float gap = resolve(s.columnGap, 0);
        int count = 0;
        float sumMin = 0, sumMax = 0;
        for (Box* c = box->firstChild; c; c = c->next) {
            if (isOutOfFlow(c) || c->type == BoxType::Marker) continue;
            if (c->type == BoxType::Text && c->collapsibleSpace) continue;
            float cmin, cmax;
            outerIntrinsic(c, &cmin, &cmax);
            if (box->type == BoxType::Flex && !column) {
                // A flex item with a definite basis contributes that basis.
                if (c->style->flexBasis.isFixed()) cmax = std::max(cmin, c->style->flexBasis.v +
                    (c->style->boxSizing == BoxSizing::BorderBox ? 0 : cmax - c->maxContent) + 0);
                sumMax += cmax;
                if (wrap) minW = std::max(minW, cmin);
                else sumMin += cmin;
                count++;
            } else {
                minW = std::max(minW, cmin);
                maxW = std::max(maxW, cmax);
            }
        }
        if (box->type == BoxType::Flex && !column) {
            float gaps = count > 1 ? gap * float(count - 1) : 0;
            maxW = sumMax + gaps;
            if (!wrap) minW = sumMin + gaps;
        } else if (box->type == BoxType::Grid) {
            // Approximation: explicit fixed columns, otherwise the widest item
            // per column.
            const GridTemplate& cols = s.gridStyle().columns;
            if (!cols.tracks.empty() && cols.autoStart < 0) {
                float fixed = 0, itemMin = minW, itemMax = maxW;
                int flexible = 0;
                for (const GridTrack& t : cols.tracks) {
                    if (t.maxKind == GridTrack::Fixed && t.max.isFixed()) fixed += t.max.v;
                    else flexible++;
                }
                float gaps = gap * float(cols.tracks.size() - 1);
                minW = fixed + gaps + (flexible ? itemMin * float(flexible) : 0);
                maxW = fixed + gaps + (flexible ? itemMax * float(flexible) : 0);
            }
        }
    } else {
        float floatSum = 0;
        for (Box* c = box->firstChild; c;) {
            if (c->type == BoxType::Marker || isOutOfFlow(c)) {
                c = c->next;
                continue;
            }
            if (c->inlineLevel) {
                bool real = false;
                for (Box* k = c; k && (k->inlineLevel || isFloating(k) || isOutOfFlow(k)); k = k->next)
                    real = real || (k->inlineLevel && !k->collapsibleSpace);
                if (real) {
                    float rmin = 0, rmax = 0;
                    Box* next;
                    intrinsicInlineRun(box, c, &next, &rmin, &rmax);
                    minW = std::max(minW, rmin);
                    maxW = std::max(maxW, rmax + floatSum);
                    floatSum = 0;
                    c = next;
                    continue;
                }
                c = c->next;
                continue;
            }
            float cmin, cmax;
            outerIntrinsic(c, &cmin, &cmax);
            minW = std::max(minW, cmin);
            if (isFloating(c)) {
                floatSum += cmax;
                maxW = std::max(maxW, floatSum);
            } else {
                maxW = std::max(maxW, cmax);
                floatSum = 0;
            }
            c = c->next;
        }
        if (box->isListItem && !s.listStyleInside) (void)0;     // outside markers take no space
    }
    box->minContent = minW;
    box->maxContent = std::max(minW, maxW);
}

void Layout::outerIntrinsic(Box* box, float* min, float* max) {
    const ComputedStyle& s = *box->style;
    intrinsic(box);
    auto fixed = [](const Length& l) { return l.kind == Length::Px ? l.v : 0.f; };
    float pb = 0, margins = 0;
    for (int i : {1, 3}) {
        pb += fixed(s.padding[i]) + s.usedBorder(i);
        margins += fixed(s.margin[i]);
    }
    if (box->isTablePart()) pb = margins = 0;
    float lo = box->minContent, hi = box->maxContent;
    bool borderBox = s.boxSizing == BoxSizing::BorderBox;
    auto content = [&](float v) { return std::max(0.f, borderBox ? v - pb : v); };
    if (s.width.isFixed()) lo = hi = content(s.width.v);
    else if (s.width.kind == Length::MinContent) hi = lo;
    else if (s.width.kind == Length::MaxContent) lo = hi;
    if (s.maxWidth.isFixed()) {
        lo = std::min(lo, content(s.maxWidth.v));
        hi = std::min(hi, content(s.maxWidth.v));
    }
    if (s.minWidth.isFixed()) {
        lo = std::max(lo, content(s.minWidth.v));
        hi = std::max(hi, content(s.minWidth.v));
    }
    *min = lo + pb + margins;
    *max = hi + pb + margins;
}

float Layout::shrinkToFit(Box* box, float available) {
    intrinsic(box);
    return std::min(std::max(box->minContent, available), box->maxContent);
}

// --- Positioned boxes -----------------------------------------------------------
void Layout::registerPositioned(Box* box) {
    Box* cb = box->parent;
    box->inlineContainingBlock = nullptr;
    if (box->style->position == Position::Fixed) {
        cb = icb;
    } else {
        while (cb != icb && !(cb->style->isPositioned() || cb->style->transform) ) cb = cb->parent;
        if (cb->type == BoxType::Inline) {
            box->inlineContainingBlock = cb;
            while (cb != icb && (cb->type == BoxType::Inline)) cb = cb->parent;
        }
        while (cb != icb && cb->isTablePart() && cb->type != BoxType::TableCell && cb->type != BoxType::TableCaption)
            cb = cb->parent;
    }
    if (std::find(cb->positioned.begin(), cb->positioned.end(), box) == cb->positioned.end())
        cb->positioned.push_back(box);
    registrations.push_back(box);
}

void Layout::layoutPositioned(Box* cb) {
    for (size_t index = 0; index < cb->positioned.size(); index++) {
        Box* b = cb->positioned[index];
        const ComputedStyle& s = *b->style;
        // The containing block is the padding box (the viewport for the root).
        float px = cb->border[3], py = cb->border[0];
        float cbW = cb->w - cb->border[1] - cb->border[3], cbH = cb->h - cb->border[0] - cb->border[2];
        if (cb == icb) {
            px = py = 0;
            cbW = viewportW;
            cbH = viewportH;
        }
        if (Box* inlineCb = b->inlineContainingBlock) {
            // Bounds of the inline box's fragments in its block container.
            Box* container = inlineCb->parent;
            while (container && container->type == BoxType::Inline) container = container->parent;
            if (container && container->inlineContent) {
                float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
                for (const Fragment& f : container->inlineContent->fragments)
                    if (f.box == inlineCb) {
                        x0 = std::min(x0, f.x), y0 = std::min(y0, f.y);
                        x1 = std::max(x1, f.x + f.w), y1 = std::max(y1, f.y + f.h);
                    }
                if (x1 >= x0) {
                    float ox = 0, oy = 0;
                    for (Box* p = container; p && p != cb; p = p->parent) ox += p->x, oy += p->y;
                    px = ox + x0, py = oy + y0;
                    cbW = x1 - x0, cbH = y1 - y0;
                }
            }
        }
        resolveEdges(b, cbW);
        bool hasLeft = !s.left.isAuto(), hasRight = !s.right.isAuto();
        bool hasTop = !s.top.isAuto(), hasBottom = !s.bottom.isAuto();
        float left = resolve(s.left, cbW), right = resolve(s.right, cbW);
        float top = resolve(s.top, cbH), bottom = resolve(s.bottom, cbH);
        float pbW = b->padding[1] + b->padding[3] + b->border[1] + b->border[3];
        float pbH = b->padding[0] + b->padding[2] + b->border[0] + b->border[2];
        LayoutInput in;
        in.availWidth = cbW;
        in.cbHeight = cbH;
        bool widthAuto = s.width.isAuto() && b->type != BoxType::Replaced && b->type != BoxType::Table;
        if (widthAuto && hasLeft && hasRight) {
            float w = cbW - left - right - b->margin[1] - b->margin[3] - pbW;
            in.forceWidth = clampWidth(b, std::max(0.f, w), cbW) + pbW;
        } else if (s.width.isAuto()) {
            in.shrinkToFit = true;
            // Space that is left next to the given offset.
            in.availWidth = std::max(0.f, cbW - (hasLeft ? left : 0) - (hasRight ? right : 0));
        }
        if (s.height.isAuto() && hasTop && hasBottom && b->type != BoxType::Replaced) {
            float h = cbH - top - bottom - b->margin[0] - b->margin[2] - pbH;
            in.forceHeight = clampHeight(b, std::max(0.f, h), cbH) + pbH;
        }
        layoutBox(b, in);
        // Percentages of padding refer to the containing block, not to the
        // shrink-to-fit space: the edges were resolved against it above.
        float sx = b->staticX, sy = b->staticY, ox = 0, oy = 0;
        for (Box* p = b->parent; p && p != cb; p = p->parent) ox += p->x, oy += p->y;
        sx += ox;
        sy += oy;
        float x, y;
        if (hasLeft && hasRight && !s.width.isAuto()) {
            float free = cbW - left - right - b->w;
            bool la = s.margin[3].isAuto(), ra = s.margin[1].isAuto();
            float ml = b->margin[3], mr = b->margin[1];
            if (la && ra) ml = mr = std::max(0.f, (free) / 2);
            else if (la) ml = free - mr;
            (void)mr;
            x = px + left + ml;
        } else if (hasLeft) {
            x = px + left + b->margin[3];
        } else if (hasRight) {
            x = px + cbW - right - b->margin[1] - b->w;
        } else {
            x = sx + b->margin[3];
        }
        if (hasTop && hasBottom && !s.height.isAuto()) {
            float free = cbH - top - bottom - b->h;
            bool ta = s.margin[0].isAuto(), ba = s.margin[2].isAuto();
            float mt = b->margin[0];
            if (ta && ba) mt = free / 2;
            else if (ta) mt = free - b->margin[2];
            y = py + top + mt;
        } else if (hasTop) {
            y = py + top + b->margin[0];
        } else if (hasBottom) {
            y = py + cbH - bottom - b->margin[2] - b->h;
        } else {
            y = sy + b->margin[0];
        }
        b->x = x - ox;
        b->y = y - oy;
    }
}

void Layout::applyRelative(Box* box, float cbWidth, float cbHeight) {
    const ComputedStyle& s = *box->style;
    box->relX = box->relY = 0;
    if (s.position != Position::Relative) return;
    float dx = 0, dy = 0;
    if (!s.left.isAuto()) dx = resolve(s.left, cbWidth);
    else if (!s.right.isAuto()) dx = -resolve(s.right, cbWidth);
    auto vertical = [&](const Length& l) {
        if (l.hasPercent() && cbHeight < 0) return 0.f;
        return resolve(l, std::max(0.f, cbHeight));
    };
    if (!s.top.isAuto()) dy = vertical(s.top);
    else if (!s.bottom.isAuto()) dy = -vertical(s.bottom);
    box->relX = dx;
    box->relY = dy;
    box->x += dx;
    box->y += dy;
}

// --- Dispatch --------------------------------------------------------------------
void Layout::layoutBox(Box* box, const LayoutInput& in) {
    bool cacheable = box->isBfcRoot && !in.borderOverride;
    if (cacheable && box->cacheGeneration == generation && box->cacheAvail == in.availWidth &&
        box->cacheForceW == in.forceWidth && box->cacheForceH == in.forceHeight &&
        box->cacheCbH == in.cbHeight && box->cacheShrink == in.shrinkToFit) {
        auto it = escaped.find(box);
        if (it != escaped.end()) {
            std::vector<Box*> again = it->second;
            for (Box* b : again) registerPositioned(b);
        }
        return;
    }
    size_t logStart = registrations.size();
    box->positioned.clear();
    switch (box->type) {
    case BoxType::Replaced: layoutReplaced(box, in); break;
    case BoxType::Table: layoutTable(box, in); break;
    case BoxType::Flex: layoutFlex(box, in); break;
    case BoxType::Grid: layoutGrid(box, in); break;
    default: layoutBlock(box, in); break;
    }
    if (!box->positioned.empty()) layoutPositioned(box);
    if (cacheable) {
        box->cacheGeneration = generation;
        box->cacheAvail = in.availWidth;
        box->cacheForceW = in.forceWidth;
        box->cacheForceH = in.forceHeight;
        box->cacheCbH = in.cbHeight;
        box->cacheShrink = in.shrinkToFit;
        if (registrations.size() > logStart)
            escaped[box].assign(registrations.begin() + long(logStart), registrations.end());
        else if (!escaped.empty()) escaped.erase(box);
    }
}

void Layout::layoutReplaced(Box* box, const LayoutInput& in) {
    const ComputedStyle& s = *box->style;
    float cbW = in.availWidth;
    resolveEdges(box, cbW);
    float pbW = box->padding[1] + box->padding[3] + box->border[1] + box->border[3];
    float pbH = box->padding[0] + box->padding[2] + box->border[0] + box->border[2];
    float iw, ih, ratio;
    intrinsicSize(box, &iw, &ih, &ratio);
    box->intrinsicWidth = iw;
    box->intrinsicHeight = ih;
    if (s.aspectRatio > 0 && (ratio == 0 || box->replaced != ReplacedKind::Image)) ratio = s.aspectRatio;
    box->intrinsicRatio = ratio;
    bool wAuto = s.width.isAuto() || s.width.kind == Length::FitContent || s.width.kind == Length::MinContent ||
                 s.width.kind == Length::MaxContent;
    bool hAuto = s.height.isAuto() || (s.height.hasPercent() && in.cbHeight < 0) ||
                 s.height.kind >= Length::None;
    float w = wAuto ? -1 : contentWidthFor(box, s.width, cbW);
    float h = hAuto ? -1 : contentHeightFor(box, s.height, std::max(0.f, in.cbHeight));
    if (in.forceWidth >= 0) w = std::max(0.f, in.forceWidth - pbW);
    if (in.forceHeight >= 0) h = std::max(0.f, in.forceHeight - pbH);
    bool blockLevel = !box->inlineLevel && !isFloating(box) && !isOutOfFlow(box);
    bool stretches = box->replaced == ReplacedKind::Progress && false;
    (void)stretches;
    if (w < 0 && h < 0) {
        if (iw > 0 || ih > 0) {
            w = iw > 0 ? iw : (ratio > 0 ? ih * ratio : 300);
            h = ih > 0 ? ih : (ratio > 0 ? w / ratio : 150);
        } else if (ratio > 0 && box->replaced == ReplacedKind::Image && !box->image) {
            w = h = 0;
        } else if (ratio > 0) {
            // Only a ratio: as wide as the containing block allows.
            w = blockLevel ? std::max(0.f, cbW - pbW - box->margin[1] - box->margin[3]) : 300;
            h = w / ratio;
        } else {
            w = h = 0;
        }
    } else if (w < 0) {
        w = ratio > 0 ? h * ratio : (iw > 0 ? iw : 300);
    } else if (h < 0) {
        h = ratio > 0 ? w / ratio : (ih > 0 ? ih : 150);
    }
    // min/max, keeping the proportions when the other dimension is automatic
    float cw = clampWidth(box, w, cbW);
    if (cw != w && hAuto && in.forceHeight < 0 && ratio > 0) h = cw / ratio;
    w = in.forceWidth >= 0 ? w : cw;
    float ch = clampHeight(box, h, in.cbHeight);
    if (ch != h && wAuto && in.forceWidth < 0 && ratio > 0) w = clampWidth(box, ch * ratio, cbW);
    h = in.forceHeight >= 0 ? h : ch;
    box->w = w + pbW;
    box->h = h + pbH;
    if (blockLevel && in.forceWidth < 0) {
        float free = cbW - box->w - box->margin[1] - box->margin[3];
        bool la = s.margin[3].isAuto(), ra = s.margin[1].isAuto();
        if (free > 0) {
            if (la && ra) box->margin[3] = box->margin[1] = free / 2;
            else if (la) box->margin[3] = free;
            else if (ra) box->margin[1] = free;
        }
    }
    box->marginBottomPos = std::max(0.f, box->margin[2]);
    box->marginBottomNeg = std::min(0.f, box->margin[2]);
    box->selfCollapsing = false;
    // Text controls sit on the baseline of their text; other replaced boxes
    // stand on it with their bottom margin edge.
    box->hasBaseline = false;
    if (box->replaced == ReplacedKind::TextInput || box->replaced == ReplacedKind::Select) {
        Font font = FontCache::get(s);
        float textH = font.ascent + font.descent;
        box->baseline = box->lastBaseline = box->border[0] + box->padding[0] + (h - textH) / 2 + font.ascent;
        box->hasBaseline = true;
    }
}

Margins Layout::topMarginChain(Box* box, float cbWidth, int depth) {
    const ComputedStyle& s = *box->style;
    Margins m;
    if (!s.margin[0].isAuto()) m.add(resolve(s.margin[0], cbWidth));
    if (box->isTablePart() && box->type != BoxType::TableCaption) return Margins();
    bool joinable = box->type == BoxType::Block && !box->isBfcRoot && s.usedBorder(0) == 0 &&
                    resolve(s.padding[0], cbWidth) <= 0 && depth < 100;
    if (!joinable) return m;
    for (Box* c = box->firstChild; c; c = c->next) {
        if (c->type == BoxType::Marker || isOutOfFlow(c) || isFloating(c)) continue;
        if (c->inlineLevel) {
            if (c->collapsibleSpace) continue;
            break;
        }
        if (c->style->clear != Clear::None) break;
        m.add(topMarginChain(c, cbWidth, depth + 1));
        break;
    }
    return m;
}

void Layout::placeFloat(Box* c, Box* container, float y, FloatContext* fc, float bfcX, float bfcY) {
    float cw = container->contentWidth();
    LayoutInput in;
    in.availWidth = cw;
    in.shrinkToFit = true;
    layoutBox(c, in);
    float mw = c->marginBoxWidth(), mh = c->marginBoxHeight();
    bool left = c->style->floating == Float::Left;
    float fy = std::max(bfcY + y, fc->lastTop());
    if (c->style->clear != Clear::None) fy = std::max(fy, fc->clearY(c->style->clear));
    float fx = left ? bfcX : bfcX + cw - mw;
    for (int guard = 0; guard < 2000; guard++) {
        float l = bfcX, r = bfcX + cw;
        fc->band(fy, std::max(mh, 1.f), &l, &r);
        bool free = l <= bfcX && r >= bfcX + cw;
        if (r - l >= mw - 0.01f || free) {
            fx = left ? l : r - mw;
            break;
        }
        float next = fc->nextBottom(fy);
        if (next <= fy) break;
        fy = next;
    }
    c->x = fx - bfcX + container->contentLeft() + c->margin[3];
    c->y = fy - bfcY + container->contentTop() + c->margin[0];
    if (mw > 0 && mh > 0) fc->floats.push_back({fx, fy, mw, mh, left});
    applyRelative(c, cw, -1);
}

static void shiftContent(Box* box, float dy) {
    for (Box* c = box->firstChild; c; c = c->next)
        if (!isOutOfFlow(c)) c->y += dy;
    if (box->inlineContent) {
        for (LineBox& l : box->inlineContent->lines) l.y += dy;
        for (Fragment& f : box->inlineContent->fragments) f.y += dy;
    }
    box->baseline += dy;
    box->lastBaseline += dy;
}

float Layout::layoutBlockChildren(Box* box, FloatContext* fc, float bfcX, float bfcY, float cbHeight,
                                  bool topJoin, Margins* trailing) {
    float cw = box->contentWidth();
    float left = box->contentLeft(), top = box->contentTop();
    float y = 0;
    Margins pending;
    bool atTop = topJoin;
    bool firstRun = true;
    box->hasBaseline = false;
    if (box->inlineContent) {
        box->inlineContent->lines.clear();
        box->inlineContent->fragments.clear();
    }
    TextAlign align = box->style->textAlign;
    for (Box* c = box->firstChild; c;) {
        if (c->type == BoxType::Marker) {
            c = c->next;
            continue;
        }
        if (isOutOfFlow(c)) {
            c->staticX = left;
            c->staticY = top + y + pending.value();
            registerPositioned(c);
            c = c->next;
            continue;
        }
        if (c->inlineLevel) {
            bool real = false;
            for (Box* k = c; k && (k->inlineLevel || isFloating(k) || isOutOfFlow(k)) && !real; k = k->next)
                real = k->inlineLevel && !k->collapsibleSpace;
            if (!real) {
                c = c->next;
                continue;
            }
            float lineY = y + pending.value();
            size_t before = box->inlineContent ? box->inlineContent->lines.size() : 0;
            Box* next = nullptr;
            float h = layoutInlineRun(box, c, &next, top + lineY, fc, bfcX - left, bfcY - top, firstRun);
            firstRun = false;
            if (box->inlineContent && box->inlineContent->lines.size() > before) {
                const std::vector<LineBox>& lines = box->inlineContent->lines;
                if (!box->hasBaseline) {
                    box->baseline = lines[before].y + lines[before].baseline;
                    box->hasBaseline = true;
                }
                box->lastBaseline = lines.back().y + lines.back().baseline;
                y = lineY + h;
                pending = Margins();
                atTop = false;
            } else if (h > 0) {
                y = lineY + h;
                pending = Margins();
                atTop = false;
            }
            c = next;
            continue;
        }
        if (isFloating(c)) {
            placeFloat(c, box, y + pending.value(), fc, bfcX, bfcY);
            c = c->next;
            continue;
        }
        // An in-flow block-level box.
        Margins m = pending;
        m.add(topMarginChain(c, cw));
        float cy = atTop ? 0 : y + m.value();
        if (c->style->clear != Clear::None) {
            float clearTo = fc->clearY(c->style->clear) - bfcY;
            if (cy < clearTo) {
                cy = clearTo;
                atTop = false;
            }
        }
        LayoutInput in;
        in.availWidth = cw;
        in.cbHeight = cbHeight;
        in.floats = fc;
        float cx = 0;
        bool avoidsFloats = (c->isBfcRoot || c->type != BoxType::Block) && !fc->floats.empty();
        if (avoidsFloats) {
            // A box with its own formatting context is placed next to floats.
            for (int guard = 0; guard < 1000; guard++) {
                float l = bfcX, r = bfcX + cw;
                fc->band(bfcY + cy, 1, &l, &r);
                if (l <= bfcX && r >= bfcX + cw) break;
                float needed = 0;
                const ComputedStyle& cs = *c->style;
                if (cs.width.isFixed()) needed = cs.width.v;
                else if (c->type == BoxType::Table || c->type == BoxType::Replaced) {
                    float lo, hi;
                    outerIntrinsic(c, &lo, &hi);
                    needed = lo;
                }
                if (r - l >= needed && r - l > 0) {
                    cx = l - bfcX;
                    in.availWidth = r - l;
                    break;
                }
                float next = fc->nextBottom(bfcY + cy);
                if (next <= bfcY + cy) break;
                cy = next - bfcY;
                atTop = false;
            }
        }
        float ml = c->style->margin[3].isAuto() ? 0 : resolve(c->style->margin[3], cw);
        in.bfcX = bfcX + cx + ml;
        in.bfcY = bfcY + cy;
        layoutBox(c, in);
        c->x = left + cx + c->margin[3];
        c->y = top + cy;
        // The legacy block alignment of <center> and align attributes.
        if ((align == TextAlign::BlockCenter || align == TextAlign::BlockRight) &&
            c->marginBoxWidth() < in.availWidth - 0.01f && !c->style->margin[3].isAuto() &&
            !c->style->margin[1].isAuto())
            c->x += (in.availWidth - c->marginBoxWidth()) * (align == TextAlign::BlockCenter ? 0.5f : 1.f);
        if (c->selfCollapsing) {
            pending = m;
            pending.add(Margins{c->marginBottomPos, c->marginBottomNeg});
        } else {
            y = cy + c->h;
            pending = Margins{c->marginBottomPos, c->marginBottomNeg};
            atTop = false;
            if (c->hasBaseline) {
                if (!box->hasBaseline) {
                    box->baseline = c->y + c->baseline;
                    box->hasBaseline = true;
                }
                box->lastBaseline = c->y + c->lastBaseline;
            }
        }
        applyRelative(c, cw, cbHeight);
        c = c->next;
    }
    *trailing = pending;
    return y;
}

void Layout::layoutBlock(Box* box, const LayoutInput& in) {
    const ComputedStyle& s = *box->style;
    float cbW = in.availWidth;
    resolveEdges(box, cbW);
    if (in.borderOverride)
        for (int i = 0; i < 4; i++) box->border[i] = in.borderOverride[i];
    float pbW = box->padding[1] + box->padding[3] + box->border[1] + box->border[3];
    float pbH = box->padding[0] + box->padding[2] + box->border[0] + box->border[2];
    bool inFlow = !isFloating(box) && !isOutOfFlow(box) && !box->inlineLevel;
    float contentW;
    if (in.forceWidth >= 0) {
        contentW = std::max(0.f, in.forceWidth - pbW);
    } else {
        float fill = std::max(0.f, cbW - box->margin[1] - box->margin[3] - pbW);
        switch (s.width.kind) {
        case Length::Px: case Length::Percent: case Length::Calc:
            contentW = contentWidthFor(box, s.width, cbW);
            break;
        case Length::MinContent:
            intrinsic(box);
            contentW = box->minContent;
            break;
        case Length::MaxContent:
            intrinsic(box);
            contentW = box->maxContent;
            break;
        case Length::FitContent:
            contentW = shrinkToFit(box, fill);
            break;
        default:
            contentW = in.shrinkToFit || box->type == BoxType::TableCaption ? shrinkToFit(box, fill) : fill;
            if (box->type == BoxType::TableCaption) contentW = fill;
            break;
        }
        // aspect-ratio with a definite height and automatic width
        if (s.width.isAuto() && s.aspectRatio > 0 && s.height.isFixed())
            contentW = contentHeightFor(box, s.height, 0) * s.aspectRatio;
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
    // Height when it is known before the content is laid out.
    float definite = -1;
    if (in.forceHeight >= 0) {
        definite = std::max(0.f, in.forceHeight - pbH);
    } else if (s.height.isFixed()) {
        definite = clampHeight(box, contentHeightFor(box, s.height, 0), in.cbHeight);
    } else if (s.height.hasPercent() && in.cbHeight >= 0) {
        definite = clampHeight(box, contentHeightFor(box, s.height, in.cbHeight), in.cbHeight);
    } else if (s.height.isAuto() && s.aspectRatio > 0 && !s.width.isAuto()) {
        definite = clampHeight(box, contentW / s.aspectRatio, in.cbHeight);
    }
    FloatContext own;
    FloatContext* fc = in.floats;
    float bx = in.bfcX, by = in.bfcY;
    if (box->isBfcRoot || !fc) {
        fc = &own;
        bx = by = 0;
    }
    bool isIcbChild = box->parent == icb;
    bool topJoin = !box->isBfcRoot && box->border[0] == 0 && box->padding[0] == 0 && !isIcbChild &&
                   box->type == BoxType::Block;
    Margins trailing;
    float contentH = layoutBlockChildren(box, fc, bx + box->contentLeft(), by + box->contentTop(), definite,
                                         topJoin, &trailing);
    bool minHeightZero = s.minHeight.isAuto() || s.minHeight.isZero();
    bool bottomJoin = !box->isBfcRoot && box->border[2] == 0 && box->padding[2] == 0 && definite < 0 &&
                      minHeightZero && !isIcbChild && box->type == BoxType::Block;
    if (!bottomJoin) contentH = std::max(0.f, contentH + trailing.value());
    if (fc == &own) contentH = std::max(contentH, own.bottom() - box->contentTop());
    float height = definite >= 0 ? definite : clampHeight(box, contentH, in.cbHeight);
    box->h = height + pbH;
    Margins mb;
    mb.add(box->margin[2]);
    if (bottomJoin) mb.add(trailing);
    box->marginBottomPos = mb.pos;
    box->marginBottomNeg = mb.neg;
    bool hasLines = box->inlineContent && !box->inlineContent->lines.empty();
    box->selfCollapsing = topJoin && bottomJoin && box->h == 0 && contentH == 0 && !hasLines && inFlow;
    if (box->selfCollapsing) {
        // Its own margins collapse through it.
        Margins through = topMarginChain(box, cbW);
        box->marginBottomPos = std::max(box->marginBottomPos, through.pos);
        box->marginBottomNeg = std::min(box->marginBottomNeg, through.neg);
    }
    // Buttons centre their content vertically.
    Element* e = box->element();
    if (e && !box->isPseudo && (e->is(T_button) || e->is(T_input)) && height > contentH)
        shiftContent(box, (height - contentH) / 2);
    // Outside list markers hang to the left of the first line.
    if (box->isListItem)
        for (Box* m = box->firstChild; m; m = m->next) {
            if (m->type != BoxType::Marker) continue;
            m->font = FontCache::get(*m->style);
            m->w = FontCache::width(m->font, m->text.data(), m->text.size());
            m->h = m->font.ascent + m->font.descent;
            float gap = std::round(m->font.size * 0.45f);
            // Find the first line, also inside leading child blocks.
            float baselineY = box->contentTop() + m->font.ascent;
            if (box->hasBaseline) baselineY = box->baseline;
            m->x = box->contentLeft() - m->w - gap;
            if (box->style->rtl) m->x = box->w - box->border[1] - box->padding[1] + gap;
            m->y = baselineY - m->font.ascent;
            break;
        }
}

// --- LayoutTree ------------------------------------------------------------------
namespace {

struct Extent {
    float x0, y0, x1, y1;
};

// Scrollable overflow: fills in scrollWidth/scrollHeight of scroll containers
// and returns the extent of the subtree relative to the box.
Extent computeOverflow(Box* box, int depth) {
    Extent e{0, 0, box->w, box->h};
    if (depth > kMaxBoxDepth + 8) return e;
    Extent content = e;
    auto include = [&](float x0, float y0, float x1, float y1) {
        content.x0 = std::min(content.x0, x0);
        content.y0 = std::min(content.y0, y0);
        content.x1 = std::max(content.x1, x1);
        content.y1 = std::max(content.y1, y1);
    };
    if (box->inlineContent)
        for (const Fragment& f : box->inlineContent->fragments) include(f.x, f.y, f.x + f.w, f.y + f.h);
    for (Box* c = box->firstChild; c; c = c->next) {
        if (c->style->position == Position::Fixed) {
            computeOverflow(c, depth + 1);
            continue;
        }
        Extent ce = computeOverflow(c, depth + 1);
        // Margins count for the scrollable area of the parent.
        float mr = std::max(0.f, c->margin[1]), mbottom = std::max(0.f, c->margin[2]);
        if (c->type == BoxType::Inline || c->type == BoxType::Text) mr = mbottom = 0;
        include(c->x + ce.x0, c->y + ce.y0, c->x + ce.x1 + mr, c->y + ce.y1 + mbottom);
    }
    bool clips = box->style->clipsOverflow();
    if (clips) {
        float padL = box->border[3], padT = box->border[0];
        box->scrollWidth = std::max(box->w - box->border[1] - box->border[3], content.x1 + box->padding[1] - padL);
        box->scrollHeight = std::max(box->h - box->border[0] - box->border[2], content.y1 + box->padding[2] - padT);
        // Keep an earlier scroll position within the new limits.
        float maxX = std::max(0.f, box->scrollWidth - (box->w - box->border[1] - box->border[3]));
        float maxY = std::max(0.f, box->scrollHeight - (box->h - box->border[0] - box->border[2]));
        box->scrollX = std::max(0.f, std::min(box->scrollX, maxX));
        box->scrollY = std::max(0.f, std::min(box->scrollY, maxY));
        return e;
    }
    return content;
}

}  // namespace

void LayoutTree::layout(float viewportWidth, float viewportHeight) {
    viewportW_ = viewportWidth;
    viewportH_ = viewportHeight;
    docWidth_ = viewportWidth;
    docHeight_ = 0;
    if (!root_ || !root_->firstChild) return;
    Layout l{this, engine_, host_, viewportWidth, viewportHeight, root_, ++generation_, {}, {}};
    root_->x = root_->y = 0;
    root_->w = viewportWidth;
    root_->h = viewportHeight;
    root_->positioned.clear();
    Box* rootBox = root_->firstChild;
    LayoutInput in;
    in.availWidth = viewportWidth;
    in.cbHeight = viewportHeight;
    l.layoutBox(rootBox, in);
    rootBox->x = rootBox->margin[3];
    rootBox->y = rootBox->margin[0];
    l.applyRelative(rootBox, viewportWidth, viewportHeight);
    l.layoutPositioned(root_);
    Extent e = computeOverflow(rootBox, 0);
    float right = rootBox->x + e.x1 + std::max(0.f, rootBox->margin[1]);
    float bottom = rootBox->y + e.y1 + std::max(0.f, rootBox->margin[2]);
    for (Box* b : root_->positioned) {
        if (b->style->position == Position::Fixed) continue;
        float x, y;
        absolutePosition(b, &x, &y);
        right = std::max(right, x + b->w);
        bottom = std::max(bottom, y + b->h);
    }
    docWidth_ = std::max(viewportWidth, right);
    docHeight_ = std::max(0.f, bottom);
}

void LayoutTree::absolutePosition(const Box* box, float* x, float* y, bool withScroll) const {
    float ax = 0, ay = 0;
    for (const Box* b = box; b; b = b->parent) {
        ax += b->x;
        ay += b->y;
        if (withScroll && b->parent && b->parent->isScrollContainer) {
            ax -= b->parent->scrollX;
            ay -= b->parent->scrollY;
        }
    }
    *x = ax;
    *y = ay;
}

bool LayoutTree::elementRect(const Element* e, float* x, float* y, float* w, float* h) const {
    Box* box = boxFor(e);
    if (!box) return false;
    if (box->type != BoxType::Inline && box->type != BoxType::LineBreak) {
        absolutePosition(box, x, y);
        *w = box->w;
        *h = box->h;
        return true;
    }
    Box* container = box->parent;
    while (container && (container->type == BoxType::Inline)) container = container->parent;
    if (!container || !container->inlineContent) return false;
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (const Fragment& f : container->inlineContent->fragments)
        if (f.box == box) {
            x0 = std::min(x0, f.x), y0 = std::min(y0, f.y);
            x1 = std::max(x1, f.x + f.w), y1 = std::max(y1, f.y + f.h);
        }
    if (x1 < x0) return false;
    float cx, cy;
    absolutePosition(container, &cx, &cy);
    *x = cx + x0;
    *y = cy + y0;
    *w = x1 - x0;
    *h = y1 - y0;
    return true;
}

}  // namespace web
