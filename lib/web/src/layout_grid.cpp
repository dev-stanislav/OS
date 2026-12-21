// Grid layout: explicit and implicit tracks, placement (lines, spans, areas,
// automatic), track sizing with fixed, fr, auto, minmax() and content sizes.
#include <functional>

#include "layout_impl.h"

namespace web {

namespace {

constexpr int kMaxTracks = 1000;

struct Track {
    GridTrack def;
    float base = 0, limit = 1e30f;
    float pos = 0;
    bool flexible() const { return def.maxKind == GridTrack::Fr; }
    bool intrinsicMin() const {
        return def.minKind == GridTrack::Auto || def.minKind == GridTrack::MinContent ||
               def.minKind == GridTrack::MaxContent;
    }
    bool intrinsicMax() const {
        return def.maxKind == GridTrack::Auto || def.maxKind == GridTrack::MinContent ||
               def.maxKind == GridTrack::MaxContent || def.maxKind == GridTrack::FitContent;
    }
};

struct GridItem {
    Box* box;
    int col = -1, row = -1, colSpan = 1, rowSpan = 1;   // -1: not placed yet
    float minW = 0, maxW = 0;                           // outer intrinsic widths
};

struct Axis {
    std::vector<Track> tracks;
    int explicitCount = 0;
};

// Expands a template for the available size (auto-fill / auto-fit).
std::vector<GridTrack> expandTemplate(const Layout& L, const GridTemplate& tpl, float available, float gap,
                                      std::vector<std::pair<std::string, int>>* names) {
    std::vector<GridTrack> out;
    *names = tpl.lineNames;
    if (tpl.autoStart < 0) return tpl.tracks;
    // How many repetitions fit: needs definite sizes in the repeated part.
    float fixedOther = 0, repeatSize = 0;
    int otherCount = 0;
    auto sizeOf = [&](const GridTrack& t) {
        if (t.maxKind == GridTrack::Fixed) return L.resolve(t.max, std::max(0.f, available));
        if (t.minKind == GridTrack::Fixed) return L.resolve(t.min, std::max(0.f, available));
        return 0.f;
    };
    for (int i = 0; i < int(tpl.tracks.size()); i++) {
        bool repeated = i >= tpl.autoStart && i < tpl.autoStart + tpl.autoCount;
        if (repeated) repeatSize += sizeOf(tpl.tracks[size_t(i)]);
        else {
            fixedOther += sizeOf(tpl.tracks[size_t(i)]);
            otherCount++;
        }
    }
    int repeats = 1;
    if (available >= 0 && repeatSize > 0) {
        float room = available - fixedOther - gap * float(otherCount);
        float per = repeatSize + gap * float(tpl.autoCount);
        repeats = std::max(1, int(std::floor((room + gap) / per + 0.0001f)));
    }
    repeats = std::min(repeats, kMaxTracks / std::max(1, tpl.autoCount));
    int shift = (repeats - 1) * tpl.autoCount;
    for (int i = 0; i < int(tpl.tracks.size()); i++) {
        bool repeated = i >= tpl.autoStart && i < tpl.autoStart + tpl.autoCount;
        if (!repeated) {
            out.push_back(tpl.tracks[size_t(i)]);
            continue;
        }
        if (i == tpl.autoStart)
            for (int r = 0; r < repeats; r++)
                for (int k = 0; k < tpl.autoCount; k++) out.push_back(tpl.tracks[size_t(tpl.autoStart + k)]);
    }
    for (auto& name : *names)
        if (name.second >= tpl.autoStart + tpl.autoCount) name.second += shift;
    return out;
}

}  // namespace

void Layout::layoutGrid(Box* box, const LayoutInput& in) {
    const ComputedStyle& s = *box->style;
    const GridStyle& g = s.gridStyle();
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
    float colGap = s.columnGap.kind == Length::Normal ? 0 : resolve(s.columnGap, contentW);
    float rowGap = s.rowGap.kind == Length::Normal ? 0 : resolve(s.rowGap, std::max(0.f, definiteH));

    // Explicit grid.
    std::vector<std::pair<std::string, int>> colNames, rowNames;
    std::vector<GridTrack> colDefs = expandTemplate(*this, g.columns, contentW, colGap, &colNames);
    std::vector<GridTrack> rowDefs = expandTemplate(*this, g.rows, definiteH, rowGap, &rowNames);
    int areaCols = g.areas.empty() ? 0 : int(g.areas[0].size());
    int explicitCols = std::min(kMaxTracks, std::max(int(colDefs.size()), areaCols));
    int explicitRows = std::min(kMaxTracks, std::max(int(rowDefs.size()), int(g.areas.size())));

    // Resolves one placement axis; returns false when it is automatic.
    auto namedLine = [&](const std::string& name, bool column, bool end, int* line) {
        // Area names give <name>-start / <name>-end lines.
        for (size_t r = 0; r < g.areas.size(); r++)
            for (size_t c = 0; c < g.areas[r].size(); c++) {
                if (g.areas[r][c] != name) continue;
                int lo = column ? int(c) : int(r), hi = lo;
                for (size_t r2 = 0; r2 < g.areas.size(); r2++)
                    for (size_t c2 = 0; c2 < g.areas[r2].size(); c2++)
                        if (g.areas[r2][c2] == name) {
                            int v = column ? int(c2) : int(r2);
                            lo = std::min(lo, v);
                            hi = std::max(hi, v);
                        }
                *line = end ? hi + 1 : lo;
                return true;
            }
        const auto& names = column ? colNames : rowNames;
        for (const auto& n : names)
            if (n.first == name || n.first == name + (end ? "-end" : "-start")) {
                *line = n.second;
                return true;
            }
        return false;
    };
    auto resolveAxis = [&](const GridLine& a, const GridLine& b, bool column, int* start, int* span) {
        int explicitCount = column ? explicitCols : explicitRows;
        auto lineOf = [&](const GridLine& l, bool end, int* out) {
            if (l.kind == GridLine::Line) {
                *out = l.value > 0 ? l.value - 1 : explicitCount + 1 + l.value;
                return true;
            }
            if (l.kind == GridLine::Name) return namedLine(l.name, column, end, out);
            return false;
        };
        int s0 = 0, e0 = 0;
        bool hasStart = lineOf(a, false, &s0), hasEnd = lineOf(b, true, &e0);
        *span = 1;
        if (hasStart && hasEnd) {
            if (e0 < s0) std::swap(s0, e0);
            if (e0 == s0) e0 = s0 + 1;
            *start = s0;
            *span = e0 - s0;
        } else if (hasStart) {
            *start = s0;
            if (b.kind == GridLine::Span) *span = b.value;
        } else if (hasEnd) {
            int sp = a.kind == GridLine::Span ? a.value : 1;
            *start = e0 - sp;
            *span = sp;
        } else {
            if (a.kind == GridLine::Span) *span = a.value;
            else if (b.kind == GridLine::Span) *span = b.value;
            *span = std::max(1, std::min(*span, kMaxTracks));
            return false;
        }
        if (*start < 0) {
            *span = std::max(1, *span + *start);
            *start = 0;
        }
        *start = std::min(*start, kMaxTracks - 1);
        *span = std::max(1, std::min(*span, kMaxTracks - *start));
        return true;
    };

    std::vector<GridItem> items;
    for (Box* c = box->firstChild; c; c = c->next) {
        if (c->type == BoxType::Marker) continue;
        if (isOutOfFlow(c)) {
            c->staticX = box->contentLeft();
            c->staticY = box->contentTop();
            registerPositioned(c);
            continue;
        }
        GridItem it;
        it.box = c;
        items.push_back(it);
        if (items.size() >= 20000) break;
    }
    std::stable_sort(items.begin(), items.end(),
                     [](const GridItem& a, const GridItem& b) { return a.box->style->order < b.box->style->order; });

    // Placement.
    int ncols = std::max(1, explicitCols), nrows = std::max(explicitRows, 0);
    std::vector<std::vector<bool>> occupied;
    auto ensure = [&](int rows, int cols) {
        ncols = std::max(ncols, std::min(cols, kMaxTracks));
        nrows = std::max(nrows, std::min(rows, kMaxTracks * 20));
        if (int(occupied.size()) < nrows) occupied.resize(size_t(nrows));
        for (auto& r : occupied)
            if (int(r.size()) < ncols) r.resize(size_t(ncols), false);
    };
    auto isFree = [&](int r, int c, int rs, int cspan) {
        for (int y = r; y < r + rs; y++) {
            if (y >= int(occupied.size())) continue;
            for (int x = c; x < c + cspan; x++)
                if (x < int(occupied[size_t(y)].size()) && occupied[size_t(y)][size_t(x)]) return false;
        }
        return true;
    };
    auto occupy = [&](GridItem& it) {
        ensure(it.row + it.rowSpan, it.col + it.colSpan);
        for (int y = it.row; y < it.row + it.rowSpan && y < int(occupied.size()); y++)
            for (int x = it.col; x < it.col + it.colSpan && x < ncols; x++) occupied[size_t(y)][size_t(x)] = true;
    };
    bool columnFlow = g.autoFlowColumn;
    struct Pending { bool hasCol, hasRow; };
    std::vector<Pending> pending(items.size());
    for (size_t i = 0; i < items.size(); i++) {
        GridItem& it = items[i];
        const GridStyle& gs = it.box->style->gridStyle();
        int c0 = 0, r0 = 0;
        bool hasCol = resolveAxis(gs.columnStart, gs.columnEnd, true, &c0, &it.colSpan);
        bool hasRow = resolveAxis(gs.rowStart, gs.rowEnd, false, &r0, &it.rowSpan);
        pending[i] = {hasCol, hasRow};
        if (hasCol) it.col = c0;
        if (hasRow) it.row = r0;
        if (hasCol) ensure(nrows, it.col + it.colSpan);
        if (!columnFlow) it.colSpan = std::min(it.colSpan, std::max(ncols, it.colSpan));
        if (hasCol && hasRow) occupy(it);
    }
    ensure(nrows, ncols);
    // Items locked to a row (or a column in column flow).
    for (size_t i = 0; i < items.size(); i++) {
        GridItem& it = items[i];
        bool lockedMajor = columnFlow ? pending[i].hasCol : pending[i].hasRow;
        bool lockedMinor = columnFlow ? pending[i].hasRow : pending[i].hasCol;
        if (!lockedMajor || lockedMinor) continue;
        if (!columnFlow) {
            ensure(it.row + it.rowSpan, std::max(ncols, it.colSpan));
            int c = 0;
            while (!isFree(it.row, c, it.rowSpan, it.colSpan) && c < kMaxTracks) c++;
            it.col = c;
        } else {
            int r = 0;
            while (!isFree(r, it.col, it.rowSpan, it.colSpan) && r < kMaxTracks * 20) r++;
            it.row = r;
        }
        occupy(it);
    }
    // Automatic placement.
    int cursorR = 0, cursorC = 0;
    for (size_t i = 0; i < items.size(); i++) {
        GridItem& it = items[i];
        if (it.col >= 0 && it.row >= 0) continue;
        if (g.autoFlowDense) cursorR = cursorC = 0;
        if (!columnFlow) {
            ensure(nrows, std::max(ncols, it.colSpan));
            if (it.col >= 0) {
                // A fixed column: the next row in which it is free.
                int r = it.col < cursorC ? cursorR + 1 : cursorR;
                while (!isFree(r, it.col, it.rowSpan, it.colSpan) && r < kMaxTracks * 20) r++;
                it.row = r;
                cursorR = r;
                cursorC = it.col;
            } else {
                int r = cursorR, c = cursorC;
                for (int guard = 0; guard < 4000000; guard++) {
                    if (c + it.colSpan > ncols) {
                        c = 0;
                        r++;
                    }
                    if (isFree(r, c, it.rowSpan, it.colSpan) || r >= kMaxTracks * 20) break;
                    c++;
                }
                it.row = r;
                it.col = c;
                cursorR = r;
                cursorC = c + it.colSpan;
            }
        } else {
            int rowsLimit = std::max(1, std::max(nrows, it.rowSpan));
            ensure(rowsLimit, ncols);
            if (it.row >= 0) {
                int c = it.row < cursorR ? cursorC + 1 : cursorC;
                while (!isFree(it.row, c, it.rowSpan, it.colSpan) && c < kMaxTracks) c++;
                it.col = c;
                cursorC = c;
                cursorR = it.row;
            } else {
                int r = cursorR, c = cursorC;
                for (int guard = 0; guard < 4000000; guard++) {
                    if (r + it.rowSpan > rowsLimit) {
                        r = 0;
                        c++;
                    }
                    if (isFree(r, c, it.rowSpan, it.colSpan) || c >= kMaxTracks) break;
                    r++;
                }
                it.row = r;
                it.col = std::min(c, kMaxTracks - 1);
                cursorC = c;
                cursorR = r + it.rowSpan;
            }
        }
        occupy(it);
    }
    ensure(nrows, ncols);
    for (GridItem& it : items) {
        it.col = std::max(0, std::min(it.col, ncols - 1));
        it.row = std::max(0, std::min(it.row, std::max(0, nrows - 1)));
        it.colSpan = std::max(1, std::min(it.colSpan, ncols - it.col));
        it.rowSpan = std::max(1, std::min(it.rowSpan, std::max(1, nrows - it.row)));
    }
    if (items.empty()) nrows = explicitRows;

    // Tracks.
    auto makeTracks = [&](const std::vector<GridTrack>& defs, const std::vector<GridTrack>& autos, int count) {
        std::vector<Track> tracks(size_t(std::max(0, count)));
        for (size_t i = 0; i < tracks.size(); i++) {
            if (i < defs.size()) tracks[i].def = defs[i];
            else if (!autos.empty()) tracks[i].def = autos[(i - defs.size()) % autos.size()];
        }
        return tracks;
    };
    std::vector<Track> cols = makeTracks(colDefs, g.autoColumns, ncols);
    std::vector<Track> rows = makeTracks(rowDefs, g.autoRows, nrows);
    // auto-fit: empty repeated columns collapse.
    if (g.columns.autoFit && g.columns.autoStart >= 0) {
        std::vector<bool> used(cols.size(), false);
        for (const GridItem& it : items)
            for (int k = it.col; k < it.col + it.colSpan; k++) used[size_t(k)] = true;
        for (size_t i = 0; i < cols.size() && i < colDefs.size(); i++)
            if (!used[i]) {
                cols[i].def = GridTrack();
                cols[i].def.minKind = cols[i].def.maxKind = GridTrack::Fixed;
                cols[i].def.min = cols[i].def.max = Length::px(0);
            }
    }

    // Sizes one axis.  `contribution(item, wantMax)` gives the outer size an
    // item needs; `available` < 0 means indefinite.
    auto sizeTracks = [&](std::vector<Track>& tracks, float available, float gap, bool columns,
                          const std::function<float(const GridItem&, bool)>& contribution, Align contentAlign) {
        size_t n = tracks.size();
        if (!n) return 0.f;
        float percentBase = std::max(0.f, available);
        for (Track& t : tracks) {
            t.base = t.def.minKind == GridTrack::Fixed ? resolve(t.def.min, percentBase) : 0;
            if (t.def.maxKind == GridTrack::Fixed) t.limit = resolve(t.def.max, percentBase);
            else t.limit = 1e30f;
            if (t.limit < t.base) t.limit = t.base;
            // Percentages of an indefinite size behave as auto.
            if (available < 0 && t.def.minKind == GridTrack::Fixed && t.def.min.hasPercent()) t.def.minKind = GridTrack::Auto;
            if (available < 0 && t.def.maxKind == GridTrack::Fixed && t.def.max.hasPercent()) {
                t.def.maxKind = GridTrack::Auto;
                t.limit = 1e30f;
            }
        }
        // Items in a single track, then spanning items by span.
        for (int pass = 0; pass < 2; pass++) {
            for (const GridItem& it : items) {
                int start = columns ? it.col : it.row, span = columns ? it.colSpan : it.rowSpan;
                if ((span == 1) != (pass == 0)) continue;
                bool anyIntrinsic = false, anyFlexible = false;
                for (int k = start; k < start + span; k++) {
                    anyIntrinsic = anyIntrinsic || tracks[size_t(k)].intrinsicMin() || tracks[size_t(k)].intrinsicMax();
                    anyFlexible = anyFlexible || tracks[size_t(k)].flexible();
                }
                if (!anyIntrinsic && !anyFlexible) continue;
                float minC = contribution(it, false), maxC = contribution(it, true);
                if (span == 1) {
                    Track& t = tracks[size_t(start)];
                    if (t.intrinsicMin() || t.flexible()) {
                        float want = t.def.minKind == GridTrack::MaxContent ? maxC : minC;
                        if (t.flexible() && t.def.minKind == GridTrack::Fixed) want = 0;
                        t.base = std::max(t.base, want);
                    }
                    if (t.intrinsicMax()) {
                        float want = t.def.maxKind == GridTrack::MinContent ? minC : maxC;
                        if (t.def.maxKind == GridTrack::FitContent)
                            want = std::min(maxC, std::max(minC, resolve(t.def.max, percentBase)));
                        t.limit = t.limit > 1e29f ? want : std::max(t.limit, want);
                    }
                    if (t.limit < t.base) t.limit = t.base;
                } else if (!anyFlexible) {
                    float haveBase = gap * float(span - 1), haveLimit = haveBase;
                    int growable = 0;
                    for (int k = start; k < start + span; k++) {
                        Track& t = tracks[size_t(k)];
                        haveBase += t.base;
                        haveLimit += t.limit > 1e29f ? t.base : t.limit;
                        growable += t.intrinsicMin() || t.intrinsicMax();
                    }
                    if (minC > haveBase && growable) {
                        float extra = (minC - haveBase) / float(growable);
                        for (int k = start; k < start + span; k++) {
                            Track& t = tracks[size_t(k)];
                            if (t.intrinsicMin() || t.intrinsicMax()) t.base += extra;
                            if (t.limit < t.base) t.limit = t.base;
                        }
                    }
                    if (maxC > haveLimit && growable) {
                        float extra = (maxC - haveLimit) / float(growable);
                        for (int k = start; k < start + span; k++) {
                            Track& t = tracks[size_t(k)];
                            if (!t.intrinsicMax()) continue;
                            t.limit = (t.limit > 1e29f ? t.base : t.limit) + extra;
                        }
                    }
                }
            }
        }
        for (Track& t : tracks)
            if (t.limit > 1e29f && !t.flexible()) t.limit = t.base;
        float gaps = gap * float(n - 1);
        // Maximise: grow the tracks to their limits while space remains.
        if (available >= 0) {
            float free = available - gaps;
            for (Track& t : tracks) free -= t.base;
            for (int round = 0; round < 32 && free > 0.01f; round++) {
                int growable = 0;
                for (Track& t : tracks) growable += !t.flexible() && t.base < t.limit;
                if (!growable) break;
                float share = free / float(growable);
                for (Track& t : tracks) {
                    if (t.flexible() || t.base >= t.limit) continue;
                    float add = std::min(share, t.limit - t.base);
                    t.base += add;
                    free -= add;
                }
            }
        } else {
            for (Track& t : tracks)
                if (!t.flexible()) t.base = std::max(t.base, t.limit);
        }
        // Flexible tracks.
        float frSum = 0;
        for (Track& t : tracks)
            if (t.flexible()) frSum += t.def.max.v;
        if (frSum > 0) {
            float frSize = 0;
            if (available >= 0) {
                // Tracks whose base exceeds their share stop being flexible.
                std::vector<bool> rigid(n, false);
                for (int round = 0; round < 32; round++) {
                    float space = available - gaps, sum = 0;
                    for (size_t i = 0; i < n; i++) {
                        if (tracks[i].flexible() && !rigid[i]) sum += tracks[i].def.max.v;
                        else space -= tracks[i].base;
                    }
                    frSize = sum > 0 ? std::max(0.f, space) / std::max(sum, 1.f) : 0;
                    bool changed = false;
                    for (size_t i = 0; i < n; i++)
                        if (tracks[i].flexible() && !rigid[i] && tracks[i].base > frSize * tracks[i].def.max.v) {
                            rigid[i] = true;
                            changed = true;
                        }
                    if (!changed) break;
                }
                for (size_t i = 0; i < n; i++)
                    if (tracks[i].flexible() && !rigid[i]) tracks[i].base = frSize * tracks[i].def.max.v;
            } else {
                // Indefinite: the largest content per fraction decides.
                for (Track& t : tracks)
                    if (t.flexible() && t.def.max.v > 0) frSize = std::max(frSize, t.base / std::max(1.f, t.def.max.v));
                for (const GridItem& it : items) {
                    int start = columns ? it.col : it.row, span = columns ? it.colSpan : it.rowSpan;
                    float fr = 0, fixed = gap * float(span - 1);
                    for (int k = start; k < start + span; k++) {
                        if (tracks[size_t(k)].flexible()) fr += tracks[size_t(k)].def.max.v;
                        else fixed += tracks[size_t(k)].base;
                    }
                    if (fr > 0) frSize = std::max(frSize, (contribution(it, true) - fixed) / std::max(1.f, fr));
                }
                for (Track& t : tracks)
                    if (t.flexible()) t.base = std::max(t.base, frSize * t.def.max.v);
            }
        }
        // Stretch auto tracks into the space that is left.
        float total = gaps;
        for (Track& t : tracks) total += t.base;
        if (available >= 0 && total < available && (contentAlign == Align::Normal || contentAlign == Align::Stretch)) {
            int autos = 0;
            for (Track& t : tracks) autos += t.def.maxKind == GridTrack::Auto;
            if (autos) {
                float add = (available - total) / float(autos);
                for (Track& t : tracks)
                    if (t.def.maxKind == GridTrack::Auto) t.base += add;
                total = available;
            }
        }
        // Positions with content alignment.
        float free = available >= 0 ? available - total : 0;
        float offset = 0, between = 0;
        switch (contentAlign) {
        case Align::End: case Align::FlexEnd: case Align::Right: offset = free; break;
        case Align::Center: offset = free / 2; break;
        case Align::SpaceBetween: if (free > 0 && n > 1) between = free / float(n - 1); break;
        case Align::SpaceAround: if (free > 0) { between = free / float(n); offset = between / 2; } break;
        case Align::SpaceEvenly: if (free > 0) { between = free / float(n + 1); offset = between; } break;
        default: break;
        }
        float pos = offset;
        for (Track& t : tracks) {
            t.pos = pos;
            pos += t.base + gap + between;
        }
        return total;
    };

    for (GridItem& it : items) {
        resolveEdges(it.box, contentW);
        outerIntrinsic(it.box, &it.minW, &it.maxW);
    }
    sizeTracks(cols, contentW, colGap, true,
               [&](const GridItem& it, bool wantMax) { return wantMax ? it.maxW : it.minW; }, s.justifyContent);

    auto areaWidth = [&](const GridItem& it) {
        const Track& last = cols[size_t(it.col + it.colSpan - 1)];
        return last.pos + last.base - cols[size_t(it.col)].pos;
    };
    auto justifyOf = [&](const GridItem& it) {
        Align a = it.box->style->justifySelf == Align::Auto ? s.justifyItems : it.box->style->justifySelf;
        return a == Align::Auto || a == Align::Normal ? Align::Stretch : a;
    };
    auto alignOf = [&](const GridItem& it) {
        Align a = it.box->style->alignSelf == Align::Auto ? s.alignItems : it.box->style->alignSelf;
        return a == Align::Auto || a == Align::Normal ? Align::Stretch : a;
    };
    // Lay the items out at their column width to learn their heights.
    auto layoutItem = [&](const GridItem& it, float forceH) {
        Box* c = it.box;
        const ComputedStyle& cs = *c->style;
        float aw = areaWidth(it);
        LayoutInput ci;
        ci.availWidth = aw;
        ci.cbHeight = forceH >= 0 ? forceH : -1;
        bool stretchW = justifyOf(it) == Align::Stretch && cs.width.isAuto() && !cs.margin[1].isAuto() &&
                        !cs.margin[3].isAuto() && c->type != BoxType::Replaced;
        if (stretchW) {
            float w = std::max(0.f, aw - c->margin[1] - c->margin[3]);
            float pb = c->padding[1] + c->padding[3] + c->border[1] + c->border[3];
            ci.forceWidth = clampWidth(c, w - pb, aw) + pb;
        } else {
            ci.shrinkToFit = true;
        }
        if (forceH >= 0) ci.forceHeight = forceH;
        layoutBox(c, ci);
    };
    for (const GridItem& it : items) layoutItem(it, -1);
    float rowsTotal = sizeTracks(rows, definiteH, rowGap, false,
                                 [&](const GridItem& it, bool) { return it.box->marginBoxHeight(); }, s.alignContent);
    float contentH = definiteH >= 0 ? definiteH : clampHeight(box, rowsTotal, in.cbHeight);
    if (definiteH < 0 && contentH > rowsTotal && !rows.empty()) {
        // min-height made the grid taller: size the rows again in that space.
        sizeTracks(rows, contentH, rowGap, false,
                   [&](const GridItem& it, bool) { return it.box->marginBoxHeight(); }, s.alignContent);
    }
    // Place the items in their areas.
    float left = box->contentLeft(), top = box->contentTop();
    for (const GridItem& it : items) {
        Box* c = it.box;
        const ComputedStyle& cs = *c->style;
        if (rows.empty()) break;
        const Track& lastRow = rows[size_t(it.row + it.rowSpan - 1)];
        float ax = cols[size_t(it.col)].pos, ay = rows[size_t(it.row)].pos;
        float aw = areaWidth(it), ah = lastRow.pos + lastRow.base - ay;
        Align ja = justifyOf(it), aa = alignOf(it);
        bool stretchH = aa == Align::Stretch && cs.height.isAuto() && !cs.margin[0].isAuto() &&
                        !cs.margin[2].isAuto() && c->type != BoxType::Replaced;
        if (stretchH) {
            float h = std::max(0.f, ah - c->margin[0] - c->margin[2]);
            float pb = c->padding[0] + c->padding[2] + c->border[0] + c->border[2];
            h = clampHeight(c, h - pb, ah) + pb;
            if (std::fabs(h - c->h) > 0.01f) layoutItem(it, h);
        }
        float freeX = aw - c->marginBoxWidth(), freeY = ah - c->marginBoxHeight();
        float x = c->margin[3], y = c->margin[0];
        bool autoL = cs.margin[3].isAuto(), autoR = cs.margin[1].isAuto();
        bool autoT = cs.margin[0].isAuto(), autoB = cs.margin[2].isAuto();
        if (autoL && autoR) x += std::max(0.f, freeX) / 2;
        else if (autoL) x += std::max(0.f, freeX);
        else if (!autoR) {
            if (ja == Align::Center) x += freeX / 2;
            else if (ja == Align::End || ja == Align::FlexEnd || ja == Align::Right) x += freeX;
        }
        if (autoT && autoB) y += std::max(0.f, freeY) / 2;
        else if (autoT) y += std::max(0.f, freeY);
        else if (!autoB) {
            if (aa == Align::Center) y += freeY / 2;
            else if (aa == Align::End || aa == Align::FlexEnd) y += freeY;
        }
        c->x = left + ax + x;
        c->y = top + ay + y;
        applyRelative(c, aw, ah);
    }
    box->h = contentH + pbH;
    box->marginBottomPos = std::max(0.f, box->margin[2]);
    box->marginBottomNeg = std::min(0.f, box->margin[2]);
    box->selfCollapsing = false;
    box->hasBaseline = false;
    for (const GridItem& it : items)
        if (it.row == 0 && it.box->hasBaseline) {
            box->baseline = it.box->y + it.box->baseline;
            box->lastBaseline = it.box->y + it.box->lastBaseline;
            box->hasBaseline = true;
            break;
        }
}

}  // namespace web
