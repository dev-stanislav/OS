// Images, icons and their cache.
#include "image.h"

#include <base/apps.h>
#include <base/files.h>
#include <base/strings.h>

#include <unordered_map>

namespace mk {

Image::Image(gfx_surface* owned)
{
    if (owned) surface_ = std::shared_ptr<gfx_surface>(owned, gfx_surface_destroy);
}
Image Image::load(const std::string& path) { return Image(gfx_image_load(path.c_str())); }
Image Image::decode(const void* data, size_t size) { return Image(gfx_image_decode(data, size)); }

Icon Icon::forFile(const std::string& path, bool directory)
{
    if (!directory) return Icon(base::fileType(path, false).icon);
    // Folders of the user's home have their own symbols.
    static const struct { const char *directory, *icon; } special[] = {
        {"Desktop", "files/folder-desktop"}, {"Documents", "files/folder-documents"},
        {"Downloads", "files/folder-downloads"}, {"Pictures", "files/folder-pictures"},
        {"Music", "files/folder-music"},
    };
    if (path == base::homeDir()) return "files/folder-home";
    if (base::pathExtension(path) == "miniapp") {
        base::AppInfo app;
        if (base::loadApp(path, &app) && !app.icon.empty()) return Icon(app.icon);
        return "apps/generic-app";
    }
    for (const auto& s : special)
        if (path == base::userDir(s.directory)) return s.icon;
    if (path == "/Applications") return "files/folder-apps";
    if (path == "/System") return "files/folder-system";
    return "files/folder";
}

namespace {

// Parsed files stay loaded (they are small); drawings are kept up to a limit.
struct Source {
    gfx_svg* svg = nullptr;
    Image bitmap;
};
struct Drawing {
    Image image;
    uint64_t used = 0;
    size_t bytes = 0;
};
constexpr size_t cacheLimit = 6u << 20;

struct Cache {
    std::unordered_map<std::string, Source> sources;
    std::unordered_map<std::string, Drawing> drawings;
    size_t bytes = 0;
    uint64_t clock = 0;
};
Cache& cache()
{
    static Cache* c = new Cache;
    return *c;
}

const Source& source(const std::string& name)
{
    Cache& c = cache();
    auto it = c.sources.find(name);
    if (it != c.sources.end()) return it->second;
    Source s;
    std::string path = name.empty() || name[0] == '/' ? name : base::iconPath(name);
    if (base::endsWith(path, ".svg")) s.svg = gfx_svg_load(path.c_str());
    else if (!path.empty()) s.bitmap = Image::load(path);
    if (!s.svg && !s.bitmap) {
        // Something recognisable instead of a hole; symbols stay empty.
        const char* fallback = base::startsWith(name, "files/") ? "files/unknown"
                             : base::startsWith(name, "symbols/") ? nullptr : "apps/generic-app";
        if (fallback && name != fallback)
            if (path = base::iconPath(fallback); !path.empty()) s.svg = gfx_svg_load(path.c_str());
    }
    return c.sources.emplace(name, std::move(s)).first->second;
}

void trim(Cache& c)
{
    while (c.bytes > cacheLimit && c.drawings.size() > 1) {
        auto oldest = c.drawings.begin();
        for (auto it = c.drawings.begin(); it != c.drawings.end(); ++it)
            if (it->second.used < oldest->second.used) oldest = it;
        c.bytes -= oldest->second.bytes;
        c.drawings.erase(oldest);
    }
}

}  // namespace

Image iconImage(const Icon& icon, int width, int height)
{
    if (!icon || width <= 0 || height <= 0 || width > 2048 || height > 2048) return {};
    Cache& c = cache();
    std::string key = icon.name() + '|' + std::to_string(width) + 'x' + std::to_string(height);
    auto it = c.drawings.find(key);
    if (it != c.drawings.end()) {
        it->second.used = ++c.clock;
        return it->second.image;
    }
    const Source& s = source(icon.name());
    Image image;
    if (s.svg || s.bitmap) {
        gfx_surface* surface = gfx_surface_create(width, height);
        if (!surface) return {};
        gfx_canvas canvas;
        gfx_canvas_init(&canvas, surface);
        gfx_rectf all = {0, 0, static_cast<float>(width), static_cast<float>(height)};
        if (s.svg) {
            gfx_svg_draw(&canvas, s.svg, all, 0xffffffff);
        } else {
            float ratio = std::min(all.w / static_cast<float>(s.bitmap.width()),
                                   all.h / static_cast<float>(s.bitmap.height()));
            float w = static_cast<float>(s.bitmap.width()) * ratio;
            float h = static_cast<float>(s.bitmap.height()) * ratio;
            gfx_draw_image(&canvas, s.bitmap.surface(), nullptr,
                           {(all.w - w) / 2, (all.h - h) / 2, w, h}, GFX_SMOOTH);
        }
        gfx_canvas_finish(&canvas);
        image = Image(surface);
    }
    size_t bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    c.drawings[key] = {image, ++c.clock, bytes};
    c.bytes += bytes;
    trim(c);
    return image;
}

const gfx_svg* iconVector(const Icon& icon) { return icon ? source(icon.name()).svg : nullptr; }

}  // namespace mk
