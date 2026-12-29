// Font selection and text measurement on top of libgfx.
#include <cmath>

#include "layout.h"

namespace web {

namespace {

struct Faces {
    std::string directory = "/System/Library/Fonts";
    bool loaded = false;
    gfx_font* sans[4] = {};     // Regular, Medium, SemiBold, Bold
    gfx_font* mono[2] = {};     // Regular, Bold
    std::unordered_map<uint64_t, float> widths;
};
Faces& faces() {
    static Faces* f = new Faces;
    return *f;
}

void load() {
    Faces& f = faces();
    if (f.loaded) return;
    f.loaded = true;
    static const char* const kSans[4] = {"Inter-Regular.ttf", "Inter-Medium.ttf", "Inter-SemiBold.ttf", "Inter-Bold.ttf"};
    static const char* const kMono[2] = {"JetBrainsMono-Regular.ttf", "JetBrainsMono-Bold.ttf"};
    for (int i = 0; i < 4; i++) f.sans[i] = gfx_font_load((f.directory + "/" + kSans[i]).c_str());
    for (int i = 0; i < 2; i++) f.mono[i] = gfx_font_load((f.directory + "/" + kMono[i]).c_str());
    // Missing weights fall back to the nearest file that exists.
    if (!f.sans[0]) f.sans[0] = f.sans[1] ? f.sans[1] : f.sans[2] ? f.sans[2] : f.sans[3];
    if (!f.sans[1]) f.sans[1] = f.sans[0];
    if (!f.sans[3]) f.sans[3] = f.sans[2] ? f.sans[2] : f.sans[0];
    if (!f.sans[2]) f.sans[2] = f.sans[3];
    if (!f.mono[0]) f.mono[0] = f.mono[1] ? f.mono[1] : f.sans[0];
    if (!f.mono[1]) f.mono[1] = f.mono[0];
    // The UI fonts are small subsets. Share the same fallback chain across
    // weights and keep the primary face's metrics for stable line heights.
    gfx_font* fallback = nullptr;
    for (const char* name : {"NotoSansJP.ttf", "NotoSansThai-Regular.ttf", "NotoSansSymbols2-Regular.ttf",
                             "NotoSansSymbols-Regular.ttf", "NotoSansMath-Regular.ttf", "NotoSans-Regular.ttf"}) {
        auto* font = gfx_font_load((f.directory + "/" + name).c_str());
        if (!font) continue;
        gfx_font_set_fallback(font, fallback);
        if (fallback) gfx_font_release(fallback);
        fallback = font;
    }
    if (fallback) {
        for (auto* face : f.sans)
            if (face) gfx_font_set_fallback(face, fallback);
        gfx_font_release(fallback);
    }
    // Characters missing in the monospaced font come from Inter.
    for (int i = 0; i < 2; i++)
        if (f.mono[i] && f.sans[i ? 3 : 0] && f.mono[i] != f.sans[i ? 3 : 0])
            gfx_font_set_fallback(f.mono[i], f.sans[i ? 3 : 0]);
}

}  // namespace

void FontCache::setDirectory(const std::string& directory) {
    Faces& f = faces();
    if (f.directory == directory && f.loaded) return;
    for (gfx_font*& font : f.sans) font = nullptr;      // faces stay alive: glyph caches may refer to them
    for (gfx_font*& font : f.mono) font = nullptr;
    f.directory = directory;
    f.loaded = false;
    f.widths.clear();
}

void FontCache::clearWidthCache() { faces().widths.clear(); }

Font FontCache::get(FontFamily family, int weight, bool italic, float size) {
    load();
    Faces& f = faces();
    Font font;
    int index;
    if (family == FontFamily::Mono) {
        index = weight >= 600 ? 1 : 0;
        font.face = f.mono[index];
        font.key = 16 + uint32_t(index);
    } else {
        index = weight < 450 ? 0 : weight < 550 ? 1 : weight < 650 ? 2 : 3;
        font.face = f.sans[index];
        font.key = uint32_t(index);
    }
    font.size = size;
    font.slant = italic;
    uint32_t sizeBits;
    memcpy(&sizeBits, &size, 4);
    font.key = (font.key + 1) * 2654435761u ^ sizeBits;
    if (font.face && size > 0) {
        gfx_font_metrics m = gfx_font_measure(font.face, size);
        // Whole pixels, as browsers do: lines keep the same height at every x.
        font.ascent = std::round(m.ascent);
        font.descent = std::round(m.descent);
        font.lineGap = std::round(m.line_gap);
        font.xHeight = m.x_height;
        font.spaceWidth = gfx_text_width(font.face, size, " ", 1);
    } else {
        font.ascent = std::round(size * 0.93f);
        font.descent = std::round(size * 0.23f);
        font.xHeight = size * 0.53f;
        font.spaceWidth = size * 0.28f;
    }
    return font;
}

Font FontCache::get(const ComputedStyle& s) {
    Font font = get(s.fontFamily, s.fontWeight, s.italic, s.fontSize);
    font.letterSpacing = s.letterSpacing;
    font.wordSpacing = s.wordSpacing;
    return font;
}

float FontCache::width(const Font& font, const char* text, size_t length) {
    if (!length) return 0;
    Faces& f = faces();
    float w;
    if (!font.face) {
        size_t chars = 0;
        for (size_t i = 0; i < length; i++) chars += !isUtf8Continuation(text[i]);
        w = float(chars) * font.size * 0.5f;
    } else if (length > 48) {
        w = gfx_text_width(font.face, font.size, text, int(length));
    } else {
        uint64_t key = (uint64_t(font.key) << 32) | hashBytes(text, length, font.key);
        auto it = f.widths.find(key);
        if (it != f.widths.end()) {
            w = it->second;
        } else {
            w = gfx_text_width(font.face, font.size, text, int(length));
            if (f.widths.size() > 400000) f.widths.clear();
            f.widths.emplace(key, w);
        }
    }
    if (font.letterSpacing != 0 || font.wordSpacing != 0) {
        for (size_t i = 0; i < length; i++) {
            if (!isUtf8Continuation(text[i])) w += font.letterSpacing;
            if (text[i] == ' ') w += font.wordSpacing;
        }
    }
    return w;
}

}  // namespace web
