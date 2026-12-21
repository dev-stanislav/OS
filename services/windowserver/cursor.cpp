// Pointer images: /System/Library/Cursors/cursors.json names the themes, hot
// spots and animation frames; the pictures are SVG and drawn at the interface
// scale.  Without the files an arrow is drawn here, so there is always a pointer.
#include <base/files.h>
#include <base/json.h>
#include <base/system.h>

#include "compositor.h"
#include "server.h"

namespace ws {

namespace {
const char* const kNames[LUMA_CURSOR_COUNT] = {
    "arrow", "text", "hand", "move", "resize-ns", "resize-ew", "resize-nesw", "resize-nwse",
    "crosshair", "not-allowed", "wait", "grab", "grabbing", nullptr /* hidden */};

CursorImage builtinArrow(float scale)
{
    CursorImage c;
    int size = (int)lroundf(24 * scale);
    c.image = makeSurface(size, size, false);
    if (!c.image.pixels) return c;
    gfx_canvas canvas;
    gfx_canvas_init(&canvas, &c.image);
    gfx_scale_by(&canvas, scale, scale);
    gfx_path* p = gfx_path_create();
    if (p) {
        gfx_path_svg(p, "M3 2 L3 18 L7.2 14.2 L10 20.5 L12.6 19.3 L9.8 13.2 L15.5 13.2 Z");
        gfx_paint black = gfx_paint_color(0xff1c1b1a), white = gfx_paint_color(0xffffffff);
        gfx_stroke_path(&canvas, p, &white, 2.2f, GFX_CAP_ROUND, GFX_JOIN_ROUND);
        gfx_fill_path(&canvas, p, &black, GFX_NONZERO);
        gfx_path_destroy(p);
    }
    gfx_canvas_finish(&canvas);
    c.hotX = (int)lroundf(3 * scale);
    c.hotY = (int)lroundf(2 * scale);
    return c;
}
}  // namespace

Cursors::~Cursors()
{
    for (auto& shape : shapes)
        for (CursorImage& c : shape) freeSurface(c.image);
}

void Server::loadCursors()
{
    auto set = std::make_unique<Cursors>();
    float scale = (float)clampv(settings.scale, 0.5, 4.0);
    std::string dir = base::rootPath("/System/Library/Cursors");
    std::string text;
    base::Json json;
    if (base::readFile(dir + "/cursors.json", &text, 1 << 20) && base::Json::parse(text, &json)) {
        int size = (int)clampv<int64_t>(json["size"].asInt(32), 8, 256);
        std::string theme = settings.cursorTheme;
        if (!json["themes"].has(theme)) theme = json["default"].asString("Luma");
        std::string sub = json["themes"][theme]["directory"].asString("");
        // Names come from a file: no path tricks.
        if (sub.find('/') != std::string::npos || sub.find("..") != std::string::npos) sub.clear();
        int px = std::max(8, (int)lroundf((float)size * scale));
        for (int i = 0; i < LUMA_CURSOR_COUNT && !sub.empty(); i++) {
            if (!kNames[i]) continue;
            const base::Json& def = json["cursors"][kNames[i]];
            if (!def.isObject()) continue;
            const base::Json& hot = def["hotspot"];
            int hx = (int)(hot.isArray() && hot.size() == 2 ? hot.items()[0].asInt() : 0);
            int hy = (int)(hot.isArray() && hot.size() == 2 ? hot.items()[1].asInt() : 0);
            if (def["interval_ms"].asInt(0) > 0)
                set->frameMs = (int)clampv<int64_t>(def["interval_ms"].asInt(), 20, 1000);
            size_t count = 0;
            for (const std::string& file : def["frames"].strings()) {
                if (count++ >= 64 || file.find('/') != std::string::npos) break;
                gfx_svg* svg = gfx_svg_load((dir + "/" + sub + "/" + file).c_str());
                if (!svg) continue;
                CursorImage c;
                c.image = makeSurface(px, px, false);
                if (c.image.pixels) {
                    gfx_canvas canvas;
                    gfx_canvas_init(&canvas, &c.image);
                    gfx_svg_draw(&canvas, svg, gfx_rectf_make(0, 0, (float)px, (float)px), 0xff000000);
                    gfx_canvas_finish(&canvas);
                    c.hotX = clampv((int)lroundf((float)hx * scale), 0, px - 1);
                    c.hotY = clampv((int)lroundf((float)hy * scale), 0, px - 1);
                    set->shapes[i].push_back(c);
                }
                gfx_svg_destroy(svg);
            }
        }
    }
    if (set->shapes[LUMA_CURSOR_ARROW].empty()) {
        CursorImage a = builtinArrow(scale);
        if (a.image.pixels) set->shapes[LUMA_CURSOR_ARROW].push_back(a);
        info("cursor theme not found in %s, using the built-in arrow", dir.c_str());
    }
    compositor->setCursor(nullptr, 0, 0);       // the old pictures are about to go
    cursors = std::move(set);
    applyCursor();
}

void Server::applyCursor()
{
    cursorFrameAt = 0;
    if (!cursors) return;
    uint32_t shape = shownCursor < LUMA_CURSOR_COUNT ? shownCursor : LUMA_CURSOR_ARROW;
    if (shape == LUMA_CURSOR_HIDDEN) {
        compositor->setCursor(nullptr, 0, 0);
        return;
    }
    const std::vector<CursorImage>* frames = &cursors->shapes[shape];
    if (frames->empty()) frames = &cursors->shapes[LUMA_CURSOR_ARROW];  // theme lacks the shape
    if (frames->empty()) {
        compositor->setCursor(nullptr, 0, 0);
        return;
    }
    const CursorImage& c = (*frames)[(size_t)cursorFrame % frames->size()];
    compositor->setCursor(&c.image, c.hotX, c.hotY);
    if (frames->size() > 1) cursorFrameAt = now() + (Nanos)cursors->frameMs * kMs;
}

}  // namespace ws
