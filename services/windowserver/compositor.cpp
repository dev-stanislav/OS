#include "compositor.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include <base/system.h>

namespace ws {

namespace {
int shadowMargin(int blur) { return 3 * boxRadiusFor((float)blur / 2.0f) + 1; }

// The layers drawn for a shadow style; "performance" keeps only the tight one.
int shadowLayers(const Server& s, uint8_t style, design::ShadowLayer out[2])
{
    const design::ShadowStyle& st = design::kShadows[style < design::ShadowCount ? style : 0];
    if (s.settings.quality > 0 || st.layers < 2) {
        for (int i = 0; i < st.layers; i++) out[i] = st.layer[i];
        if (s.settings.quality == 0 && st.layers == 1) {
            out[0].blur = std::min(out[0].blur, 12);
            out[0].y = std::min(out[0].y, 4);
        }
        return st.layers;
    }
    out[0] = st.layer[1];
    return 1;
}

inline uint32_t tintCell(uint32_t p, int sat256, uint32_t tint)
{
    int r = (p >> 16) & 0xff, g = (p >> 8) & 0xff, b = p & 0xff;
    int gray = (r * 54 + g * 183 + b * 19) >> 8;
    r = clampv(gray + (((r - gray) * sat256) >> 8), 0, 255);
    g = clampv(gray + (((g - gray) * sat256) >> 8), 0, 255);
    b = clampv(gray + (((b - gray) * sat256) >> 8), 0, 255);
    unsigned a = to256(tint >> 24);
    uint32_t c = 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
    return mixPx(c, tint | 0xff000000u, a) | 0xff000000u;
}

const design::MaterialStyle& styleOf(uint32_t kind)
{
    return design::kMaterials[kind < (uint32_t)design::kMaterialKinds ? kind : 0];
}

Rect alignToCells(const MaterialCache& c, const Rect& d)
{
    int f = c.factor;
    int x0 = (d.x - c.rect.x) / f * f, y0 = (d.y - c.rect.y) / f * f;
    int x1 = (d.right() - c.rect.x + f - 1) / f * f, y1 = (d.bottom() - c.rect.y + f - 1) / f * f;
    return Rect(c.rect.x + x0, c.rect.y + y0, x1 - x0, y1 - y0).intersect(c.rect);
}
Rect cellsOf(const MaterialCache& c, const Rect& aligned)
{
    int f = c.factor;
    int x0 = (aligned.x - c.rect.x) / f, y0 = (aligned.y - c.rect.y) / f;
    int x1 = (aligned.right() - c.rect.x + f - 1) / f, y1 = (aligned.bottom() - c.rect.y + f - 1) / f;
    return Rect(x0, y0, x1 - x0, y1 - y0);
}
// Screen pixels whose blurred value depends on the cells of `aligned`.
Rect outputOf(const MaterialCache& c, const Rect& aligned)
{
    Rect cells = cellsOf(c, aligned).inflate(3 * c.box + 1).intersect(Rect(0, 0, c.sw, c.sh));
    return Rect(c.rect.x + cells.x * c.factor, c.rect.y + cells.y * c.factor, cells.w * c.factor,
                cells.h * c.factor).intersect(c.rect);
}
}  // namespace

Compositor::Compositor(Server& server) : s_(server) {}

Compositor::~Compositor()
{
    freeSurface(back_);
}

void Compositor::resize(int w, int h)
{
    freeSurface(back_);
    back_ = makeSurface(w, h, true);
    prev_.clear();
    cursorShown_ = Rect();
    for (Window* win : s_.stack) dropCaches(win);
    full_ = true;
}

int Compositor::blurFactor() const
{
    return s_.settings.quality >= 2 ? 2 : 4;
}

void Compositor::damageWindow(Window* w, const Rect& local)
{
    if (!local.empty()) content_.push_back(Content{w->gid, local});
}

void Compositor::damageAll()
{
    full_ = true;
    s_.scheduleFrame();
}

void Compositor::dropCaches(Window* w)
{
    for (MaterialCache& c : w->caches) freeSurface(c.blurred);
    w->caches.clear();
}

void Compositor::windowGone(Window* w)
{
    dropCaches(w);
    for (Node& n : scene_)
        if (n.win == w) n.win = nullptr;
}

void Compositor::bounds(Node& n) const
{
    Rect b = n.frame;
    if (n.shadow) {
        design::ShadowLayer layers[2];
        int count = shadowLayers(s_, n.shadow, layers);
        for (int i = 0; i < count; i++)
            b = b.unite(n.frame.moved(0, layers[i].y).inflate(shadowMargin(layers[i].blur)));
    }
    if (n.outline) b = b.unite(n.frame.inflate(1));
    if (!n.clip.empty()) b = b.intersect(n.clip);
    n.bounds = b;
}

Region Compositor::opaqueRegion(const Node& n) const
{
    Region out;
    if (n.kind != Node::Content || n.alpha != 255 || n.frame.w != n.natW || n.frame.h != n.natH ||
        !n.clip.empty() || !n.img.px)
        return out;
    auto addRounded = [&out](const Rect& r, int radius) {
        if (radius > r.w / 2) radius = r.w / 2;
        if (radius > r.h / 2) radius = r.h / 2;
        if (radius <= 0) {
            out.add(r);
            return;
        }
        out.add(Rect(r.x, r.y + radius, r.w, r.h - 2 * radius));
        out.add(Rect(r.x + radius, r.y, r.w - 2 * radius, radius));
        out.add(Rect(r.x + radius, r.bottom() - radius, r.w - 2 * radius, radius));
    };
    if (n.img.opaque) {
        addRounded(n.frame, n.radius);
    } else if (n.win) {
        // The material is a solid backdrop for whatever the client draws on it.
        for (const Material& m : n.win->materials) {
            Rect r = m.rect.moved(n.frame.x, n.frame.y).intersect(n.frame);
            if (!r.empty()) addRounded(r, std::max(m.radius, n.radius));
        }
    }
    return out;
}

void Compositor::visibility(const std::vector<Node>& scene, std::vector<bool>& out) const
{
    out.assign(scene.size(), false);
    Rect scr(0, 0, back_.width, back_.height);
    Region covered;
    for (size_t i = scene.size(); i-- > 0;) {
        const Node& n = scene[i];
        Rect r = n.frame.intersect(scr);
        out[i] = !r.empty() && !covered.contains(r);
        covered.add(opaqueRegion(n));
    }
}

// --- One frame ----------------------------------------------------------------------
bool Compositor::frame(Nanos t)
{
    if (!back_.pixels) return false;
    Nanos t0 = monotonicNow();
    scene_.clear();
    s_.buildScene(scene_, t);
    for (Node& n : scene_) bounds(n);

    std::vector<Record> records;
    Rect scr(0, 0, back_.width, back_.height);
    bool reordered = false;
    if (full_) {
        records.push_back({scr, -1});
    } else {
        // During typing, scrolling and canvas animation the scene's order
        // usually stays fixed. Compare the parallel arrays without a map.
        bool stable = scene_.size() == prev_.size();
        for (size_t i = 0; stable && i < scene_.size(); ++i)
            stable = scene_[i].key == prev_[i].key;
        if (stable) {
            for (size_t i = 0; i < scene_.size(); ++i) {
                const auto& n = scene_[i];
                const auto& p = prev_[i];
                if (!n.sameLook(p) || n.bounds != p.bounds) {
                    records.push_back({p.bounds, (int)i});
                    if (p.bounds != n.bounds) records.push_back({n.bounds, (int)i});
                }
            }
        } else {
            std::unordered_map<uint64_t, int> before;
            for (size_t i = 0; i < prev_.size(); i++) before[prev_[i].key] = (int)i;
            int last = -1;
            for (const Node& n : scene_) {
                auto it = before.find(n.key);
                if (it == before.end()) continue;
                if (it->second < last) reordered = true;
                last = std::max(last, it->second);
            }
            std::vector<bool> seen(prev_.size(), false);
            for (size_t i = 0; i < scene_.size(); i++) {
                const Node& n = scene_[i];
                int level = reordered ? -1 : (int)i;
                auto it = before.find(n.key);
                if (it == before.end()) {
                    records.push_back({n.bounds, level});
                    continue;
                }
                seen[(size_t)it->second] = true;
                const Node& p = prev_[(size_t)it->second];
                if (!n.sameLook(p) || n.bounds != p.bounds) {
                    records.push_back({p.bounds, level});
                    records.push_back({n.bounds, level});
                }
            }
            for (size_t i = 0; i < prev_.size(); i++)
                if (!seen[i]) records.push_back({prev_[i].bounds, -1});
            if (reordered) {
                // Only where two nodes that swapped places overlap does the picture change.
                for (size_t i = 0; i < scene_.size(); i++)
                    for (size_t j = i + 1; j < scene_.size(); j++) {
                        auto a = before.find(scene_[i].key), b = before.find(scene_[j].key);
                        if (a == before.end() || b == before.end() || a->second < b->second) continue;
                        Rect both = scene_[i].bounds.intersect(scene_[j].bounds);
                        if (!both.empty()) records.push_back({both, -1});
                    }
            }
        }
        for (const Content& c : content_) {
            // Usually one node shows a window; the overview adds small copies.
            for (size_t i = 0; i < scene_.size(); i++) {
                const Node& n = scene_[i];
                if (n.source != c.key || n.kind != Node::Content) continue;
                Rect l = c.local;
                // The last column and row are repeated when the frame is larger.
                if (l.right() >= n.img.w) l.w = std::max(l.w, n.natW - l.x);
                if (l.bottom() >= n.img.h) l.h = std::max(l.h, n.natH - l.y);
                Rect r;
                if (n.frame.w == n.natW && n.frame.h == n.natH) {
                    r = l.moved(n.frame.x, n.frame.y);
                } else {
                    double sx = (double)n.frame.w / std::max(1, n.natW), sy = (double)n.frame.h / std::max(1, n.natH);
                    int x0 = n.frame.x + (int)floor(l.x * sx) - 2, y0 = n.frame.y + (int)floor(l.y * sy) - 2;
                    int x1 = n.frame.x + (int)ceil(l.right() * sx) + 2, y1 = n.frame.y + (int)ceil(l.bottom() * sy) + 2;
                    r = Rect(x0, y0, x1 - x0, y1 - y0);
                }
                r = r.intersect(n.frame);
                if (!n.clip.empty()) r = r.intersect(n.clip);
                if (!r.empty()) records.push_back({r, reordered ? -1 : (int)i});
            }
        }
    }
    content_.clear();
    full_ = false;

    // Drop what lies outside the screen: most frames of an idle desktop end here.
    size_t kept = 0;
    for (const Record& r : records) {
        Rect c = r.r.intersect(scr);
        if (!c.empty()) records[kept++] = Record{c, r.level};
    }
    records.resize(kept);

    bool changed = !records.empty();
    if (changed) {
        prepareCaches(records);
        Region damage;
        render(records, &damage);
        s_.updateVisibility(scene_);
        present(damage);
        lastMs = (double)(monotonicNow() - t0) / 1e6;
        averageMs = frames ? averageMs * 0.9 + lastMs * 0.1 : lastMs;
        frames++;
        if (history.size() >= 4096) history.erase(history.begin(), history.begin() + 2048);
        history.push_back((float)lastMs);
    } else if (cursorDirty_) {
        present(Region());
    }
    prev_ = scene_;
    return changed;
}

void Compositor::prepareCaches(std::vector<Record>& records)
{
    Rect scr(0, 0, back_.width, back_.height);
    for (size_t i = 0; i < scene_.size(); i++) {
        Node& n = scene_[i];
        Window* w = n.win;
        if (n.kind != Node::Content || !w) continue;
        if (n.flat || w->materials.empty()) {
            if (!w->caches.empty()) dropCaches(w);      // stale once it is flat
            continue;
        }
        if (w->caches.size() != w->materials.size()) {
            dropCaches(w);
            w->caches.resize(w->materials.size());
        }
        size_t known = records.size();
        for (size_t k = 0; k < w->materials.size(); k++) {
            const Material& m = w->materials[k];
            MaterialCache& c = w->caches[k];
            Rect shape = m.rect.moved(n.frame.x, n.frame.y);
            Rect rect = shape.intersect(n.frame).intersect(scr);
            int f = blurFactor();
            if (!c.valid || c.rect != rect || c.shape != shape || c.radius != m.radius ||
                c.kind != m.kind || c.factor != f) {
                freeSurface(c.blurred);
                c = MaterialCache{};
                c.rect = rect;
                c.shape = shape;
                c.radius = m.radius;
                c.kind = m.kind;
                c.factor = f;
                c.box = boxRadiusFor((float)styleOf(m.kind).sigma / (float)f);
                if (rect.empty()) continue;
                c.sw = (rect.w + f - 1) / f;
                c.sh = (rect.h + f - 1) / f;
                c.small.assign((size_t)c.sw * c.sh, 0);
                c.smallBlur.assign((size_t)c.sw * c.sh, 0);
                c.blurred = makeSurface(rect.w, rect.h, true);
                if (!c.blurred.pixels) continue;        // out of memory: drawn flat
                c.valid = true;
                c.dirty.add(rect);
            } else {
                for (size_t r = 0; r < known; r++) {
                    if (records[r].level >= (int)i) continue;   // not below this window
                    Rect d = records[r].r.intersect(c.rect);
                    if (!d.empty()) c.dirty.add(alignToCells(c, d));
                }
            }
            // The backdrop must be composed there, and the blur changes around it.
            for (const Rect& d : c.dirty.rects()) {
                records.push_back({d, (int)i});
                records.push_back({outputOf(c, d), (int)i});
            }
        }
    }
}

// Layers such as the Dock reserve extra transparent space for animation.
// A document can extend into this space without touching any visible UI.
static bool clearOverlay(const Node& n, Rect box)
{
    if (n.kind != Node::Content || n.img.opaque || !n.img.px || n.shadow || n.outline || n.flash ||
        n.frame.w != n.natW || n.frame.h != n.natH || n.img.w < n.frame.w || n.img.h < n.frame.h)
        return false;
    auto r = box.intersect(n.frame);
    if (!n.clip.empty()) r = r.intersect(n.clip);
    if (r.empty()) return true;
    if (r.h > 98304 / r.w) return false;
    auto local = r.moved(-n.frame.x, -n.frame.y);
    if (n.win)
        for (const auto& m : n.win->materials)
            if (m.rect.intersects(local)) return false;
    for (int y = local.y; y < local.bottom(); ++y) {
        const auto* src = n.img.px + size_t(y) * n.img.stride + local.x;
        uint32_t bits = 0;
        for (int x = 0; x < local.w; ++x) bits |= src[x];
        if (bits) return false;
    }
    return true;
}

bool Compositor::directUpdate(const Region& damage)
{
    // Most applications have a glass toolbar but an opaque document.
    // If the entire update is inside it, skip composition below that
    // window. Never bypass a pending backdrop, even behind an opaque client.
    if (damage.empty()) return false;
    const Rect box = damage.bounds();
    const Node* front = nullptr;
    for (size_t i = scene_.size(); i > 0; --i) {
        const Node& n = scene_[i - 1];
        if (n.win && !n.flat)
            for (const auto& c : n.win->caches)
                if (!c.dirty.empty()) return false;
        if (!front && n.bounds.intersects(box) && !clearOverlay(n, box)) front = &n;
    }
    if (!front) return false;
    const Node& n = *front;
    if (n.kind != Node::Content || !n.img.px || n.alpha != 255 || n.flash ||
        n.frame.w != n.natW || n.frame.h != n.natH || !n.frame.contains(box) ||
        (!n.clip.empty() && !n.clip.contains(box)) || box.right() - n.frame.x > n.img.w ||
        box.bottom() - n.frame.y > n.img.h)
        return false;
    bool edgeX = box.x < n.frame.x + n.radius || box.right() > n.frame.right() - n.radius;
    bool edgeY = box.y < n.frame.y + n.radius || box.bottom() > n.frame.bottom() - n.radius;
    if (edgeX && edgeY) return false;

    for (const Rect& r : damage.rects()) {
        for (int y = r.y; y < r.bottom(); ++y) {
            auto* dst = rowOf(back_, y) + r.x;
            const auto* src = n.img.px + size_t(y - n.frame.y) * n.img.stride + (r.x - n.frame.x);
            if (n.img.opaque)
                blendRow(dst, src, r.w, nullptr, 255, true);
            else if (!copyOpaqueRow(dst, src, r.w))
                return false;
        }
    }
    return true;
}

void Compositor::render(const std::vector<Record>& records, Region* damageOut)
{
    Rect scr(0, 0, back_.width, back_.height);
    Region damage;
    for (const Record& r : records) damage.add(r.r.intersect(scr));
    damage.simplify(96);
    lastArea = damage.area();
    if (directUpdate(damage)) {
        if (damageOut) *damageOut = damage;
        return;
    }

    // Top down: what each node has to draw, and what it hides from those below.
    std::vector<Region> vis(scene_.size());
    Region covered;
    for (size_t i = scene_.size(); i-- > 0;) {
        const Node& n = scene_[i];
        Region v = damage;
        v.intersect(n.bounds);
        v.subtract(covered);
        vis[i] = std::move(v);
        covered.add(opaqueRegion(n));
        // A material needs the picture below it wherever its backdrop changed.
        if (n.win && !n.flat)
            for (const MaterialCache& c : n.win->caches) covered.subtract(c.dirty);
    }
    Region bare = damage;
    bare.subtract(covered);
    for (const Rect& r : bare.rects())
        for (int y = r.y; y < r.bottom(); y++) {
            uint32_t* d = rowOf(back_, y) + r.x;
            for (int x = 0; x < r.w; x++) d[x] = design::kBackdrop;
        }
    for (size_t i = 0; i < scene_.size(); i++) {
        const Node& n = scene_[i];
        if (n.win && !n.flat) updateCaches(n);
        for (const Rect& r : vis[i].rects()) drawNode(back_, n, r, 0, 0, true);
    }
    if (damageOut) *damageOut = damage;
}

void Compositor::updateCaches(const Node& n)
{
    for (MaterialCache& c : n.win->caches) {
        if (!c.valid || c.dirty.empty()) continue;
        blurUpdates++;
        const design::MaterialStyle& st = styleOf(c.kind);
        uint32_t tint = s_.settings.dark ? st.tintDark : st.tintLight;
        int sat = (int)lroundf(st.saturation * 256);
        int f = c.factor;
        Rect grid(0, 0, c.sw, c.sh);
        Region blurCells;
        for (const Rect& d : c.dirty.rects()) {
            Rect cells = cellsOf(c, d).intersect(grid);
            for (int cy = cells.y; cy < cells.bottom(); cy++)
                for (int cx = cells.x; cx < cells.right(); cx++) {
                    int x0 = c.rect.x + cx * f, y0 = c.rect.y + cy * f;
                    int x1 = std::min(x0 + f, c.rect.right()), y1 = std::min(y0 + f, c.rect.bottom());
                    uint32_t sr = 0, sg = 0, sb = 0, count = (uint32_t)((x1 - x0) * (y1 - y0));
                    for (int y = y0; y < y1; y++) {
                        const uint32_t* p = rowOf(back_, y) + x0;
                        for (int x = 0; x < x1 - x0; x++) {
                            sr += (p[x] >> 16) & 0xff;
                            sg += (p[x] >> 8) & 0xff;
                            sb += p[x] & 0xff;
                        }
                    }
                    if (!count) count = 1;
                    c.small[(size_t)cy * c.sw + cx] = 0xff000000u | (sr / count) << 16 |
                                                      (sg / count) << 8 | (sb / count);
                }
            blurCells.add(cells.inflate(3 * c.box).intersect(grid));
        }
        for (const Rect& b : blurCells.rects()) {
            blurBoxes(c.small.data(), c.smallBlur.data(), c.sw, c.sh, b, c.box);
            for (int y = b.y; y < b.bottom(); y++) {
                uint32_t* row = &c.smallBlur[(size_t)y * c.sw];
                for (int x = b.x; x < b.right(); x++) row[x] = tintCell(row[x], sat, tint);
            }
        }
        Rect at(0, 0, c.sw * f, c.sh * f);
        for (const Rect& b : blurCells.rects()) {
            Rect cells = b.inflate(1).intersect(grid);
            Rect area(cells.x * f, cells.y * f, cells.w * f, cells.h * f);
            upscaleCells(c.blurred, at, area, c.smallBlur.data(), c.sw, c.sh, f);
            // Keep all refraction samples inside the existing blur damage
            // footprint. Even a one-cell change invalidates the whole lens
            // region that reads it, including the bilinear filter's margin.
            if (st.lens && c.radius > 0)
                glassRim(c.blurred, area, c.shape.moved(-c.rect.x, -c.rect.y), c.radius,
                         Image{c.small.data(), c.sw, c.sh, c.sw, true}, f, 3 * c.box * f, st.lens, s_.settings.dark);
        }
        c.dirty.clear();
    }
}

// --- Drawing ----------------------------------------------------------------------------
void Compositor::drawNode(Surface& dst, const Node& n, const Rect& clipIn, int ox, int oy,
                          bool decorations)
{
    Rect clip = n.clip.empty() ? clipIn : clipIn.intersect(n.clip);
    if (clip.empty()) return;
    Rect clipD = clip.moved(-ox, -oy), frameD = n.frame.moved(-ox, -oy);
    bool dark = s_.settings.dark;
    if (decorations && n.shadow) {
        design::ShadowLayer layers[2];
        int count = shadowLayers(s_, n.shadow, layers);
        for (int i = 0; i < count; i++) {
            const ShadowTexture& t = shadowTexture(n.frame.w, n.frame.h, n.radius, layers[i].blur);
            unsigned alpha = (unsigned)(dark ? layers[i].dark : layers[i].light) * 255 / 100 * n.alpha / 255;
            drawShadow(dst, clipD, frameD.moved(0, layers[i].y), t,
                       dark ? design::kShadowDark : design::kShadowLight, alpha, frameD, n.radius);
        }
    }
    if (decorations && n.outline) {
        unsigned alpha = (unsigned)(dark ? design::kOutlineDark : design::kOutlineLight) * 255 / 100 *
                         n.alpha / 255;
        if (s_.settings.highContrast) alpha = n.alpha;
        drawOutline(dst, clipD, frameD, n.radius, n.corners,
                    dark ? design::kShadowDark : design::kShadowLight, alpha);
    }
    if (n.kind == Node::Solid) {
        Rect r = clipD.intersect(frameD).intersect(Rect(0, 0, dst.width, dst.height));
        cov_.resize((size_t)std::max(r.w, 1));
        uint32_t fill = premul(n.color);
        for (int y = r.y; y < r.bottom(); y++) {
            bool masked = n.radius > 0 && roundCoverageRow(cov_.data(), r.x - frameD.x, r.w, y - frameD.y,
                                                           frameD.w, frameD.h, n.radius);
            fillRow(rowOf(dst, y) + r.x, r.w, fill, masked ? cov_.data() : nullptr, n.alpha);
        }
        if (n.border >> 24)
            drawOutline(dst, clipD, frameD.inflate(-1), std::max(0, n.radius - 1), 15,
                        n.border & 0xffffff, (n.border >> 24) * n.alpha / 255);
        return;
    }
    drawContent(dst, n, clip, ox, oy);
}

void Compositor::drawContent(Surface& dst, const Node& n, const Rect& clip, int ox, int oy)
{
    if (!n.img.px || n.img.w <= 0 || n.img.h <= 0) return;
    Rect r = clip.intersect(n.frame).intersect(Rect(ox, oy, dst.width, dst.height));
    if (r.empty()) return;
    bool dark = s_.settings.dark;
    const Window* w = n.win;
    cov_.resize((size_t)r.w);
    cov2_.resize((size_t)r.w);

    if (n.frame.w != n.natW || n.frame.h != n.natH) {
        // Scaled (animations, overview): materials are plain colours here.
        if (w) {
            double sx = (double)n.frame.w / std::max(1, n.natW), sy = (double)n.frame.h / std::max(1, n.natH);
            for (const Material& m : w->materials) {
                int x0 = n.frame.x + (int)lround(m.rect.x * sx), y0 = n.frame.y + (int)lround(m.rect.y * sy);
                int x1 = n.frame.x + (int)lround(m.rect.right() * sx);
                int y1 = n.frame.y + (int)lround(m.rect.bottom() * sy);
                Rect mr = Rect(x0, y0, x1 - x0, y1 - y0).intersect(r);
                if (mr.empty()) continue;
                int radius = (int)lround(m.radius * std::min(sx, sy));
                uint32_t solid = dark ? styleOf(m.kind).solidDark : styleOf(m.kind).solidLight;
                for (int y = mr.y; y < mr.bottom(); y++) {
                    bool masked = n.radius > 0 &&
                                  roundCoverageRow(cov_.data(), mr.x - n.frame.x, mr.w, y - n.frame.y,
                                                   n.frame.w, n.frame.h, n.radius);
                    const uint8_t* mask = masked ? cov_.data() : nullptr;
                    if (radius && roundCoverageRow(cov2_.data(), mr.x - x0, mr.w, y - y0,
                                                   x1 - x0, y1 - y0, radius)) {
                        if (mask)
                            for (int j = 0; j < mr.w; j++) cov2_[(size_t)j] = std::min(cov2_[(size_t)j], mask[j]);
                        mask = cov2_.data();
                    }
                    fillRow(rowOf(dst, y - oy) + (mr.x - ox), mr.w, solid, mask, n.alpha);
                }
            }
        }
        drawScaled(dst, r.moved(-ox, -oy), n.frame.moved(-ox, -oy), n.img, n.natW, n.natH, n.alpha, n.radius);
        if (n.flash) {
            for (int y = r.y; y < r.bottom(); y++) {
                bool masked = n.radius > 0 && roundCoverageRow(cov_.data(), r.x - n.frame.x, r.w, y - n.frame.y,
                                                               n.frame.w, n.frame.h, n.radius);
                fillRow(rowOf(dst, y - oy) + (r.x - ox), r.w, 0xffffffffu, masked ? cov_.data() : nullptr,
                        (unsigned)n.flash * n.alpha / 255);
            }
        }
        return;
    }

    for (int y = r.y; y < r.bottom(); y++) {
        uint32_t* d = rowOf(dst, y - oy) + (r.x - ox);
        bool masked = n.radius > 0 && roundCoverageRow(cov_.data(), r.x - n.frame.x, r.w, y - n.frame.y,
                                                       n.frame.w, n.frame.h, n.radius, n.corners);
        const uint8_t* cv = masked ? cov_.data() : nullptr;
        if (w) {
            for (size_t k = 0; k < w->materials.size(); k++) {
                const Material& m = w->materials[k];
                Rect mr = m.rect.moved(n.frame.x, n.frame.y);
                if (y < mr.y || y >= mr.bottom()) continue;
                int x0 = std::max(r.x, mr.x), x1 = std::min(r.right(), mr.right());
                if (x1 <= x0) continue;
                int len = x1 - x0;
                const uint8_t* mc = cv ? cv + (x0 - r.x) : nullptr;
                if (m.radius > 0 && roundCoverageRow(cov2_.data(), x0 - mr.x, len, y - mr.y, mr.w, mr.h, m.radius)) {
                    if (mc)
                        for (int i = 0; i < len; i++) cov2_[(size_t)i] = std::min(cov2_[(size_t)i], mc[i]);
                    mc = cov2_.data();
                }
                const MaterialCache* c = !n.flat && k < w->caches.size() ? &w->caches[k] : nullptr;
                if (c && c->valid && y >= c->rect.y && y < c->rect.bottom() && x0 >= c->rect.x &&
                    x1 <= c->rect.right()) {
                    blendRow(d + (x0 - r.x), rowOf(c->blurred, y - c->rect.y) + (x0 - c->rect.x), len, mc,
                             n.alpha, true);
                } else {
                    fillRow(d + (x0 - r.x), len, dark ? styleOf(m.kind).solidDark : styleOf(m.kind).solidLight,
                            mc, n.alpha);
                }
            }
        }
        int sy = std::min(y - n.frame.y, n.img.h - 1);
        const uint32_t* srow = n.img.px + (size_t)sy * n.img.stride;
        int sx0 = r.x - n.frame.x;
        int direct = clampv(n.img.w - sx0, 0, r.w);
        if (direct) blendRow(d, srow + sx0, direct, cv, n.alpha, n.img.opaque);
        if (direct < r.w) {             // beyond the buffer: its last column goes on
            ext_.assign((size_t)(r.w - direct), srow[n.img.w - 1]);
            blendRow(d + direct, ext_.data(), r.w - direct, cv ? cv + direct : nullptr, n.alpha, n.img.opaque);
        }
        if (n.flash) fillRow(d, r.w, 0xffffffffu, cv, (unsigned)n.flash * n.alpha / 255);
    }
}

Surface Compositor::snapshot(Window* w)
{
    Surface out = makeSurface(w->rect.w, w->rect.h, false);
    if (!out.pixels || !w->buffer) return out;
    Node n;
    n.key = n.source = w->gid;
    n.win = w;
    n.img = w->buffer->image();
    n.natW = w->rect.w;
    n.natH = w->rect.h;
    n.frame = w->rect;
    bool tiled = w->state & (LUMA_STATE_ZOOMED | LUMA_STATE_FULLSCREEN | LUMA_STATE_SNAPPED);
    n.radius = tiled ? 0 : w->radius;
    n.flat = w->caches.empty();
    drawNode(out, n, w->rect, w->rect.x, w->rect.y, false);
    return out;
}

// --- Display ----------------------------------------------------------------------------
Rect Compositor::cursorRect() const
{
    if (!cursor_ || !cursor_->pixels) return Rect();
    return Rect(cursorX_ - hotX_, cursorY_ - hotY_, cursor_->width, cursor_->height);
}

void Compositor::setCursor(const Surface* image, int hotX, int hotY)
{
    if (cursor_ == image && hotX_ == hotX && hotY_ == hotY) return;
    cursor_ = image;
    hotX_ = hotX;
    hotY_ = hotY;
    cursorDirty_ = true;
}

void Compositor::moveCursor(int x, int y)
{
    if (x == cursorX_ && y == cursorY_) return;
    cursorX_ = x;
    cursorY_ = y;
    cursorDirty_ = true;
}

void Compositor::present(const Region& damage)
{
    Rect scr(0, 0, back_.width, back_.height);
    Rect cur = cursorRect();
    Region out = damage;
    if (cursorDirty_ || cur != cursorShown_) {
        out.add(cursorShown_.intersect(scr));
        out.add(cur.intersect(scr));
    }
    cursorDirty_ = false;
    cursorShown_ = cur;
    if (out.empty() || !s_.backend) return;
    for (const Rect& r : out.rects()) {
        bool overCursor = r.intersects(cur);
        for (int y = r.y; y < r.bottom(); y++) {
            const uint32_t* row = rowOf(back_, y) + r.x;
            if (!overCursor || y < cur.y || y >= cur.bottom()) {
                s_.backend->writeRow(r.x, y, r.w, row);
                continue;
            }
            // The pointer is painted into a copy of the row, so the display
            // gets every pixel exactly once: no flicker, nothing to restore.
            line_.assign(row, row + r.w);
            int x0 = std::max(r.x, cur.x), x1 = std::min(r.right(), cur.right());
            if (x1 > x0)
                blendRow(line_.data() + (x0 - r.x), rowOf(*cursor_, y - cur.y) + (x0 - cur.x), x1 - x0,
                         nullptr, 255, false);
            s_.backend->writeRow(r.x, y, r.w, line_.data());
        }
    }
    s_.backend->flush(out.bounds());
}

void Compositor::copyScreen(Surface& out, bool withCursor) const
{
    out = makeSurface(back_.width, back_.height, true);
    if (!out.pixels) return;
    memcpy(out.pixels, back_.pixels, (size_t)back_.width * back_.height * 4);
    Rect cur = cursorRect().intersect(Rect(0, 0, back_.width, back_.height));
    if (!withCursor || cur.empty()) return;
    Rect full = cursorRect();
    for (int y = cur.y; y < cur.bottom(); y++)
        blendRow(rowOf(out, y) + cur.x, rowOf(*cursor_, y - full.y) + (cur.x - full.x), cur.w, nullptr, 255,
                 false);
}

bool Compositor::verify()
{
    if (!back_.pixels) return true;
    frame(s_.now());                    // the scene as it is now, brought up to date incrementally
    size_t bytes = (size_t)back_.width * back_.height * 4;
    std::vector<uint32_t> saved(back_.pixels, back_.pixels + bytes / 4);
    for (Window* w : s_.stack) dropCaches(w);
    std::vector<Record> records{{Rect(0, 0, back_.width, back_.height), -1}};
    prepareCaches(records);
    Region damage;
    render(records, &damage);
    bool same = memcmp(saved.data(), back_.pixels, bytes) == 0;
    if (!same) {
        for (size_t i = 0; i < bytes / 4; i++)
            if (saved[i] != back_.pixels[i]) {
                base::logError("compositor: incremental and full composition differ at %d,%d: %08x != %08x",
                               (int)(i % (size_t)back_.width), (int)(i / (size_t)back_.width), saved[i],
                               back_.pixels[i]);
                if (getenv("WS_DEBUG_VERIFY")) {
                    int x = (int)(i % (size_t)back_.width), y = (int)(i / (size_t)back_.width);
                    for (size_t k = 0; k < scene_.size(); k++) {
                        const Node& n = scene_[k];
                        if (!n.bounds.contains(x, y)) continue;
                        fprintf(stderr,
                                "  node %zu key %llx kind %d frame %d,%d %dx%d nat %dx%d alpha %d "
                                "shadow %d flat %d radius %d opaque %d mats %zu caches %zu\n",
                                k, (unsigned long long)n.key, n.kind, n.frame.x, n.frame.y, n.frame.w, n.frame.h,
                                n.natW, n.natH, n.alpha, n.shadow, n.flat, n.radius, n.img.opaque,
                                n.win ? n.win->materials.size() : 0, n.win ? n.win->caches.size() : 0);
                        if (n.win)
                            for (auto& m : n.win->materials)
                                fprintf(stderr, "     material %d,%d %dx%d r%d kind %u\n", m.rect.x, m.rect.y,
                                        m.rect.w, m.rect.h, m.radius, m.kind);
                    }
                }
                break;
            }
    }
    present(damage);
    return same;
}

}  // namespace ws
