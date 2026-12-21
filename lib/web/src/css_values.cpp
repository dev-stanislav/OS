// Property table and value parsing: turns the tokens of a declaration into
// typed longhand declarations (shorthands are expanded here).
#include <algorithm>
#include <cmath>

#include "style.h"
#include "url.h"

namespace web {

namespace {

struct PropInfo {
    const char* name;
    uint8_t flags;
};
const PropInfo kLonghands[] = {
#define P(id, name, member, flags) {name, uint8_t(flags)},
#include "properties.inc"
#undef P
};
struct NameMap {
    const char* name;
    PropId id;
};
const NameMap kOtherNames[] = {
    {"margin", P_margin}, {"padding", P_padding}, {"border", P_border},
    {"border-top", P_border_top}, {"border-right", P_border_right},
    {"border-bottom", P_border_bottom}, {"border-left", P_border_left},
    {"border-width", P_border_width}, {"border-style", P_border_style},
    {"border-color", P_border_color}, {"border-radius", P_border_radius},
    {"background", P_background}, {"font", P_font}, {"list-style", P_list_style},
    {"outline", P_outline}, {"overflow", P_overflow}, {"text-decoration", P_text_decoration},
    {"flex", P_flex}, {"flex-flow", P_flex_flow}, {"gap", P_gap}, {"grid-gap", P_gap},
    {"grid-column", P_grid_column}, {"grid-row", P_grid_row}, {"grid-area", P_grid_area},
    {"grid-template", P_grid_template}, {"grid", P_grid_template}, {"inset", P_inset},
    {"place-items", P_place_items}, {"place-content", P_place_content},
    {"place-self", P_place_self}, {"all", P_all},
    {"background-position-x", P_background_position_x},
    {"background-position-y", P_background_position_y},
    {"white-space-collapse", P_white_space_collapse}, {"text-wrap", P_text_wrap},
    {"text-wrap-mode", P_text_wrap},
    // aliases and logical properties (horizontal, left to right writing)
    {"word-wrap", P_overflow_wrap}, {"grid-row-gap", P_row_gap}, {"grid-column-gap", P_column_gap},
    {"border-spacing", P_border_spacing_x}, {"transform-origin", P_transform_origin_x},
    {"object-position", P_object_position_x}, {"font-variant", P_font_variant_caps},
    {"margin-inline", P_margin_inline}, {"margin-block", P_margin_block},
    {"padding-inline", P_padding_inline}, {"padding-block", P_padding_block},
    {"inset-inline", P_inset_inline}, {"inset-block", P_inset_block},
    {"border-inline", P_border_inline}, {"border-block", P_border_block},
    {"margin-inline-start", P_margin_left}, {"margin-inline-end", P_margin_right},
    {"margin-block-start", P_margin_top}, {"margin-block-end", P_margin_bottom},
    {"padding-inline-start", P_padding_left}, {"padding-inline-end", P_padding_right},
    {"padding-block-start", P_padding_top}, {"padding-block-end", P_padding_bottom},
    {"inset-inline-start", P_left}, {"inset-inline-end", P_right},
    {"inset-block-start", P_top}, {"inset-block-end", P_bottom},
    {"border-inline-start", P_border_left}, {"border-inline-end", P_border_right},
    {"border-block-start", P_border_top}, {"border-block-end", P_border_bottom},
    {"border-inline-start-width", P_border_left_width}, {"border-inline-end-width", P_border_right_width},
    {"border-block-start-width", P_border_top_width}, {"border-block-end-width", P_border_bottom_width},
    {"border-inline-start-color", P_border_left_color}, {"border-inline-end-color", P_border_right_color},
    {"border-block-start-color", P_border_top_color}, {"border-block-end-color", P_border_bottom_color},
    {"border-inline-start-style", P_border_left_style}, {"border-inline-end-style", P_border_right_style},
    {"border-block-start-style", P_border_top_style}, {"border-block-end-style", P_border_bottom_style},
    {"border-start-start-radius", P_border_top_left_radius},
    {"border-start-end-radius", P_border_top_right_radius},
    {"border-end-end-radius", P_border_bottom_right_radius},
    {"border-end-start-radius", P_border_bottom_left_radius},
    {"inline-size", P_width}, {"block-size", P_height}, {"min-inline-size", P_min_width},
    {"min-block-size", P_min_height}, {"max-inline-size", P_max_width},
    {"max-block-size", P_max_height}, {"overflow-inline", P_overflow_x},
    {"overflow-block", P_overflow_y},
};
// Accepted and dropped: they have no effect in a static renderer.
const char* const kIgnored[] = {
    "transition", "transition-property", "transition-duration", "transition-timing-function",
    "transition-delay", "transition-behavior", "animation", "animation-name",
    "animation-duration", "animation-timing-function", "animation-delay",
    "animation-iteration-count", "animation-direction", "animation-fill-mode",
    "animation-play-state", "will-change", "scroll-behavior", "text-rendering",
    "font-smoothing", "font-feature-settings", "font-kerning", "font-variant-numeric",
    "font-variant-ligatures", "font-stretch", "font-optical-sizing", "font-variation-settings",
    "font-display", "font-synthesis", "text-size-adjust", "tap-highlight-color", "touch-action",
    "backface-visibility", "perspective", "contain", "content-visibility", "page-break-before",
    "page-break-after", "page-break-inside", "break-before", "break-after", "break-inside",
    "orphans", "widows", "resize", "scroll-margin", "scroll-margin-top", "scroll-padding",
    "scroll-padding-top", "scroll-snap-type", "scroll-snap-align", "overscroll-behavior",
    "overscroll-behavior-x", "overscroll-behavior-y", "scrollbar-width", "scrollbar-color",
    "scrollbar-gutter", "color-scheme", "quotes", "hyphens", "text-underline-offset",
    "text-decoration-thickness", "text-decoration-skip-ink", "text-underline-position",
    "unicode-bidi", "writing-mode", "caret-color", "print-color-adjust", "color-adjust",
    "forced-color-adjust", "image-rendering", "mix-blend-mode", "background-blend-mode",
    "filter", "backdrop-filter", "clip", "clip-path", "mask", "mask-image", "speak", "zoom",
    "line-clamp", "font-language-override", "text-justify", "transform-style", "outline-radius",
    "user-drag", "user-modify", "overflow-anchor", "overflow-scrolling", "container",
    "container-type", "container-name", "counter-style", "math-style", "text-emphasis",
    "column-count", "column-width", "columns", "column-rule", "column-fill", "column-span",
    "inset-area", "view-transition-name", "field-sizing", "interpolate-size", "hanging-punctuation",
};

}  // namespace

PropId propertyFromName(sv name) {
    static std::unordered_map<std::string, PropId>* table = nullptr;
    if (!table) {
        auto* t = new std::unordered_map<std::string, PropId>;
        for (int i = 0; i < P_LONGHAND_COUNT; i++) (*t)[kLonghands[i].name] = PropId(i);
        for (const NameMap& n : kOtherNames) (*t)[n.name] = n.id;
        for (const char* n : kIgnored) (*t)[n] = P_ignored;
        table = t;
    }
    auto it = table->find(std::string(name));
    if (it != table->end()) return it->second;
    // Vendor prefixes of properties that also exist without one.
    for (sv prefix : {sv("-webkit-"), sv("-moz-"), sv("-ms-"), sv("-o-")})
        if (name.size() > prefix.size() && name.substr(0, prefix.size()) == prefix) {
            it = table->find(std::string(name.substr(prefix.size())));
            if (it != table->end()) return it->second;
        }
    return P_UNKNOWN;
}

const char* propertyName(PropId id) {
    if (id < P_LONGHAND_COUNT) return kLonghands[id].name;
    for (const NameMap& n : kOtherNames)
        if (n.id == id) return n.name;
    return "";
}

uint8_t propertyFlags(PropId id) { return id < P_LONGHAND_COUNT ? kLonghands[id].flags : 0; }

// --- Colours -----------------------------------------------------------------------
namespace {

const char kNamedColors[] =
    "aliceblue:f0f8ff antiquewhite:faebd7 aqua:00ffff aquamarine:7fffd4 azure:f0ffff "
    "beige:f5f5dc bisque:ffe4c4 black:000000 blanchedalmond:ffebcd blue:0000ff "
    "blueviolet:8a2be2 brown:a52a2a burlywood:deb887 cadetblue:5f9ea0 chartreuse:7fff00 "
    "chocolate:d2691e coral:ff7f50 cornflowerblue:6495ed cornsilk:fff8dc crimson:dc143c "
    "cyan:00ffff darkblue:00008b darkcyan:008b8b darkgoldenrod:b8860b darkgray:a9a9a9 "
    "darkgreen:006400 darkgrey:a9a9a9 darkkhaki:bdb76b darkmagenta:8b008b "
    "darkolivegreen:556b2f darkorange:ff8c00 darkorchid:9932cc darkred:8b0000 "
    "darksalmon:e9967a darkseagreen:8fbc8f darkslateblue:483d8b darkslategray:2f4f4f "
    "darkslategrey:2f4f4f darkturquoise:00ced1 darkviolet:9400d3 deeppink:ff1493 "
    "deepskyblue:00bfff dimgray:696969 dimgrey:696969 dodgerblue:1e90ff firebrick:b22222 "
    "floralwhite:fffaf0 forestgreen:228b22 fuchsia:ff00ff gainsboro:dcdcdc ghostwhite:f8f8ff "
    "gold:ffd700 goldenrod:daa520 gray:808080 green:008000 greenyellow:adff2f grey:808080 "
    "honeydew:f0fff0 hotpink:ff69b4 indianred:cd5c5c indigo:4b0082 ivory:fffff0 khaki:f0e68c "
    "lavender:e6e6fa lavenderblush:fff0f5 lawngreen:7cfc00 lemonchiffon:fffacd "
    "lightblue:add8e6 lightcoral:f08080 lightcyan:e0ffff lightgoldenrodyellow:fafad2 "
    "lightgray:d3d3d3 lightgreen:90ee90 lightgrey:d3d3d3 lightpink:ffb6c1 lightsalmon:ffa07a "
    "lightseagreen:20b2aa lightskyblue:87cefa lightslategray:778899 lightslategrey:778899 "
    "lightsteelblue:b0c4de lightyellow:ffffe0 lime:00ff00 limegreen:32cd32 linen:faf0e6 "
    "magenta:ff00ff maroon:800000 mediumaquamarine:66cdaa mediumblue:0000cd "
    "mediumorchid:ba55d3 mediumpurple:9370db mediumseagreen:3cb371 mediumslateblue:7b68ee "
    "mediumspringgreen:00fa9a mediumturquoise:48d1cc mediumvioletred:c71585 "
    "midnightblue:191970 mintcream:f5fffa mistyrose:ffe4e1 moccasin:ffe4b5 navajowhite:ffdead "
    "navy:000080 oldlace:fdf5e6 olive:808000 olivedrab:6b8e23 orange:ffa500 orangered:ff4500 "
    "orchid:da70d6 palegoldenrod:eee8aa palegreen:98fb98 paleturquoise:afeeee "
    "palevioletred:db7093 papayawhip:ffefd5 peachpuff:ffdab9 peru:cd853f pink:ffc0cb "
    "plum:dda0dd powderblue:b0e0e6 purple:800080 rebeccapurple:663399 red:ff0000 "
    "rosybrown:bc8f8f royalblue:4169e1 saddlebrown:8b4513 salmon:fa8072 sandybrown:f4a460 "
    "seagreen:2e8b57 seashell:fff5ee sienna:a0522d silver:c0c0c0 skyblue:87ceeb "
    "slateblue:6a5acd slategray:708090 slategrey:708090 snow:fffafa springgreen:00ff7f "
    "steelblue:4682b4 tan:d2b48c teal:008080 thistle:d8bfd8 tomato:ff6347 turquoise:40e0d0 "
    "violet:ee82ee wheat:f5deb3 white:ffffff whitesmoke:f5f5f5 yellow:ffff00 "
    "yellowgreen:9acd32 "
    // system colours (light scheme)
    "canvas:ffffff canvastext:000000 linktext:0066cc visitedtext:551a8b activetext:ee0000 "
    "buttonface:f0f0f0 buttontext:000000 buttonborder:767676 field:ffffff fieldtext:000000 "
    "highlight:0a84ff highlighttext:ffffff graytext:6d6d6d mark:ffff00 marktext:000000 "
    "window:ffffff windowtext:000000 menu:f0f0f0 menutext:000000 infobackground:ffffff "
    "infotext:000000 threedface:f0f0f0 accentcolor:0a84ff accentcolortext:ffffff "
    "selecteditem:0a84ff selecteditemtext:ffffff ";

bool namedColor(sv name, uint32_t* rgb) {
    static std::unordered_map<std::string, uint32_t>* table = nullptr;
    if (!table) {
        auto* t = new std::unordered_map<std::string, uint32_t>;
        const char* p = kNamedColors;
        while (*p) {
            const char* colon = strchr(p, ':');
            const char* space = strchr(colon, ' ');
            (*t)[std::string(p, size_t(colon - p))] = uint32_t(strtoul(colon + 1, nullptr, 16));
            p = space + 1;
        }
        table = t;
    }
    auto it = table->find(lowerAscii(name));
    if (it == table->end()) return false;
    *rgb = it->second;
    return true;
}

bool hexColor(sv hex, Color* out) {
    for (char c : hex)
        if (!isHex(c)) return false;
    auto h = [&](size_t i) { return uint32_t(hexValue(hex[i])); };
    uint32_t r, g, b, a = 255;
    if (hex.size() == 3 || hex.size() == 4) {
        r = h(0) * 17, g = h(1) * 17, b = h(2) * 17;
        if (hex.size() == 4) a = h(3) * 17;
    } else if (hex.size() == 6 || hex.size() == 8) {
        r = h(0) * 16 + h(1), g = h(2) * 16 + h(3), b = h(4) * 16 + h(5);
        if (hex.size() == 8) a = h(6) * 16 + h(7);
    } else {
        return false;
    }
    *out = {a << 24 | r << 16 | g << 8 | b, false};
    return true;
}

uint32_t packColor(double r, double g, double b, double a) {
    auto c8 = [](double v) { return uint32_t(std::lround(std::min(255.0, std::max(0.0, v)))); };
    return c8(a * 255) << 24 | c8(r) << 16 | c8(g) << 8 | c8(b);
}

void hslToRgb(double h, double s, double l, double* r, double* g, double* b) {
    h = std::fmod(h, 360.0);
    if (h < 0) h += 360;
    s = std::min(1.0, std::max(0.0, s));
    l = std::min(1.0, std::max(0.0, l));
    auto f = [&](double n) {
        double k = std::fmod(n + h / 30, 12.0);
        double a = s * std::min(l, 1 - l);
        return l - a * std::max(-1.0, std::min({k - 3, 9 - k, 1.0}));
    };
    *r = f(0) * 255, *g = f(8) * 255, *b = f(4) * 255;
}

double linearToSrgb(double v) {
    v = std::min(1.0, std::max(0.0, v));
    return 255 * (v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055);
}
void oklabToRgb(double L, double a, double b, double* r, double* g, double* bl) {
    double l = std::pow(L + 0.3963377774 * a + 0.2158037573 * b, 3);
    double m = std::pow(L - 0.1055613458 * a - 0.0638541728 * b, 3);
    double s = std::pow(L - 0.0894841775 * a - 1.2914855480 * b, 3);
    *r = linearToSrgb(4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s);
    *g = linearToSrgb(-1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s);
    *bl = linearToSrgb(-0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s);
}

void labToRgb(double L, double a, double b, double* r, double* g, double* bl) {
    // CIE Lab (D50) -> XYZ -> linear sRGB (D65, Bradford adapted)
    double fy = (L + 16) / 116, fx = a / 500 + fy, fz = fy - b / 200;
    auto inv = [](double t) { return t * t * t > 216.0 / 24389 ? t * t * t : (116 * t - 16) / (24389.0 / 27); };
    double X = inv(fx) * 0.9642956, Y = (L > 8 ? fy * fy * fy : L / (24389.0 / 27)), Z = inv(fz) * 0.8251046;
    double x = 0.9554734 * X - 0.0230985 * Y + 0.0632593 * Z;
    double y = -0.0283697 * X + 1.0099956 * Y + 0.0210414 * Z;
    double z = 0.0123140 * X - 0.0205077 * Y + 1.3303659 * Z;
    *r = linearToSrgb(3.2409699 * x - 1.5373832 * y - 0.4986108 * z);
    *g = linearToSrgb(-0.9692436 * x + 1.8759675 * y + 0.0415551 * z);
    *bl = linearToSrgb(0.0556301 * x - 0.2039770 * y + 1.0569715 * z);
}

struct Comp {       // one component value: a token, or a function with its arguments
    const CssToken* b;
    const CssToken* e;
    const CssToken& tok() const { return *b; }
    CssToken::Type type() const { return b->type; }
    bool ident(sv name) const { return b->isIdent(name); }
    bool function(sv name) const { return b->isFunction(name); }
    bool delim(char c) const { return b->isDelim(c); }
    const CssToken* argsBegin() const { return b + 1; }
    const CssToken* argsEnd() const { return e > b + 1 && e[-1].type == CssToken::RParen ? e - 1 : e; }
};

std::vector<Comp> splitComponents(const CssToken* t, const CssToken* end) {
    std::vector<Comp> out;
    while (t < end) {
        if (t->type == CssToken::Whitespace) {
            t++;
            continue;
        }
        const CssToken* stop = t + 1;
        if (t->type == CssToken::Function || t->type == CssToken::LParen || t->type == CssToken::LBracket) {
            stop = matchingClose(t, end);
            if (stop < end) stop++;
        }
        out.push_back({t, stop});
        t = stop;
    }
    return out;
}

std::vector<std::vector<Comp>> splitCommas(const std::vector<Comp>& comps) {
    std::vector<std::vector<Comp>> out(1);
    for (const Comp& c : comps) {
        if (c.type() == CssToken::Comma) out.emplace_back();
        else out.back().push_back(c);
    }
    return out;
}

bool parseColorComp(const Comp& c, Color* out, bool quirks, int depth = 0);

// Arguments of a colour function as numbers; `none` reads as 0.
struct ColorArgs {
    double v[4] = {0, 0, 0, 1};
    bool percent[4] = {};
    int count = 0;
    bool legacy = false;        // comma separated
    bool ok = false;
    std::string hueUnit;
};
ColorArgs colorArgs(const Comp& fn, int hueIndex) {
    ColorArgs a;
    bool slash = false;
    for (const CssToken* t = fn.argsBegin(); t < fn.argsEnd(); t++) {
        if (t->type == CssToken::Whitespace) continue;
        if (t->type == CssToken::Comma) {
            a.legacy = true;
            continue;
        }
        if (t->isDelim('/')) {
            slash = true;
            continue;
        }
        int index = slash ? 3 : a.count;
        if (index > 3) return a;
        if (t->type == CssToken::Number) a.v[index] = t->number;
        else if (t->type == CssToken::Percentage) {
            a.v[index] = t->number;
            a.percent[index] = true;
        } else if (t->type == CssToken::Dimension && index == hueIndex) {
            double v = t->number;
            if (t->text == "rad") v = v * 180 / M_PI;
            else if (t->text == "grad") v = v * 0.9;
            else if (t->text == "turn") v = v * 360;
            else if (t->text != "deg") return a;
            a.v[index] = v;
        } else if (t->isIdent("none")) {
            a.v[index] = 0;
        } else {
            return a;
        }
        if (slash) {
            a.ok = a.count == 3;
            if (index == 3 && a.percent[3]) a.v[3] /= 100;
            return a;
        }
        a.count++;
    }
    if (a.count == 4 && a.percent[3]) a.v[3] /= 100;
    a.ok = a.count == 3 || (a.count == 4 && a.legacy);
    return a;
}

bool parseColorComp(const Comp& c, Color* out, bool quirks, int depth) {
    const CssToken& t = c.tok();
    if (t.type == CssToken::Hash) return hexColor(t.text, out);
    if (t.type == CssToken::Ident) {
        if (t.isIdent("transparent")) { *out = {0, false}; return true; }
        if (t.isIdent("currentcolor")) { *out = {0, true}; return true; }
        uint32_t rgb;
        if (namedColor(t.text, &rgb)) { *out = Color::rgb(rgb); return true; }
        return quirks && hexColor(t.text, out) && (t.text.size() == 3 || t.text.size() == 6);
    }
    if (quirks && (t.type == CssToken::Number || t.type == CssToken::Dimension) && c.e - c.b == 1) {
        // "color: 123456" and "color: 12abcd" in quirks mode
        std::string text = formatNumber(t.number) + t.text;
        while (text.size() < 6) text.insert(0, "0");
        return t.isInteger && t.number >= 0 && text.size() == 6 && hexColor(text, out);
    }
    if (t.type != CssToken::Function || depth > 4) return false;
    std::string fn = lowerAscii(t.text);
    double r, g, b;
    if (fn == "rgb" || fn == "rgba") {
        ColorArgs a = colorArgs(c, -1);
        if (!a.ok) return false;
        for (int i = 0; i < 3; i++)
            if (a.percent[i]) a.v[i] = a.v[i] * 255 / 100;
        *out = {packColor(a.v[0], a.v[1], a.v[2], a.v[3]), false};
        return true;
    }
    if (fn == "hsl" || fn == "hsla") {
        ColorArgs a = colorArgs(c, 0);
        if (!a.ok) return false;
        hslToRgb(a.v[0], a.v[1] / 100, a.v[2] / 100, &r, &g, &b);
        *out = {packColor(r, g, b, a.v[3]), false};
        return true;
    }
    if (fn == "hwb") {
        ColorArgs a = colorArgs(c, 0);
        if (!a.ok || a.legacy) return false;
        double w = a.v[1] / 100, k = a.v[2] / 100;
        if (w + k >= 1) {
            r = g = b = 255 * w / (w + k);
        } else {
            hslToRgb(a.v[0], 1, 0.5, &r, &g, &b);
            r = r * (1 - w - k) + 255 * w, g = g * (1 - w - k) + 255 * w, b = b * (1 - w - k) + 255 * w;
        }
        *out = {packColor(r, g, b, a.v[3]), false};
        return true;
    }
    if (fn == "oklab" || fn == "oklch" || fn == "lab" || fn == "lch") {
        bool polar = fn == "oklch" || fn == "lch", ok = fn[0] == 'o';
        ColorArgs a = colorArgs(c, polar ? 2 : -1);
        if (!a.ok || a.legacy) return false;
        double L = a.percent[0] ? a.v[0] / (ok ? 100 : 1) : a.v[0];
        double chromaScale = ok ? 0.4 : (polar ? 150 : 125);
        double x = a.percent[1] ? a.v[1] / 100 * chromaScale : a.v[1], y = a.v[2];
        if (polar) {
            double h = a.v[2] * M_PI / 180, ch = std::max(0.0, x);
            x = ch * std::cos(h), y = ch * std::sin(h);
        } else if (a.percent[2]) {
            y = a.v[2] / 100 * chromaScale;
        }
        if (ok) oklabToRgb(L, x, y, &r, &g, &b);
        else labToRgb(L, x, y, &r, &g, &b);
        *out = {packColor(r, g, b, a.v[3]), false};
        return true;
    }
    if (fn == "color") {
        // color(srgb r g b / a) and its linear variant
        const CssToken* k = c.argsBegin();
        while (k < c.argsEnd() && k->type == CssToken::Whitespace) k++;
        if (k >= c.argsEnd() || k->type != CssToken::Ident) return false;
        bool linear = k->isIdent("srgb-linear");
        if (!linear && !k->isIdent("srgb")) return false;
        Comp rest{k, c.e};
        ColorArgs a = colorArgs(rest, -1);
        if (!a.ok) return false;
        for (int i = 0; i < 3; i++) {
            double v = a.percent[i] ? a.v[i] / 100 : a.v[i];
            a.v[i] = linear ? linearToSrgb(v) : v * 255;
        }
        *out = {packColor(a.v[0], a.v[1], a.v[2], a.v[3]), false};
        return true;
    }
    if (fn == "color-mix") {
        // color-mix(in srgb, c1 p1?, c2 p2?)
        auto parts = splitCommas(splitComponents(c.argsBegin(), c.argsEnd()));
        if (parts.size() != 3 || parts[0].size() < 2 || !parts[0][0].ident("in")) return false;
        Color col[2];
        double pct[2] = {-1, -1};
        for (int i = 0; i < 2; i++) {
            bool have = false;
            for (const Comp& p : parts[size_t(i) + 1]) {
                if (p.type() == CssToken::Percentage) pct[i] = p.tok().number;
                else if (!have && parseColorComp(p, &col[i], false, depth + 1)) have = true;
                else return false;
            }
            if (!have || col[i].current) return false;
        }
        if (pct[0] < 0 && pct[1] < 0) pct[0] = pct[1] = 50;
        else if (pct[0] < 0) pct[0] = 100 - pct[1];
        else if (pct[1] < 0) pct[1] = 100 - pct[0];
        double sum = pct[0] + pct[1];
        if (sum <= 0) return false;
        double w0 = pct[0] / sum, w1 = pct[1] / sum, alphaScale = std::min(1.0, sum / 100);
        // premultiplied interpolation in sRGB
        double ch[4] = {};
        double a0 = col[0].a() / 255.0, a1 = col[1].a() / 255.0;
        double alpha = a0 * w0 + a1 * w1;
        for (int k = 0; k < 3; k++) {
            int shift = 16 - 8 * k;
            double v0 = ((col[0].argb >> shift) & 255) * a0, v1 = ((col[1].argb >> shift) & 255) * a1;
            ch[k] = alpha > 0 ? (v0 * w0 + v1 * w1) / alpha : 0;
        }
        *out = {packColor(ch[0], ch[1], ch[2], alpha * alphaScale), false};
        return true;
    }
    return false;
}

}  // namespace

bool parseColor(sv text, Color* out, bool quirks) {
    std::vector<CssToken> tokens = tokenizeCss(text);
    std::vector<Comp> comps = splitComponents(tokens.data(), tokens.data() + tokens.size());
    return comps.size() == 1 && parseColorComp(comps[0], out, quirks);
}

// "Rules for parsing a legacy colour value" (bgcolor, <font color>, ...).
bool parseLegacyColor(sv input, Color* out) {
    std::string s(trimSpace(input));
    if (s.empty() || equalsIgnoreCase(s, "transparent")) return false;
    uint32_t rgb;
    if (namedColor(s, &rgb)) {
        *out = Color::rgb(rgb);
        return true;
    }
    if (s.size() == 4 && s[0] == '#' && hexColor(sv(s).substr(1), out)) return true;
    if (s[0] == '#') s.erase(0, 1);
    for (char& c : s)
        if (!isHex(c)) c = '0';
    while (s.empty() || s.size() % 3) s += '0';
    size_t len = s.size() / 3;
    std::string part[3] = {s.substr(0, len), s.substr(len, len), s.substr(2 * len)};
    if (len > 8)
        for (auto& p : part) p = p.substr(len - 8);
    len = part[0].size();
    while (len > 2 && part[0][0] == '0' && part[1][0] == '0' && part[2][0] == '0') {
        for (auto& p : part) p.erase(0, 1);
        len--;
    }
    uint32_t v = 0;
    for (auto& p : part) v = v << 8 | uint32_t(strtoul(p.substr(0, 2).c_str(), nullptr, 16));
    *out = Color::rgb(v);
    return true;
}

// --- Value parser -------------------------------------------------------------------
namespace {

struct KeywordMap {
    const char* name;
    int value;
};

enum LengthFlags {
    LF_AUTO = 1, LF_PERCENT = 2, LF_NEGATIVE = 4, LF_NONE = 8, LF_NORMAL = 16, LF_CONTENT = 32,
    LF_NUMBER = 64,     // a bare number is accepted (line-height; quirks handled separately)
};

bool absoluteUnit(const std::string& u, double* factor) {
    if (u == "px") *factor = 1;
    else if (u == "pt") *factor = 96.0 / 72;
    else if (u == "pc") *factor = 16;
    else if (u == "in") *factor = 96;
    else if (u == "cm") *factor = 96 / 2.54;
    else if (u == "mm") *factor = 96 / 25.4;
    else if (u == "q") *factor = 96 / 101.6;
    else return false;
    return true;
}
bool relativeUnit(const std::string& u, Unit* unit) {
    if (u == "em") *unit = Unit::Em;
    else if (u == "rem") *unit = Unit::Rem;
    else if (u == "ex") *unit = Unit::Ex;
    else if (u == "ch" || u == "ic") *unit = Unit::Ch;
    else if (u == "vw" || u == "svw" || u == "lvw" || u == "dvw" || u == "vi") *unit = Unit::Vw;
    else if (u == "vh" || u == "svh" || u == "lvh" || u == "dvh" || u == "vb") *unit = Unit::Vh;
    else if (u == "vmin" || u == "svmin" || u == "lvmin" || u == "dvmin") *unit = Unit::Vmin;
    else if (u == "vmax" || u == "svmax" || u == "lvmax" || u == "dvmax") *unit = Unit::Vmax;
    else if (u == "lh" || u == "rlh") *unit = Unit::Em;     // approximation of the line height
    else return false;
    return true;
}

bool isMathFunction(const CssToken& t) {
    return t.isFunction("calc") || t.isFunction("min") || t.isFunction("max") || t.isFunction("clamp") ||
           t.isFunction("-webkit-calc");
}

struct CalcParser {
    int depth = 0;

    bool value(const CssToken*& t, const CssToken* end, CalcNode* out) {
        while (t < end && t->type == CssToken::Whitespace) t++;
        if (t >= end || ++depth > kMaxCssNesting) return false;
        bool ok = false;
        if (t->type == CssToken::Number) {
            out->value = float(t->number);
            out->unit = Unit::Number;
            ok = true;
            t++;
        } else if (t->type == CssToken::Percentage) {
            out->value = float(t->number);
            out->unit = Unit::Percent;
            ok = true;
            t++;
        } else if (t->type == CssToken::Dimension) {
            double factor;
            if (absoluteUnit(t->text, &factor)) {
                out->value = float(t->number * factor);
                out->unit = Unit::Px;
                ok = true;
            } else if (relativeUnit(t->text, &out->unit)) {
                out->value = float(t->number);
                ok = true;
            }
            t++;
        } else if (t->type == CssToken::LParen || isMathFunction(*t)) {
            const CssToken* close = matchingClose(t, end);
            const CssToken* inner = t + 1;
            if (t->type == CssToken::LParen || t->isFunction("calc") || t->isFunction("-webkit-calc")) {
                ok = sum(inner, close, out);
                while (inner < close && inner->type == CssToken::Whitespace) inner++;
                ok = ok && inner == close;
            } else {
                out->op = t->isFunction("min") ? CalcNode::Min : t->isFunction("max") ? CalcNode::Max
                                                                                      : CalcNode::Clamp;
                ok = true;
                while (ok && inner <= close) {
                    const CssToken* comma = inner;
                    while (comma < close && comma->type != CssToken::Comma) {
                        if (comma->type == CssToken::Function || comma->type == CssToken::LParen)
                            comma = matchingClose(comma, close);
                        if (comma < close) comma++;
                    }
                    CalcNode arg;
                    const CssToken* k = inner;
                    ok = sum(k, comma, &arg);
                    while (k < comma && k->type == CssToken::Whitespace) k++;
                    ok = ok && k == comma && out->args.size() < 32;
                    out->args.push_back(std::move(arg));
                    if (comma >= close) break;
                    inner = comma + 1;
                }
                if (out->op == CalcNode::Clamp) ok = ok && out->args.size() == 3;
            }
            t = close < end ? close + 1 : end;
        }
        depth--;
        return ok;
    }
    bool product(const CssToken*& t, const CssToken* end, CalcNode* out) {
        if (!value(t, end, out)) return false;
        for (;;) {
            const CssToken* k = t;
            while (k < end && k->type == CssToken::Whitespace) k++;
            if (k >= end || !(k->isDelim('*') || k->isDelim('/'))) return true;
            CalcNode node, rhs;
            node.op = k->isDelim('*') ? CalcNode::Mul : CalcNode::Div;
            t = k + 1;
            if (!value(t, end, &rhs)) return false;
            node.args.push_back(std::move(*out));
            node.args.push_back(std::move(rhs));
            *out = std::move(node);
        }
    }
    bool sum(const CssToken*& t, const CssToken* end, CalcNode* out) {
        if (!product(t, end, out)) return false;
        for (;;) {
            const CssToken* k = t;
            while (k < end && k->type == CssToken::Whitespace) k++;
            if (k >= end) return true;
            bool plus = k->isDelim('+'), minus = k->isDelim('-');
            // "1px -2px" tokenizes the sign into the number; it is not a sum.
            if (!plus && !minus) return true;
            CalcNode node, rhs;
            node.op = plus ? CalcNode::Add : CalcNode::Sub;
            t = k + 1;
            if (!product(t, end, &rhs)) return false;
            node.args.push_back(std::move(*out));
            node.args.push_back(std::move(rhs));
            *out = std::move(node);
        }
    }
};

// Constant folding for calc() made only of numbers (or only of px).
bool calcConstant(const CalcNode& n, double* out, bool* isLength, int depth = 0) {
    if (depth > kMaxCssNesting + 2) return false;
    if (n.op == CalcNode::Value) {
        if (n.unit != Unit::Number && n.unit != Unit::Px) return false;
        *out = n.value;
        *isLength = n.unit == Unit::Px;
        return true;
    }
    std::vector<double> v(n.args.size());
    std::vector<bool> len(n.args.size());
    for (size_t i = 0; i < n.args.size(); i++) {
        bool l = false;
        if (!calcConstant(n.args[i], &v[i], &l, depth + 1)) return false;
        len[i] = l;
    }
    if (v.empty()) return false;
    *isLength = len[0];
    switch (n.op) {
    case CalcNode::Add: *out = v[0] + v[1]; return len[0] == len[1];
    case CalcNode::Sub: *out = v[0] - v[1]; return len[0] == len[1];
    case CalcNode::Mul:
        *out = v[0] * v[1];
        *isLength = len[0] || len[1];
        return !(len[0] && len[1]);
    case CalcNode::Div:
        if (len[1] || v[1] == 0) return false;
        *out = v[0] / v[1];
        return true;
    case CalcNode::Min: *out = *std::min_element(v.begin(), v.end()); return true;
    case CalcNode::Max: *out = *std::max_element(v.begin(), v.end()); return true;
    case CalcNode::Clamp: *out = std::max(v[0], std::min(v[1], v[2])); return true;
    default: return false;
    }
}

struct ValueParser {
    const ParseContext& ctx;
    bool important;
    std::vector<Declaration>* out;
    bool deferred = false;      // needs an element: keep the tokens

    Declaration make(PropId prop, Declaration::Kind kind) const {
        Declaration d;
        d.prop = prop;
        d.kind = kind;
        d.important = important;
        return d;
    }
    void keyword(PropId prop, int value) {
        Declaration d = make(prop, Declaration::Keyword);
        d.keyword = value;
        out->push_back(std::move(d));
    }
    void number(PropId prop, double value) {
        Declaration d = make(prop, Declaration::Number);
        d.number = float(value);
        out->push_back(std::move(d));
    }
    void color(PropId prop, Color c) {
        Declaration d = make(prop, Declaration::ColorValue);
        d.color = c;
        out->push_back(std::move(d));
    }
    void lengthPx(PropId prop, double px) {
        Declaration d = make(prop, Declaration::Len);
        d.number = float(px);
        out->push_back(std::move(d));
    }
    void lengthKind(PropId prop, Length::Kind kind) {
        Declaration d = make(prop, Declaration::Len);
        d.lengthKind = kind;
        out->push_back(std::move(d));
    }
    template <typename T>
    void reference(PropId prop, T value) {
        Declaration d = make(prop, Declaration::Reference);
        d.ref = std::make_shared<Ref<T>>(std::move(value));
        out->push_back(std::move(d));
    }
    void wide(PropId prop, Declaration::Kind kind) { out->push_back(make(prop, kind)); }

    static bool lookup(const Comp& c, const KeywordMap* map, size_t n, int* value) {
        if (c.type() != CssToken::Ident) return false;
        for (size_t i = 0; i < n; i++)
            if (c.ident(map[i].name)) {
                *value = map[i].value;
                return true;
            }
        return false;
    }
    template <size_t N>
    bool keywordProp(PropId prop, const std::vector<Comp>& v, const KeywordMap (&map)[N]) {
        int value;
        if (v.size() != 1 || !lookup(v[0], map, N, &value)) return false;
        keyword(prop, value);
        return true;
    }

    // A length declaration from one component.
    bool lengthDecl(const Comp& c, int flags, Declaration* d) {
        const CssToken& t = c.tok();
        d->kind = Declaration::Len;
        d->lengthKind = Length::Px;
        if (t.type == CssToken::Ident) {
            if ((flags & LF_AUTO) && t.isIdent("auto")) d->lengthKind = Length::Auto;
            else if ((flags & LF_NONE) && t.isIdent("none")) d->lengthKind = Length::None;
            else if ((flags & LF_NORMAL) && t.isIdent("normal")) d->lengthKind = Length::Normal;
            else if ((flags & LF_CONTENT) && t.isIdent("min-content")) d->lengthKind = Length::MinContent;
            else if ((flags & LF_CONTENT) && (t.isIdent("max-content") || t.isIdent("intrinsic")))
                d->lengthKind = Length::MaxContent;
            else if ((flags & LF_CONTENT) && (t.isIdent("fit-content") || t.isIdent("-moz-fit-content") ||
                                              t.isIdent("-webkit-fit-content")))
                d->lengthKind = Length::FitContent;
            else if ((flags & LF_CONTENT) && (flags & LF_AUTO) &&
                     (t.isIdent("stretch") || t.isIdent("-webkit-fill-available") || t.isIdent("-moz-available")))
                d->lengthKind = Length::Auto;
            else return false;
            return true;
        }
        if (t.type == CssToken::Number) {
            if (t.number != 0 && !(flags & LF_NUMBER) && !ctx.quirks) return false;
            if (t.number < 0 && !(flags & LF_NEGATIVE)) return false;
            d->number = float(t.number);
            d->unit = Unit::Px;
            return true;
        }
        if (t.type == CssToken::Percentage) {
            if (!(flags & LF_PERCENT) || (t.number < 0 && !(flags & LF_NEGATIVE))) return false;
            d->number = float(t.number);
            d->unit = Unit::Percent;
            return true;
        }
        if (t.type == CssToken::Dimension) {
            if (t.number < 0 && !(flags & LF_NEGATIVE)) return false;
            double factor;
            if (absoluteUnit(t.text, &factor)) {
                d->number = float(t.number * factor);
                d->unit = Unit::Px;
                return true;
            }
            d->number = float(t.number);
            return relativeUnit(t.text, &d->unit);
        }
        if (isMathFunction(t)) {
            if ((flags & LF_CONTENT) && false) return false;
            CalcNode node;
            CalcParser parser;
            const CssToken* k = c.b;
            if (!parser.value(k, c.e, &node)) return false;
            double constant;
            bool isLength;
            if (calcConstant(node, &constant, &isLength)) {
                if (!isLength && constant != 0 && !(flags & LF_NUMBER)) return false;
                d->number = float(constant);
                d->unit = Unit::Px;
                return true;
            }
            d->lengthKind = Length::Calc;
            d->ref = std::make_shared<Ref<CalcNode>>(std::move(node));
            return true;
        }
        if ((flags & LF_CONTENT) && t.isFunction("fit-content")) {
            d->lengthKind = Length::FitContent;
            return true;
        }
        return false;
    }
    bool lengthProp(PropId prop, const Comp& c, int flags) {
        Declaration d = make(prop, Declaration::Len);
        if (!lengthDecl(c, flags, &d)) return false;
        out->push_back(std::move(d));
        return true;
    }

    // A computed length inside a structured value.  Relative units need an
    // element; without one the whole declaration is deferred.
    bool structLength(const Comp& c, int flags, Length* result) {
        Declaration d;
        if (!lengthDecl(c, flags, &d)) return false;
        if (d.lengthKind != Length::Px && d.lengthKind != Length::Calc) {
            *result = {0, d.lengthKind};
            return true;
        }
        if (d.lengthKind == Length::Calc) {
            if (ctx.resolver) *result = ctx.resolver->fromCalc(static_cast<Ref<CalcNode>*>(d.ref.get())->value);
            else deferred = true;
            return true;
        }
        if (d.unit == Unit::Px) *result = Length::px(d.number);
        else if (d.unit == Unit::Percent) *result = Length::percent(d.number);
        else if (ctx.resolver) *result = Length::px(ctx.resolver->toPx(d.number, d.unit));
        else deferred = true;
        return true;
    }
    bool structPx(const Comp& c, int flags, float* result) {
        Length l;
        if (!structLength(c, flags & ~LF_PERCENT, &l) || (l.kind != Length::Px && !deferred)) return false;
        *result = l.v;
        return true;
    }

    bool numberValue(const Comp& c, double* v) {
        if (c.type() == CssToken::Number) {
            *v = c.tok().number;
            return true;
        }
        if (isMathFunction(c.tok())) {
            CalcNode node;
            CalcParser parser;
            const CssToken* k = c.b;
            bool isLength;
            return parser.value(k, c.e, &node) && calcConstant(node, v, &isLength) && !isLength;
        }
        return false;
    }
    bool angle(const Comp& c, float* degrees) {
        const CssToken& t = c.tok();
        if (t.type == CssToken::Number && t.number == 0) {
            *degrees = 0;
            return true;
        }
        if (t.type != CssToken::Dimension) return false;
        if (t.text == "deg") *degrees = float(t.number);
        else if (t.text == "rad") *degrees = float(t.number * 180 / M_PI);
        else if (t.text == "grad") *degrees = float(t.number * 0.9);
        else if (t.text == "turn") *degrees = float(t.number * 360);
        else return false;
        return true;
    }
    bool colorValue(const Comp& c, Color* col) { return parseColorComp(c, col, ctx.quirks); }
    bool urlValue(const Comp& c, std::string* url) {
        if (c.type() == CssToken::Url) {
            *url = resolveUrl(ctx.baseUrl, c.tok().text);
            return true;
        }
        if (c.function("url") || c.function("src")) {
            for (const CssToken* t = c.argsBegin(); t < c.argsEnd(); t++)
                if (t->type == CssToken::String) {
                    *url = resolveUrl(ctx.baseUrl, t->text);
                    return true;
                }
        }
        return false;
    }

    // --- property groups ---
    bool sides(const PropId ids[4], const std::vector<Comp>& v, int flags) {
        if (v.empty() || v.size() > 4) return false;
        static const int kIndex[4][4] = {{0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
        for (int side = 0; side < 4; side++)
            if (!lengthProp(ids[side], v[size_t(kIndex[v.size() - 1][side])], flags)) return false;
        return true;
    }
    bool pair(PropId first, PropId second, const std::vector<Comp>& v, int flags) {
        if (v.empty() || v.size() > 2) return false;
        return lengthProp(first, v[0], flags) && lengthProp(second, v[v.size() - 1], flags);
    }
    static bool borderStyleKeyword(const Comp& c, int* value) {
        static const KeywordMap kMap[] = {
            {"none", 0}, {"hidden", 1}, {"solid", 2}, {"dashed", 3}, {"dotted", 4}, {"double", 5},
            {"groove", 6}, {"ridge", 7}, {"inset", 8}, {"outset", 9},
        };
        return lookup(c, kMap, std::size(kMap), value);
    }
    bool borderWidthDecl(PropId prop, const Comp& c) {
        if (c.ident("thin")) lengthPx(prop, 1);
        else if (c.ident("medium")) lengthPx(prop, 3);
        else if (c.ident("thick")) lengthPx(prop, 5);
        else return lengthProp(prop, c, 0);
        return true;
    }
    // border / border-<side> / outline: width || style || color
    bool borderShorthand(const std::vector<Comp>& v, const PropId* widths, const PropId* styles,
                         const PropId* colors, int n) {
        if (v.size() > 3) return false;
        const Comp* width = nullptr;
        const Comp* colorComp = nullptr;
        int style = -1;
        Color col{0, true};
        for (const Comp& c : v) {
            int s;
            Color k;
            Declaration tmp;
            if (style < 0 && borderStyleKeyword(c, &s)) style = s;
            else if (!colorComp && colorValue(c, &k)) { colorComp = &c; col = k; }
            else if (!width && (c.ident("thin") || c.ident("medium") || c.ident("thick") || lengthDecl(c, 0, &tmp)))
                width = &c;
            else if (c.ident("auto") && style < 0) style = 2;        // outline-style: auto
            else if (c.ident("invert") && !colorComp) colorComp = &c;
            else return false;
        }
        for (int i = 0; i < n; i++) {
            if (width) borderWidthDecl(widths[i], *width);
            else lengthPx(widths[i], 3);
            keyword(styles[i], style < 0 ? 0 : style);
            color(colors[i], col);
        }
        return true;
    }

    bool position(const std::vector<Comp>& v, BgLayer* p) {
        // Each entry: keyword (l r t b c) or a length.
        struct Item { char kw; Length len; };
        std::vector<Item> items;
        for (const Comp& c : v) {
            Item it{0, {}};
            if (c.ident("left")) it.kw = 'l';
            else if (c.ident("right")) it.kw = 'r';
            else if (c.ident("top")) it.kw = 't';
            else if (c.ident("bottom")) it.kw = 'b';
            else if (c.ident("center")) it.kw = 'c';
            else if (!structLength(c, LF_PERCENT | LF_NEGATIVE, &it.len)) return false;
            items.push_back(it);
        }
        if (items.empty() || items.size() > 4) return false;
        p->x = p->y = Length::percent(50);
        p->fromRight = p->fromBottom = false;
        auto setX = [&](char kw) { p->x = Length::percent(kw == 'l' ? 0 : kw == 'r' ? 100 : 50); };
        auto setY = [&](char kw) { p->y = Length::percent(kw == 't' ? 0 : kw == 'b' ? 100 : 50); };
        if (items.size() == 1) {
            if (!items[0].kw) p->x = items[0].len;
            else if (items[0].kw == 't' || items[0].kw == 'b') setY(items[0].kw);
            else setX(items[0].kw);
            return true;
        }
        if (items.size() == 2) {
            Item a = items[0], b = items[1];
            bool aVertical = a.kw == 't' || a.kw == 'b', bHorizontal = b.kw == 'l' || b.kw == 'r';
            if (aVertical || bHorizontal) {
                if ((aVertical && !b.kw) || (bHorizontal && !a.kw)) return false;
                std::swap(a, b);
            }
            if ((a.kw == 't' || a.kw == 'b') || (b.kw == 'l' || b.kw == 'r')) return false;
            if (a.kw) setX(a.kw); else p->x = a.len;
            if (b.kw) setY(b.kw); else p->y = b.len;
            return true;
        }
        // keyword [offset] pairs
        for (size_t i = 0; i < items.size();) {
            char kw = items[i].kw;
            if (!kw) return false;
            bool hasOffset = i + 1 < items.size() && !items[i + 1].kw;
            Length offset = hasOffset ? items[i + 1].len : Length::px(0);
            if (kw == 'l' || kw == 'r') {
                if (hasOffset) { p->x = offset; p->fromRight = kw == 'r'; }
                else setX(kw);
            } else if (kw == 't' || kw == 'b') {
                if (hasOffset) { p->y = offset; p->fromBottom = kw == 'b'; }
                else setY(kw);
            } else if (hasOffset) {
                return false;
            } else if (i == 0) {
                setX('c');
            } else {
                setY('c');
            }
            i += hasOffset ? 2 : 1;
        }
        return true;
    }

    bool gradient(const Comp& c, std::shared_ptr<Gradient>* result) {
        std::string fn = lowerAscii(c.tok().text);
        if (fn.compare(0, 8, "-webkit-") == 0) fn.erase(0, 8);
        if (fn.compare(0, 5, "-moz-") == 0) fn.erase(0, 5);
        auto g = std::make_shared<Gradient>();
        if (fn.compare(0, 10, "repeating-") == 0) {
            g->repeating = true;
            fn.erase(0, 10);
        }
        if (fn == "linear-gradient") g->kind = Gradient::Linear;
        else if (fn == "radial-gradient") g->kind = Gradient::Radial;
        else if (fn == "conic-gradient") g->kind = Gradient::Conic;
        else return false;
        bool prefixed = c.tok().text[0] == '-';
        auto parts = splitCommas(splitComponents(c.argsBegin(), c.argsEnd()));
        size_t first = 0;
        if (parts.empty() || parts[0].empty()) return false;
        const std::vector<Comp>& head = parts[0];
        Color probe;
        bool headIsStop = colorValue(head[0], &probe);
        if (!headIsStop) {
            first = 1;
            if (g->kind == Gradient::Linear) {
                if (head[0].ident("to") || (prefixed && head[0].type() == CssToken::Ident)) {
                    for (size_t i = head[0].ident("to") ? 1 : 0; i < head.size(); i++) {
                        int sign = prefixed ? -1 : 1;       // the old syntax names the start side
                        if (head[i].ident("left")) g->toX = int8_t(-sign);
                        else if (head[i].ident("right")) g->toX = int8_t(sign);
                        else if (head[i].ident("top")) g->toY = int8_t(-sign);
                        else if (head[i].ident("bottom")) g->toY = int8_t(sign);
                        else return false;
                    }
                    if (!g->toX && !g->toY) return false;
                    if (!g->toX) g->angle = g->toY < 0 ? 0 : 180;
                    else if (!g->toY) g->angle = g->toX < 0 ? 270 : 90;
                } else if (head.size() == 1 && angle(head[0], &g->angle)) {
                    if (prefixed) g->angle = 90 - g->angle;     // old syntax: 0deg points right
                } else {
                    return false;
                }
            } else {
                // [shape || size] [at position] / conic: [from angle] [at position]
                size_t at = 0;
                while (at < head.size() && !head[at].ident("at")) at++;
                std::vector<Length> sizes;
                for (size_t i = 0; i < at; i++) {
                    const Comp& h = head[i];
                    Length l;
                    float deg;
                    if (h.ident("circle")) g->circle = true;
                    else if (h.ident("ellipse")) g->circle = false;
                    else if (h.ident("closest-side")) g->extent = 0;
                    else if (h.ident("closest-corner")) g->extent = 1;
                    else if (h.ident("farthest-side")) g->extent = 2;
                    else if (h.ident("farthest-corner") || h.ident("cover")) g->extent = 3;
                    else if (h.ident("contain")) g->extent = 0;
                    else if (h.ident("from") && g->kind == Gradient::Conic && i + 1 < at &&
                             angle(head[i + 1], &deg)) {
                        g->angle = deg;
                        i++;
                    } else if (structLength(h, LF_PERCENT, &l)) sizes.push_back(l);
                    else return false;
                }
                if (sizes.size() == 1) {
                    g->explicitSize = true;
                    g->circle = true;
                    g->sizeX = g->sizeY = sizes[0];
                } else if (sizes.size() == 2) {
                    g->explicitSize = true;
                    g->sizeX = sizes[0];
                    g->sizeY = sizes[1];
                } else if (!sizes.empty()) {
                    return false;
                }
                if (at < head.size()) {
                    BgLayer pos;
                    if (!position(std::vector<Comp>(head.begin() + long(at) + 1, head.end()), &pos)) return false;
                    g->centerX = pos.x;
                    g->centerY = pos.y;
                    if (pos.fromRight || pos.fromBottom) return false;
                }
            }
        }
        for (size_t i = first; i < parts.size(); i++) {
            const std::vector<Comp>& p = parts[i];
            if (p.empty() || p.size() > 3) return false;
            GradientStop stop;
            if (!colorValue(p[0], &stop.color)) {
                // a lone position is a colour hint: approximated by ignoring it
                Length hint;
                if (p.size() == 1 && structLength(p[0], LF_PERCENT | LF_NEGATIVE, &hint)) continue;
                return false;
            }
            for (size_t k = 1; k < p.size(); k++) {
                GradientStop s = stop;
                float deg;
                if (g->kind == Gradient::Conic && angle(p[k], &deg)) s.position = Length::percent(deg / 3.6f);
                else if (!structLength(p[k], LF_PERCENT | LF_NEGATIVE, &s.position)) return false;
                g->stops.push_back(s);
            }
            if (p.size() == 1) g->stops.push_back(stop);
            if (g->stops.size() > 256) return false;
        }
        if (g->stops.empty()) return false;
        *result = g;
        return true;
    }

    bool image(const Comp& c, BgImage* img) {
        if (c.ident("none")) {
            *img = BgImage();
            return true;
        }
        std::string url;
        if (urlValue(c, &url)) {
            img->kind = BgImage::Url;
            img->url = url;
            return true;
        }
        if (c.type() == CssToken::Function && gradient(c, &img->gradient)) {
            img->kind = BgImage::GradientImage;
            return true;
        }
        if (c.function("image-set") || c.function("-webkit-image-set")) {
            // first candidate
            auto parts = splitComponents(c.argsBegin(), c.argsEnd());
            if (!parts.empty() && (parts[0].type() == CssToken::String)) {
                img->kind = BgImage::Url;
                img->url = resolveUrl(ctx.baseUrl, parts[0].tok().text);
                return true;
            }
            return !parts.empty() && image(parts[0], img);
        }
        return false;
    }

    static bool repeatKeyword(const Comp& c, BgRepeat* r) {
        if (c.ident("repeat")) *r = BgRepeat::Repeat;
        else if (c.ident("no-repeat")) *r = BgRepeat::NoRepeat;
        else if (c.ident("space")) *r = BgRepeat::Space;
        else if (c.ident("round")) *r = BgRepeat::Round;
        else return false;
        return true;
    }
    static bool boxKeyword(const Comp& c, BgBox* b) {
        if (c.ident("border-box")) *b = BgBox::BorderBox;
        else if (c.ident("padding-box")) *b = BgBox::PaddingBox;
        else if (c.ident("content-box")) *b = BgBox::ContentBox;
        else if (c.ident("text")) *b = BgBox::Text;
        else return false;
        return true;
    }
    bool bgSize(const std::vector<Comp>& v, BgSize* s) {
        if (v.empty() || v.size() > 2) return false;
        if (v.size() == 1 && v[0].ident("cover")) { s->kind = BgSize::Cover; return true; }
        if (v.size() == 1 && v[0].ident("contain")) { s->kind = BgSize::Contain; return true; }
        s->kind = BgSize::Explicit;
        if (!structLength(v[0], LF_PERCENT | LF_AUTO, &s->w)) return false;
        s->h = Length();
        if (v.size() == 2 && !structLength(v[1], LF_PERCENT | LF_AUTO, &s->h)) return false;
        if (s->w.isAuto() && s->h.isAuto()) s->kind = BgSize::Auto;
        return true;
    }
    bool repeatValue(const std::vector<Comp>& v, std::pair<BgRepeat, BgRepeat>* r) {
        if (v.size() == 1 && v[0].ident("repeat-x")) { *r = {BgRepeat::Repeat, BgRepeat::NoRepeat}; return true; }
        if (v.size() == 1 && v[0].ident("repeat-y")) { *r = {BgRepeat::NoRepeat, BgRepeat::Repeat}; return true; }
        if (v.empty() || v.size() > 2 || !repeatKeyword(v[0], &r->first)) return false;
        r->second = r->first;
        return v.size() == 1 || repeatKeyword(v[1], &r->second);
    }

    bool backgroundShorthand(const std::vector<Comp>& all) {
        auto layers = splitCommas(all);
        Background bg;
        Color col{0, false};
        for (size_t li = 0; li < layers.size(); li++) {
            const std::vector<Comp>& v = layers[li];
            if (v.empty()) return false;
            BgImage img;
            BgLayer pos;
            pos.x = pos.y = Length::percent(0);
            BgSize size;
            std::pair<BgRepeat, BgRepeat> rep{BgRepeat::Repeat, BgRepeat::Repeat};
            BgBox origin = BgBox::PaddingBox, clip = BgBox::BorderBox;
            bool fixed = false, haveImage = false, havePos = false, haveRepeat = false, haveColor = false;
            int boxes = 0;
            for (size_t i = 0; i < v.size();) {
                const Comp& c = v[i];
                BgRepeat r;
                BgBox b;
                Color k;
                if (!haveImage && image(c, &img)) {
                    haveImage = true;
                    i++;
                } else if (!haveRepeat && (repeatKeyword(c, &r) || c.ident("repeat-x") || c.ident("repeat-y"))) {
                    size_t n = (i + 1 < v.size() && repeatKeyword(v[i + 1], &r) && !c.ident("repeat-x") &&
                                !c.ident("repeat-y")) ? 2 : 1;
                    if (!repeatValue(std::vector<Comp>(v.begin() + long(i), v.begin() + long(i + n)), &rep)) return false;
                    haveRepeat = true;
                    i += n;
                } else if (c.ident("scroll") || c.ident("fixed") || c.ident("local")) {
                    fixed = c.ident("fixed");
                    i++;
                } else if (boxKeyword(c, &b)) {
                    if (boxes == 0) origin = clip = b;
                    else clip = b;
                    boxes++;
                    i++;
                } else if (!haveColor && li + 1 == layers.size() && colorValue(c, &k)) {
                    col = k;
                    haveColor = true;
                    i++;
                } else if (!havePos) {
                    // position [/ size]: take the longest run that parses
                    size_t n = 0;
                    while (i + n < v.size() && n < 4) {
                        const Comp& q = v[i + n];
                        Declaration tmp;
                        bool kw = q.ident("left") || q.ident("right") || q.ident("top") ||
                                  q.ident("bottom") || q.ident("center");
                        if (!kw && !lengthDecl(q, LF_PERCENT | LF_NEGATIVE, &tmp)) break;
                        n++;
                    }
                    if (n == 0 || !position(std::vector<Comp>(v.begin() + long(i), v.begin() + long(i + n)), &pos))
                        return false;
                    havePos = true;
                    i += n;
                    if (i < v.size() && v[i].delim('/')) {
                        i++;
                        size_t m = 0;
                        std::vector<Comp> sz;
                        while (i + m < v.size() && m < 2) {
                            const Comp& q = v[i + m];
                            Declaration tmp;
                            if (!(q.ident("cover") || q.ident("contain") || q.ident("auto") ||
                                  lengthDecl(q, LF_PERCENT, &tmp)))
                                break;
                            sz.push_back(q);
                            m++;
                            if (q.ident("cover") || q.ident("contain")) break;
                        }
                        if (!bgSize(sz, &size)) return false;
                        i += m;
                    }
                } else {
                    return false;
                }
            }
            bg.images.push_back(img);
            bg.positions.push_back(pos);
            bg.sizes.push_back(size);
            bg.repeats.push_back(rep);
            bg.origins.push_back(origin);
            bg.clips.push_back(clip);
            bg.fixed.push_back(fixed);
        }
        if (deferred) return true;
        color(P_background_color, col);
        // One declaration per longhand keeps the cascade per property.
        auto emit = [&](PropId prop, Background part) { reference(prop, std::move(part)); };
        Background b;
        b.images = bg.images; emit(P_background_image, b); b = Background();
        b.positions = bg.positions; emit(P_background_position, b); b = Background();
        b.sizes = bg.sizes; emit(P_background_size, b); b = Background();
        b.repeats = bg.repeats; emit(P_background_repeat, b); b = Background();
        b.origins = bg.origins; emit(P_background_origin, b); b = Background();
        b.clips = bg.clips; emit(P_background_clip, b); b = Background();
        b.fixed = bg.fixed; emit(P_background_attachment, b);
        return true;
    }

    bool shadows(PropId prop, const std::vector<Comp>& all, bool box) {
        if (all.size() == 1 && all[0].ident("none")) {
            keyword(prop, 0);
            return true;
        }
        std::vector<Shadow> list;
        for (const auto& v : splitCommas(all)) {
            Shadow s;
            int lengths = 0;
            bool haveColor = false;
            for (const Comp& c : v) {
                float px;
                if (box && c.ident("inset")) s.inset = true;
                else if (!haveColor && colorValue(c, &s.color)) haveColor = true;
                else if (lengths < (box ? 4 : 3) && structPx(c, LF_NEGATIVE, &px)) {
                    (lengths == 0 ? s.x : lengths == 1 ? s.y : lengths == 2 ? s.blur : s.spread) = px;
                    lengths++;
                } else {
                    return false;
                }
            }
            if (lengths < 2 || s.blur < 0) return false;
            list.push_back(s);
            if (list.size() > 32) return false;
        }
        reference(prop, std::move(list));
        return true;
    }

    bool transformList(const std::vector<Comp>& v) {
        if (v.size() == 1 && v[0].ident("none")) {
            keyword(P_transform, 0);
            return true;
        }
        std::vector<TransformOp> ops;
        for (const Comp& c : v) {
            if (c.type() != CssToken::Function) return false;
            std::string fn = lowerAscii(c.tok().text);
            auto args = splitCommas(splitComponents(c.argsBegin(), c.argsEnd()));
            std::vector<Comp> a;
            for (auto& part : args) {
                if (part.size() != 1) {
                    // modern space separated arguments: rotate(1turn) only has one anyway
                    for (auto& q : part) a.push_back(q);
                } else {
                    a.push_back(part[0]);
                }
            }
            TransformOp op;
            double n1 = 0, n2 = 0;
            float d1 = 0, d2 = 0;
            auto scaleArg = [&](const Comp& q, double* out) {
                if (q.type() == CssToken::Percentage) { *out = q.tok().number / 100; return true; }
                return numberValue(q, out);
            };
            if (fn == "translate" || fn == "translatex" || fn == "translatey" || fn == "translate3d") {
                op.kind = TransformOp::Translate;
                if (a.empty()) return false;
                Length first;
                if (!structLength(a[0], LF_PERCENT | LF_NEGATIVE, &first)) return false;
                if (fn == "translatey") op.y = first;
                else op.x = first;
                if (fn != "translatex" && fn != "translatey" && a.size() >= 2 &&
                    !structLength(a[1], LF_PERCENT | LF_NEGATIVE, &op.y))
                    return false;
            } else if (fn == "translatez" || fn == "perspective" || fn == "rotatex" || fn == "rotatey" ||
                       fn == "scalez") {
                continue;       // no effect in two dimensions (approximation)
            } else if (fn == "scale" || fn == "scalex" || fn == "scaley" || fn == "scale3d") {
                op.kind = TransformOp::Scale;
                if (a.empty() || !scaleArg(a[0], &n1)) return false;
                n2 = n1;
                if ((fn == "scale" || fn == "scale3d") && a.size() >= 2 && !scaleArg(a[1], &n2)) return false;
                op.a = fn == "scaley" ? 1 : float(n1);
                op.d = fn == "scalex" ? 1 : float(n2);
            } else if (fn == "rotate" || fn == "rotatez") {
                op.kind = TransformOp::Rotate;
                if (a.size() != 1 || !angle(a[0], &d1)) return false;
                op.a = d1;
            } else if (fn == "skew" || fn == "skewx" || fn == "skewy") {
                op.kind = TransformOp::Skew;
                if (a.empty() || !angle(a[0], &d1)) return false;
                if (fn == "skew" && a.size() >= 2 && !angle(a[1], &d2)) return false;
                op.a = fn == "skewy" ? 0 : d1;
                op.b = fn == "skewy" ? d1 : d2;
            } else if (fn == "matrix") {
                op.kind = TransformOp::Matrix;
                if (a.size() != 6) return false;
                double m[6];
                for (int i = 0; i < 6; i++)
                    if (!numberValue(a[size_t(i)], &m[i])) return false;
                op.a = float(m[0]), op.b = float(m[1]), op.c = float(m[2]), op.d = float(m[3]);
                op.e = float(m[4]), op.f = float(m[5]);
            } else {
                return false;
            }
            ops.push_back(op);
            if (ops.size() > 32) return false;
        }
        reference(P_transform, std::move(ops));
        return true;
    }

    static bool listTypeKeyword(const Comp& c, int* value) {
        static const KeywordMap kMap[] = {
            {"disc", int(ListType::Disc)}, {"circle", int(ListType::Circle)},
            {"square", int(ListType::Square)}, {"decimal", int(ListType::Decimal)},
            {"decimal-leading-zero", int(ListType::DecimalLeadingZero)},
            {"lower-alpha", int(ListType::LowerAlpha)}, {"lower-latin", int(ListType::LowerAlpha)},
            {"upper-alpha", int(ListType::UpperAlpha)}, {"upper-latin", int(ListType::UpperAlpha)},
            {"lower-roman", int(ListType::LowerRoman)}, {"upper-roman", int(ListType::UpperRoman)},
            {"lower-greek", int(ListType::LowerGreek)}, {"none", int(ListType::None)},
            {"disclosure-open", int(ListType::DisclosureOpen)},
            {"disclosure-closed", int(ListType::DisclosureClosed)},
        };
        return lookup(c, kMap, std::size(kMap), value);
    }

    bool contentValue(const std::vector<Comp>& v) {
        if (v.size() == 1 && v[0].ident("normal")) {
            keyword(P_content, 0);
            return true;
        }
        std::vector<ContentItem> items;
        if (v.size() == 1 && v[0].ident("none")) {
            reference(P_content, std::move(items));
            return true;
        }
        for (const Comp& c : v) {
            ContentItem it;
            if (c.delim('/')) break;            // alternative text follows
            if (c.type() == CssToken::String) {
                it.text = c.tok().text;
            } else if (c.function("counter") || c.function("counters")) {
                auto a = splitCommas(splitComponents(c.argsBegin(), c.argsEnd()));
                bool many = c.function("counters");
                if (a.empty() || a[0].size() != 1 || a[0][0].type() != CssToken::Ident) return false;
                it.kind = many ? ContentItem::Counters : ContentItem::Counter;
                it.text = a[0][0].tok().text;
                size_t styleIndex = 1;
                if (many) {
                    if (a.size() < 2 || a[1].size() != 1 || a[1][0].type() != CssToken::String) return false;
                    it.separator = a[1][0].tok().text;
                    styleIndex = 2;
                }
                if (a.size() > styleIndex && a[styleIndex].size() == 1) {
                    int style;
                    if (listTypeKeyword(a[styleIndex][0], &style)) it.style = ListType(style);
                }
            } else if (c.function("attr")) {
                const CssToken* k = c.argsBegin();
                while (k < c.argsEnd() && k->type == CssToken::Whitespace) k++;
                if (k >= c.argsEnd() || k->type != CssToken::Ident) return false;
                it.kind = ContentItem::Attr;
                it.text = lowerAscii(k->text);
            } else if (c.ident("open-quote")) {
                it.kind = ContentItem::OpenQuote;
            } else if (c.ident("close-quote")) {
                it.kind = ContentItem::CloseQuote;
            } else if (c.ident("no-open-quote") || c.ident("no-close-quote")) {
                continue;
            } else if (urlValue(c, &it.text)) {
                it.kind = ContentItem::Image;
            } else {
                return false;
            }
            items.push_back(std::move(it));
            if (items.size() > 64) return false;
        }
        reference(P_content, std::move(items));
        return true;
    }

    bool counters(PropId prop, const std::vector<Comp>& v, int defaultValue) {
        if (v.size() == 1 && v[0].ident("none")) {
            keyword(prop, 0);
            return true;
        }
        std::vector<CounterOp> ops;
        for (size_t i = 0; i < v.size(); i++) {
            if (v[i].type() != CssToken::Ident) return false;
            CounterOp op{ctx.atoms->get(v[i].tok().text), defaultValue};
            if (i + 1 < v.size() && v[i + 1].type() == CssToken::Number && v[i + 1].tok().isInteger) {
                op.value = int(v[i + 1].tok().number);
                i++;
            }
            ops.push_back(op);
            if (ops.size() > 64) return false;
        }
        if (ops.empty()) return false;
        reference(prop, std::move(ops));
        return true;
    }

    // --- grid ---
    bool trackBreadth(const Comp& c, GridTrack::Kind* kind, Length* len, bool allowFr) {
        const CssToken& t = c.tok();
        if (t.isIdent("auto")) *kind = GridTrack::Auto;
        else if (t.isIdent("min-content")) *kind = GridTrack::MinContent;
        else if (t.isIdent("max-content")) *kind = GridTrack::MaxContent;
        else if (t.type == CssToken::Dimension && t.text == "fr") {
            if (!allowFr || t.number < 0) return false;
            *kind = GridTrack::Fr;
            *len = {float(t.number), Length::Px};
        } else {
            *kind = GridTrack::Fixed;
            return structLength(c, LF_PERCENT, len);
        }
        return true;
    }
    bool trackSize(const Comp& c, GridTrack* tr) {
        if (c.function("minmax")) {
            auto a = splitCommas(splitComponents(c.argsBegin(), c.argsEnd()));
            if (a.size() != 2 || a[0].size() != 1 || a[1].size() != 1) return false;
            return trackBreadth(a[0][0], &tr->minKind, &tr->min, false) &&
                   trackBreadth(a[1][0], &tr->maxKind, &tr->max, true);
        }
        if (c.function("fit-content")) {
            auto a = splitComponents(c.argsBegin(), c.argsEnd());
            if (a.size() != 1) return false;
            tr->minKind = GridTrack::Auto;
            tr->maxKind = GridTrack::FitContent;
            return structLength(a[0], LF_PERCENT, &tr->max);
        }
        if (!trackBreadth(c, &tr->maxKind, &tr->max, true)) return false;
        if (tr->maxKind == GridTrack::Fr) tr->minKind = GridTrack::Auto;
        else {
            tr->minKind = tr->maxKind;
            tr->min = tr->max;
        }
        return true;
    }
    bool trackList(const std::vector<Comp>& v, GridTemplate* tpl, int depth = 0) {
        for (const Comp& c : v) {
            if (c.type() == CssToken::LBracket) {
                for (const CssToken* t = c.b + 1; t < c.e; t++)
                    if (t->type == CssToken::Ident) tpl->lineNames.push_back({t->text, int(tpl->tracks.size())});
            } else if (c.function("repeat")) {
                if (depth) return false;
                auto a = splitCommas(splitComponents(c.argsBegin(), c.argsEnd()));
                if (a.size() != 2 || a[0].size() != 1) return false;
                GridTemplate inner;
                if (!trackList(a[1], &inner, depth + 1) || inner.tracks.empty()) return false;
                int count = 1;
                bool automatic = a[0][0].ident("auto-fill") || a[0][0].ident("auto-fit");
                if (automatic) {
                    if (tpl->autoStart >= 0) return false;
                    tpl->autoStart = int(tpl->tracks.size());
                    tpl->autoCount = int(inner.tracks.size());
                    tpl->autoFit = a[0][0].ident("auto-fit");
                } else if (a[0][0].type() == CssToken::Number && a[0][0].tok().isInteger &&
                           a[0][0].tok().number >= 1) {
                    count = int(std::min(1000.0, a[0][0].tok().number));
                } else {
                    return false;
                }
                for (int i = 0; i < count; i++) {
                    for (auto& name : inner.lineNames)
                        tpl->lineNames.push_back({name.first, name.second + int(tpl->tracks.size())});
                    for (auto& tr : inner.tracks) tpl->tracks.push_back(tr);
                    if (tpl->tracks.size() > 2000) return false;
                }
            } else if (c.ident("subgrid") || c.ident("masonry")) {
                return false;
            } else {
                GridTrack tr;
                if (!trackSize(c, &tr)) return false;
                tpl->tracks.push_back(tr);
                if (tpl->tracks.size() > 2000) return false;
            }
        }
        return true;
    }
    bool gridTemplate(PropId prop, const std::vector<Comp>& v) {
        GridTemplate tpl;
        if (!(v.size() == 1 && v[0].ident("none")) && !trackList(v, &tpl)) return false;
        reference(prop, std::move(tpl));
        return true;
    }
    bool gridAreas(const std::vector<Comp>& v) {
        std::vector<std::vector<std::string>> rows;
        if (!(v.size() == 1 && v[0].ident("none"))) {
            for (const Comp& c : v) {
                if (c.type() != CssToken::String) return false;
                std::vector<std::string> row;
                for (sv name : splitSpace(c.tok().text)) row.emplace_back(name);
                if (row.empty() || (!rows.empty() && row.size() != rows[0].size())) return false;
                rows.push_back(std::move(row));
                if (rows.size() > 200) return false;
            }
        }
        reference(P_grid_template_areas, std::move(rows));
        return true;
    }
    bool gridLine(const std::vector<Comp>& v, GridLine* line) {
        *line = GridLine();
        if (v.size() == 1 && v[0].ident("auto")) return true;
        bool span = false, haveNumber = false;
        for (const Comp& c : v) {
            if (c.ident("span")) span = true;
            else if (c.type() == CssToken::Number && c.tok().isInteger && c.tok().number != 0 && !haveNumber) {
                line->value = int(std::max(-10000.0, std::min(10000.0, c.tok().number)));
                haveNumber = true;
            } else if (c.type() == CssToken::Ident && line->name.empty()) {
                line->name = c.tok().text;
            } else {
                return false;
            }
        }
        if (v.empty()) return false;
        if (span) {
            line->kind = GridLine::Span;
            if (!haveNumber) line->value = 1;
            if (line->value < 1) return false;
            line->name.clear();         // span <name> is treated as span 1
        } else if (haveNumber) {
            line->kind = GridLine::Line;
            line->name.clear();
        } else {
            line->kind = GridLine::Name;
        }
        return true;
    }
    bool gridPlacement(PropId start, PropId end, const std::vector<Comp>& v) {
        std::vector<Comp> a, b;
        bool second = false;
        for (const Comp& c : v) {
            if (c.delim('/')) {
                if (second) return false;
                second = true;
            } else {
                (second ? b : a).push_back(c);
            }
        }
        GridLine s, e;
        if (!gridLine(a, &s)) return false;
        if (second) {
            if (!gridLine(b, &e)) return false;
        } else if (s.kind == GridLine::Name) {
            e = s;
        }
        reference(start, s);
        reference(end, e);
        return true;
    }

    bool fontFamily(const std::vector<Comp>& all) {
        static const char* const kMono[] = {
            "monospace", "ui-monospace", "courier", "courier new", "consolas", "menlo", "monaco",
            "jetbrains mono", "sf mono", "sfmono-regular", "fira code", "fira mono",
            "source code pro", "roboto mono", "ubuntu mono", "dejavu sans mono", "liberation mono",
            "lucida console", "andale mono", "cascadia code", "cascadia mono", "ibm plex mono",
            "inconsolata", "noto sans mono", "droid sans mono", "hack", "terminal", "fixedsys",
        };
        static const char* const kSans[] = {
            "sans-serif", "serif", "system-ui", "ui-sans-serif", "ui-serif", "ui-rounded", "cursive",
            "fantasy", "math", "emoji", "inter", "arial", "helvetica", "helvetica neue", "verdana",
            "tahoma", "trebuchet ms", "segoe ui", "roboto", "open sans", "noto sans", "ubuntu",
            "lato", "times", "times new roman", "georgia", "garamond", "palatino", "cambria",
            "calibri", "dejavu sans", "dejavu serif", "liberation sans", "liberation serif",
            "-apple-system", "blinkmacsystemfont", "sf pro text", "sf pro display", "lucida grande",
            "geneva", "impact", "comic sans ms", "book antiqua", "noto serif", "source sans pro",
            "montserrat", "poppins", "raleway", "pt sans", "pt serif", "fira sans", "cantarell",
            "oxygen", "droid sans", "arial black", "century gothic", "optima", "charter",
        };
        auto families = splitCommas(all);
        for (const auto& v : families) {
            if (v.empty()) return false;
            std::string name;
            if (v.size() == 1 && v[0].type() == CssToken::String) {
                name = v[0].tok().text;
            } else {
                for (const Comp& c : v) {
                    if (c.type() != CssToken::Ident) return false;
                    if (!name.empty()) name += ' ';
                    name += c.tok().text;
                }
            }
            name = lowerAscii(collapseSpace(name));
            bool generic = families.size() == 1 && name == "monospace" && v[0].type() == CssToken::Ident;
            for (const char* m : kMono)
                if (name == m) { keyword(P_font_family, int(FontFamily::Mono) | (generic ? 2 : 0)); return true; }
            for (const char* s : kSans)
                if (name == s) { keyword(P_font_family, int(FontFamily::Sans)); return true; }
            // An unknown family is not installed: the next one is tried.
        }
        keyword(P_font_family, int(FontFamily::Sans));
        return true;
    }

    bool fontSize(const Comp& c) {
        static const KeywordMap kMap[] = {
            {"xx-small", 0}, {"x-small", 1}, {"small", 2}, {"medium", 3}, {"large", 4},
            {"x-large", 5}, {"xx-large", 6}, {"xxx-large", 7}, {"larger", 20}, {"smaller", 21},
            {"-webkit-xxx-large", 7},
        };
        int value;
        if (lookup(c, kMap, std::size(kMap), &value)) {
            keyword(P_font_size, value);
            return true;
        }
        return lengthProp(P_font_size, c, LF_PERCENT);
    }
    bool fontWeight(const Comp& c) {
        if (c.ident("normal")) number(P_font_weight, 400);
        else if (c.ident("bold")) number(P_font_weight, 700);
        else if (c.ident("bolder")) keyword(P_font_weight, 1);
        else if (c.ident("lighter")) keyword(P_font_weight, 2);
        else if (c.type() == CssToken::Number && c.tok().number >= 1 && c.tok().number <= 1000)
            number(P_font_weight, c.tok().number);
        else return false;
        return true;
    }
    bool lineHeight(const Comp& c) {
        if (c.type() == CssToken::Number && c.tok().number >= 0) {
            number(P_line_height, c.tok().number);
            return true;
        }
        double n;
        if (isMathFunction(c.tok()) && numberValue(c, &n) && n >= 0) {
            number(P_line_height, n);
            return true;
        }
        return lengthProp(P_line_height, c, LF_PERCENT | LF_NORMAL);
    }

    bool fontShorthand(const std::vector<Comp>& v) {
        if (v.size() == 1 && v[0].type() == CssToken::Ident) {
            static const char* const kSystem[] = {"caption", "icon", "menu", "message-box", "small-caption", "status-bar"};
            for (const char* s : kSystem)
                if (v[0].ident(s)) {
                    keyword(P_font_style, 0);
                    keyword(P_font_variant_caps, 0);
                    number(P_font_weight, 400);
                    lengthPx(P_font_size, 13);
                    lengthKind(P_line_height, Length::Normal);
                    keyword(P_font_family, int(FontFamily::Sans));
                    return true;
                }
        }
        size_t i = 0;
        int style = 0, caps = 0;
        const Comp* weight = nullptr;
        for (; i < v.size() && i < 4; i++) {
            const Comp& c = v[i];
            if (c.ident("normal")) continue;
            if (c.ident("italic") || c.ident("oblique")) style = 1;
            else if (c.ident("small-caps")) caps = 1;
            else if (c.ident("bold") || c.ident("bolder") || c.ident("lighter") ||
                     (c.type() == CssToken::Number && !weight && i + 1 < v.size()))
                weight = &c;
            else if (c.ident("condensed") || c.ident("expanded") || c.ident("semi-condensed") ||
                     c.ident("semi-expanded") || c.ident("extra-condensed") || c.ident("extra-expanded") ||
                     c.ident("ultra-condensed") || c.ident("ultra-expanded"))
                continue;
            else break;
        }
        if (i >= v.size()) return false;
        keyword(P_font_style, style);
        keyword(P_font_variant_caps, caps);
        if (weight) {
            if (!fontWeight(*weight)) return false;
        } else {
            number(P_font_weight, 400);
        }
        if (!fontSize(v[i])) return false;
        i++;
        if (i < v.size() && v[i].delim('/')) {
            if (i + 1 >= v.size() || !lineHeight(v[i + 1])) return false;
            i += 2;
        } else {
            lengthKind(P_line_height, Length::Normal);
        }
        if (i >= v.size()) return false;
        return fontFamily(std::vector<Comp>(v.begin() + long(i), v.end()));
    }

    static bool alignKeyword(const std::vector<Comp>& v, int* value, bool content) {
        static const KeywordMap kMap[] = {
            {"auto", int(Align::Auto)}, {"normal", int(Align::Normal)}, {"stretch", int(Align::Stretch)},
            {"start", int(Align::Start)}, {"end", int(Align::End)}, {"center", int(Align::Center)},
            {"flex-start", int(Align::FlexStart)}, {"flex-end", int(Align::FlexEnd)},
            {"baseline", int(Align::Baseline)}, {"space-between", int(Align::SpaceBetween)},
            {"space-around", int(Align::SpaceAround)}, {"space-evenly", int(Align::SpaceEvenly)},
            {"left", int(Align::Left)}, {"right", int(Align::Right)},
            {"self-start", int(Align::Start)}, {"self-end", int(Align::End)},
            {"anchor-center", int(Align::Center)},
        };
        (void)content;
        size_t i = 0;
        // "safe center", "unsafe end", "first baseline", "last baseline"
        if (v.size() == 2 && (v[0].ident("safe") || v[0].ident("unsafe") || v[0].ident("first") ||
                              v[0].ident("last")))
            i = 1;
        else if (v.size() != 1) return false;
        return lookup(v[i], kMap, std::size(kMap), value);
    }

    bool parse(PropId prop, const std::vector<Comp>& v);
    bool parseShorthand(PropId prop, const std::vector<Comp>& v);
};

const PropId kMarginIds[4] = {P_margin_top, P_margin_right, P_margin_bottom, P_margin_left};
const PropId kPaddingIds[4] = {P_padding_top, P_padding_right, P_padding_bottom, P_padding_left};
const PropId kInsetIds[4] = {P_top, P_right, P_bottom, P_left};
const PropId kBorderWidthIds[4] = {P_border_top_width, P_border_right_width, P_border_bottom_width, P_border_left_width};
const PropId kBorderStyleIds[4] = {P_border_top_style, P_border_right_style, P_border_bottom_style, P_border_left_style};
const PropId kBorderColorIds[4] = {P_border_top_color, P_border_right_color, P_border_bottom_color, P_border_left_color};
const PropId kRadiusIds[4] = {P_border_top_left_radius, P_border_top_right_radius, P_border_bottom_right_radius, P_border_bottom_left_radius};

bool ValueParser::parse(PropId prop, const std::vector<Comp>& v) {
    if (v.empty()) return false;
    const Comp& c = v[0];
    bool single = v.size() == 1;
    int kw;
    switch (prop) {
    case P_color: case P_background_color: case P_border_top_color: case P_border_right_color:
    case P_border_bottom_color: case P_border_left_color: case P_outline_color:
    case P_text_decoration_color: case P_accent_color: {
        Color col;
        if (!single) return false;
        if ((prop == P_accent_color && c.ident("auto")) || (prop == P_outline_color && c.ident("invert")))
            col = {0, true};
        else if (!colorValue(c, &col)) return false;
        color(prop, col);
        return true;
    }
    case P_font_size: return single && fontSize(c);
    case P_font_family: return fontFamily(v);
    case P_font_weight: return single && fontWeight(c);
    case P_font_style:
        if (c.ident("normal") && single) keyword(prop, 0);
        else if (c.ident("italic") || c.ident("oblique")) keyword(prop, 1);
        else return false;
        return true;
    case P_font_variant_caps:
        keyword(prop, single && (c.ident("small-caps") || c.ident("all-small-caps")) ? 1 : 0);
        return true;
    case P_line_height: return single && lineHeight(c);
    case P_letter_spacing: case P_word_spacing:
        if (single && c.ident("normal")) { lengthPx(prop, 0); return true; }
        return single && lengthProp(prop, c, LF_NEGATIVE);
    case P_text_align: {
        static const KeywordMap kMap[] = {
            {"start", int(TextAlign::Start)}, {"left", int(TextAlign::Left)}, {"right", int(TextAlign::Right)},
            {"center", int(TextAlign::Center)}, {"justify", int(TextAlign::Justify)},
            {"end", int(TextAlign::End)}, {"-webkit-left", int(TextAlign::BlockLeft)},
            {"-webkit-center", int(TextAlign::BlockCenter)}, {"-webkit-right", int(TextAlign::BlockRight)},
            {"-moz-left", int(TextAlign::BlockLeft)}, {"-moz-center", int(TextAlign::BlockCenter)},
            {"-moz-right", int(TextAlign::BlockRight)}, {"match-parent", int(TextAlign::Start)},
            {"-webkit-match-parent", int(TextAlign::Start)},
        };
        return keywordProp(prop, v, kMap);
    }
    case P_text_indent: return lengthProp(prop, c, LF_PERCENT | LF_NEGATIVE);
    case P_text_transform: {
        static const KeywordMap kMap[] = {{"none", 0}, {"uppercase", 1}, {"lowercase", 2}, {"capitalize", 3}};
        return keywordProp(prop, v, kMap);
    }
    case P_white_space: {
        static const KeywordMap kMap[] = {
            {"normal", 0}, {"nowrap", 1}, {"pre", 2}, {"pre-wrap", 3}, {"pre-line", 4},
            {"break-spaces", 5}, {"-moz-pre-wrap", 3}, {"-webkit-nowrap", 1},
        };
        return keywordProp(prop, v, kMap);
    }
    case P_word_break: {
        static const KeywordMap kMap[] = {{"normal", 0}, {"break-all", 1}, {"keep-all", 2}, {"break-word", 3}};
        return keywordProp(prop, v, kMap);
    }
    case P_overflow_wrap: {
        static const KeywordMap kMap[] = {{"normal", 0}, {"break-word", 1}, {"anywhere", 2}};
        return keywordProp(prop, v, kMap);
    }
    case P_visibility: {
        static const KeywordMap kMap[] = {{"visible", 0}, {"hidden", 1}, {"collapse", 2}};
        return keywordProp(prop, v, kMap);
    }
    case P_cursor: {
        static const KeywordMap kMap[] = {
            {"auto", int(Cursor::Auto)}, {"default", int(Cursor::Default)}, {"pointer", int(Cursor::Pointer)},
            {"text", int(Cursor::Text)}, {"vertical-text", int(Cursor::Text)}, {"wait", int(Cursor::Wait)},
            {"progress", int(Cursor::Progress)}, {"crosshair", int(Cursor::Crosshair)},
            {"move", int(Cursor::Move)}, {"all-scroll", int(Cursor::Move)},
            {"not-allowed", int(Cursor::NotAllowed)}, {"no-drop", int(Cursor::NotAllowed)},
            {"grab", int(Cursor::Grab)}, {"grabbing", int(Cursor::Grabbing)},
            {"ew-resize", int(Cursor::EwResize)}, {"e-resize", int(Cursor::EwResize)},
            {"w-resize", int(Cursor::EwResize)}, {"col-resize", int(Cursor::EwResize)},
            {"ns-resize", int(Cursor::NsResize)}, {"n-resize", int(Cursor::NsResize)},
            {"s-resize", int(Cursor::NsResize)}, {"row-resize", int(Cursor::NsResize)},
            {"nesw-resize", int(Cursor::NeswResize)}, {"ne-resize", int(Cursor::NeswResize)},
            {"sw-resize", int(Cursor::NeswResize)}, {"nwse-resize", int(Cursor::NwseResize)},
            {"nw-resize", int(Cursor::NwseResize)}, {"se-resize", int(Cursor::NwseResize)},
            {"help", int(Cursor::Help)}, {"zoom-in", int(Cursor::ZoomIn)}, {"zoom-out", int(Cursor::ZoomOut)},
            {"none", int(Cursor::None)}, {"context-menu", int(Cursor::Default)}, {"cell", int(Cursor::Crosshair)},
            {"copy", int(Cursor::Default)}, {"alias", int(Cursor::Default)},
        };
        // Custom cursor images are skipped; the keyword at the end decides.
        if (!lookup(v.back(), kMap, std::size(kMap), &kw)) return false;
        keyword(prop, kw);
        return true;
    }
    case P_list_style_type:
        if (!single) return false;
        if (listTypeKeyword(c, &kw)) keyword(prop, kw);
        else if (c.type() == CssToken::String) keyword(prop, int(ListType::None));
        else if (c.type() == CssToken::Ident) keyword(prop, int(ListType::Decimal));
        else return false;
        return true;
    case P_list_style_position: {
        static const KeywordMap kMap[] = {{"outside", 0}, {"inside", 1}};
        return keywordProp(prop, v, kMap);
    }
    case P_list_style_image: {
        std::string url;
        if (single && c.ident("none")) keyword(prop, 0);
        else if (single && urlValue(c, &url)) reference(prop, url);
        else return false;
        return true;
    }
    case P_border_collapse: {
        static const KeywordMap kMap[] = {{"separate", 0}, {"collapse", 1}};
        return keywordProp(prop, v, kMap);
    }
    case P_border_spacing_x:        // "border-spacing: h [v]"
        return pair(P_border_spacing_x, P_border_spacing_y, v, 0);
    case P_border_spacing_y: return single && lengthProp(prop, c, 0);
    case P_caption_side: {
        static const KeywordMap kMap[] = {{"top", 0}, {"bottom", 1}};
        return keywordProp(prop, v, kMap);
    }
    case P_empty_cells: {
        static const KeywordMap kMap[] = {{"show", 0}, {"hide", 1}};
        return keywordProp(prop, v, kMap);
    }
    case P_direction: {
        static const KeywordMap kMap[] = {{"ltr", 0}, {"rtl", 1}};
        return keywordProp(prop, v, kMap);
    }
    case P_pointer_events:
        if (!single || c.type() != CssToken::Ident) return false;
        keyword(prop, c.ident("none") ? 1 : 0);
        return true;
    case P_user_select:
        if (!single || c.type() != CssToken::Ident) return false;
        keyword(prop, c.ident("none") ? 1 : 0);
        return true;
    case P_tab_size: {
        double n;
        if (!single || !numberValue(c, &n) || n < 0) return false;
        number(prop, n);
        return true;
    }
    case P_text_shadow: return shadows(prop, v, false);
    case P_box_shadow: return shadows(prop, v, true);
    case P_display: {
        static const KeywordMap kMap[] = {
            {"none", int(Display::None)}, {"block", int(Display::Block)}, {"inline", int(Display::Inline)},
            {"inline-block", int(Display::InlineBlock)}, {"list-item", int(Display::ListItem)},
            {"flex", int(Display::Flex)}, {"inline-flex", int(Display::InlineFlex)},
            {"grid", int(Display::Grid)}, {"inline-grid", int(Display::InlineGrid)},
            {"table", int(Display::Table)}, {"inline-table", int(Display::InlineTable)},
            {"table-row-group", int(Display::TableRowGroup)},
            {"table-header-group", int(Display::TableHeaderGroup)},
            {"table-footer-group", int(Display::TableFooterGroup)}, {"table-row", int(Display::TableRow)},
            {"table-cell", int(Display::TableCell)}, {"table-column", int(Display::TableColumn)},
            {"table-column-group", int(Display::TableColumnGroup)},
            {"table-caption", int(Display::TableCaption)}, {"contents", int(Display::Contents)},
            {"flow-root", int(Display::FlowRoot)}, {"-webkit-box", int(Display::Flex)},
            {"-webkit-flex", int(Display::Flex)}, {"-ms-flexbox", int(Display::Flex)},
            {"-webkit-inline-box", int(Display::InlineFlex)}, {"-webkit-inline-flex", int(Display::InlineFlex)},
            {"run-in", int(Display::Block)}, {"ruby", int(Display::Inline)}, {"ruby-text", int(Display::Inline)},
            {"flow", int(Display::Block)},
        };
        if (single) return keywordProp(prop, v, kMap);
        // two-keyword syntax: "block flex", "inline flow-root", "inline grid", ...
        if (v.size() != 2) return false;
        bool isInline = c.ident("inline"), isBlock = c.ident("block");
        if (!isInline && !isBlock) return false;
        const Comp& inner = v[1];
        if (inner.ident("flow")) keyword(prop, int(isInline ? Display::Inline : Display::Block));
        else if (inner.ident("flow-root")) keyword(prop, int(isInline ? Display::InlineBlock : Display::FlowRoot));
        else if (inner.ident("flex")) keyword(prop, int(isInline ? Display::InlineFlex : Display::Flex));
        else if (inner.ident("grid")) keyword(prop, int(isInline ? Display::InlineGrid : Display::Grid));
        else if (inner.ident("table")) keyword(prop, int(isInline ? Display::InlineTable : Display::Table));
        else return false;
        return true;
    }
    case P_position: {
        static const KeywordMap kMap[] = {
            {"static", 0}, {"relative", 1}, {"absolute", 2}, {"fixed", 3}, {"sticky", 4}, {"-webkit-sticky", 4},
        };
        return keywordProp(prop, v, kMap);
    }
    case P_float_: {
        static const KeywordMap kMap[] = {
            {"none", 0}, {"left", 1}, {"right", 2}, {"inline-start", 1}, {"inline-end", 2},
        };
        return keywordProp(prop, v, kMap);
    }
    case P_clear: {
        static const KeywordMap kMap[] = {
            {"none", 0}, {"left", 1}, {"right", 2}, {"both", 3}, {"inline-start", 1}, {"inline-end", 2},
        };
        return keywordProp(prop, v, kMap);
    }
    case P_overflow_x: case P_overflow_y: {
        static const KeywordMap kMap[] = {
            {"visible", 0}, {"hidden", 1}, {"scroll", 2}, {"auto", 3}, {"clip", 4}, {"overlay", 3},
        };
        return keywordProp(prop, v, kMap);
    }
    case P_box_sizing: {
        static const KeywordMap kMap[] = {{"content-box", 0}, {"border-box", 1}};
        return keywordProp(prop, v, kMap);
    }
    case P_vertical_align: {
        static const KeywordMap kMap[] = {
            {"baseline", int(VAlign::Baseline)}, {"sub", int(VAlign::Sub)}, {"super", int(VAlign::Super)},
            {"top", int(VAlign::Top)}, {"text-top", int(VAlign::TextTop)}, {"middle", int(VAlign::Middle)},
            {"bottom", int(VAlign::Bottom)}, {"text-bottom", int(VAlign::TextBottom)},
            {"-webkit-baseline-middle", int(VAlign::Middle)},
        };
        if (single && lookup(c, kMap, std::size(kMap), &kw)) {
            keyword(prop, kw);
            return true;
        }
        return single && lengthProp(prop, c, LF_PERCENT | LF_NEGATIVE);
    }
    case P_table_layout: {
        static const KeywordMap kMap[] = {{"auto", 0}, {"fixed", 1}};
        return keywordProp(prop, v, kMap);
    }
    case P_text_overflow:
        if (!single) return false;
        keyword(prop, c.ident("ellipsis") || c.type() == CssToken::String ? 1 : 0);
        return c.type() == CssToken::Ident || c.type() == CssToken::String;
    case P_isolation: {
        static const KeywordMap kMap[] = {{"auto", 0}, {"isolate", 1}};
        return keywordProp(prop, v, kMap);
    }
    case P_appearance:
        if (!single || c.type() != CssToken::Ident) return false;
        keyword(prop, c.ident("none") ? 1 : 0);
        return true;
    case P_z_index:
        if (!single) return false;
        if (c.ident("auto")) keyword(prop, 0);
        else if (c.type() == CssToken::Number && c.tok().isInteger)
            number(prop, std::max(-2e9, std::min(2e9, c.tok().number)));
        else return false;
        return true;
    case P_width: case P_height:
        return single && lengthProp(prop, c, LF_AUTO | LF_PERCENT | LF_CONTENT);
    case P_min_width: case P_min_height:
        return single && lengthProp(prop, c, LF_AUTO | LF_PERCENT | LF_CONTENT);
    case P_max_width: case P_max_height:
        return single && lengthProp(prop, c, LF_NONE | LF_PERCENT | LF_CONTENT);
    case P_top: case P_right: case P_bottom: case P_left:
        return single && lengthProp(prop, c, LF_AUTO | LF_PERCENT | LF_NEGATIVE);
    case P_margin_top: case P_margin_right: case P_margin_bottom: case P_margin_left:
        return single && lengthProp(prop, c, LF_AUTO | LF_PERCENT | LF_NEGATIVE);
    case P_padding_top: case P_padding_right: case P_padding_bottom: case P_padding_left:
        return single && lengthProp(prop, c, LF_PERCENT);
    case P_border_top_width: case P_border_right_width: case P_border_bottom_width:
    case P_border_left_width: case P_outline_width:
        return single && borderWidthDecl(prop, c);
    case P_border_top_style: case P_border_right_style: case P_border_bottom_style:
    case P_border_left_style: case P_outline_style:
        if (!single) return false;
        if (prop == P_outline_style && c.ident("auto")) keyword(prop, 2);
        else if (borderStyleKeyword(c, &kw)) keyword(prop, kw);
        else return false;
        return true;
    case P_border_top_left_radius: case P_border_top_right_radius:
    case P_border_bottom_right_radius: case P_border_bottom_left_radius:
        // Elliptical corners use the horizontal radius for both axes.
        return v.size() <= 2 && lengthProp(prop, c, LF_PERCENT);
    case P_background_image: case P_background_position: case P_background_size:
    case P_background_repeat: case P_background_origin: case P_background_clip:
    case P_background_attachment: {
        Background bg;
        for (const auto& layer : splitCommas(v)) {
            if (layer.empty()) return false;
            if (prop == P_background_image) {
                BgImage img;
                if (layer.size() != 1 || !image(layer[0], &img)) return false;
                bg.images.push_back(img);
            } else if (prop == P_background_position) {
                BgLayer pos;
                if (!position(layer, &pos)) return false;
                bg.positions.push_back(pos);
            } else if (prop == P_background_size) {
                BgSize s;
                if (!bgSize(layer, &s)) return false;
                bg.sizes.push_back(s);
            } else if (prop == P_background_repeat) {
                std::pair<BgRepeat, BgRepeat> r;
                if (!repeatValue(layer, &r)) return false;
                bg.repeats.push_back(r);
            } else if (prop == P_background_attachment) {
                if (layer.size() != 1 || layer[0].type() != CssToken::Ident) return false;
                bg.fixed.push_back(layer[0].ident("fixed"));
            } else {
                BgBox b;
                if (layer.size() != 1 || !boxKeyword(layer[0], &b)) return false;
                (prop == P_background_origin ? bg.origins : bg.clips).push_back(b);
            }
            if (bg.images.size() + bg.positions.size() + bg.sizes.size() > 32) return false;
        }
        reference(prop, std::move(bg));
        return true;
    }
    case P_opacity: {
        double n;
        if (!single) return false;
        if (c.type() == CssToken::Percentage) n = c.tok().number / 100;
        else if (!numberValue(c, &n)) return false;
        number(prop, std::max(0.0, std::min(1.0, n)));
        return true;
    }
    case P_outline_offset: return single && lengthProp(prop, c, LF_NEGATIVE);
    case P_text_decoration_line: {
        int bits = 0;
        for (const Comp& k : v) {
            if (k.ident("none")) continue;
            if (k.ident("underline")) bits |= TD_UNDERLINE;
            else if (k.ident("overline")) bits |= TD_OVERLINE;
            else if (k.ident("line-through")) bits |= TD_LINE_THROUGH;
            else if (!k.ident("blink")) return false;
        }
        keyword(prop, bits);
        return true;
    }
    case P_text_decoration_style: {
        static const KeywordMap kMap[] = {{"solid", 0}, {"double", 1}, {"dotted", 2}, {"dashed", 3}, {"wavy", 4}};
        return keywordProp(prop, v, kMap);
    }
    case P_transform: return transformList(v);
    case P_transform_origin_x: case P_object_position_x: {
        // "transform-origin: x y [z]" and "object-position: x y"
        BgLayer pos;
        std::vector<Comp> xy(v.begin(), v.begin() + long(std::min<size_t>(v.size(), prop == P_transform_origin_x ? 2 : 4)));
        if (!position(xy, &pos) || pos.fromRight || pos.fromBottom) return false;
        if (deferred) return true;
        PropId yProp = prop == P_transform_origin_x ? P_transform_origin_y : P_object_position_y;
        Declaration dx = make(prop, Declaration::Reference), dy = make(yProp, Declaration::Reference);
        dx.ref = std::make_shared<Ref<Length>>(pos.x);
        dy.ref = std::make_shared<Ref<Length>>(pos.y);
        out->push_back(std::move(dx));
        out->push_back(std::move(dy));
        return true;
    }
    case P_content: return contentValue(v);
    case P_counter_reset: return counters(prop, v, 0);
    case P_counter_increment: return counters(prop, v, 1);
    case P_counter_set: return counters(prop, v, 0);
    case P_flex_direction: {
        static const KeywordMap kMap[] = {{"row", 0}, {"row-reverse", 1}, {"column", 2}, {"column-reverse", 3}};
        return keywordProp(prop, v, kMap);
    }
    case P_flex_wrap: {
        static const KeywordMap kMap[] = {{"nowrap", 0}, {"wrap", 1}, {"wrap-reverse", 2}};
        return keywordProp(prop, v, kMap);
    }
    case P_flex_grow: case P_flex_shrink: {
        double n;
        if (!single || !numberValue(c, &n) || n < 0) return false;
        number(prop, n);
        return true;
    }
    case P_flex_basis:
        if (single && c.ident("content")) { lengthKind(prop, Length::Auto); return true; }
        return single && lengthProp(prop, c, LF_AUTO | LF_PERCENT | LF_CONTENT);
    case P_justify_content: case P_align_items: case P_align_self: case P_align_content:
    case P_justify_items: case P_justify_self:
        if (!alignKeyword(v, &kw, false)) return false;
        keyword(prop, kw);
        return true;
    case P_order:
        if (!single || c.type() != CssToken::Number || !c.tok().isInteger) return false;
        number(prop, std::max(-1e6, std::min(1e6, c.tok().number)));
        return true;
    case P_row_gap: case P_column_gap:
        return single && lengthProp(prop, c, LF_PERCENT | LF_NORMAL);
    case P_grid_template_columns: case P_grid_template_rows: return gridTemplate(prop, v);
    case P_grid_template_areas: return gridAreas(v);
    case P_grid_auto_columns: case P_grid_auto_rows: {
        std::vector<GridTrack> tracks;
        for (const Comp& k : v) {
            GridTrack tr;
            if (!trackSize(k, &tr) || tracks.size() > 100) return false;
            tracks.push_back(tr);
        }
        reference(prop, std::move(tracks));
        return true;
    }
    case P_grid_auto_flow: {
        int bits = 0;
        for (const Comp& k : v) {
            if (k.ident("column")) bits |= 1;
            else if (k.ident("dense")) bits |= 2;
            else if (!k.ident("row")) return false;
        }
        keyword(prop, bits);
        return true;
    }
    case P_grid_column_start: case P_grid_column_end: case P_grid_row_start: case P_grid_row_end: {
        GridLine line;
        if (!gridLine(v, &line)) return false;
        reference(prop, line);
        return true;
    }
    case P_aspect_ratio: {
        // auto || ratio
        double ratio = 0;
        size_t i = 0;
        if (v[0].ident("auto")) i = 1;
        if (i < v.size()) {
            double a, b = 1;
            if (!numberValue(v[i], &a) || a < 0) return false;
            if (i + 2 < v.size() && v[i + 1].delim('/')) {
                if (!numberValue(v[i + 2], &b) || b < 0) return false;
            }
            ratio = b > 0 ? a / b : 0;
        }
        number(prop, ratio);
        return true;
    }
    case P_object_fit: {
        static const KeywordMap kMap[] = {{"fill", 0}, {"contain", 1}, {"cover", 2}, {"none", 3}, {"scale-down", 4}};
        return keywordProp(prop, v, kMap);
    }
    case P_transform_origin_y: case P_object_position_y: return false;     // set through the pair
    default:
        return parseShorthand(prop, v);
    }
}

bool ValueParser::parseShorthand(PropId prop, const std::vector<Comp>& v) {
    const Comp& c = v[0];
    switch (prop) {
    case P_margin: return sides(kMarginIds, v, LF_AUTO | LF_PERCENT | LF_NEGATIVE);
    case P_padding: return sides(kPaddingIds, v, LF_PERCENT);
    case P_inset: return sides(kInsetIds, v, LF_AUTO | LF_PERCENT | LF_NEGATIVE);
    case P_margin_inline: return pair(P_margin_left, P_margin_right, v, LF_AUTO | LF_PERCENT | LF_NEGATIVE);
    case P_margin_block: return pair(P_margin_top, P_margin_bottom, v, LF_AUTO | LF_PERCENT | LF_NEGATIVE);
    case P_padding_inline: return pair(P_padding_left, P_padding_right, v, LF_PERCENT);
    case P_padding_block: return pair(P_padding_top, P_padding_bottom, v, LF_PERCENT);
    case P_inset_inline: return pair(P_left, P_right, v, LF_AUTO | LF_PERCENT | LF_NEGATIVE);
    case P_inset_block: return pair(P_top, P_bottom, v, LF_AUTO | LF_PERCENT | LF_NEGATIVE);
    case P_border: return borderShorthand(v, kBorderWidthIds, kBorderStyleIds, kBorderColorIds, 4);
    case P_border_top: return borderShorthand(v, kBorderWidthIds, kBorderStyleIds, kBorderColorIds, 1);
    case P_border_right: return borderShorthand(v, kBorderWidthIds + 1, kBorderStyleIds + 1, kBorderColorIds + 1, 1);
    case P_border_bottom: return borderShorthand(v, kBorderWidthIds + 2, kBorderStyleIds + 2, kBorderColorIds + 2, 1);
    case P_border_left: return borderShorthand(v, kBorderWidthIds + 3, kBorderStyleIds + 3, kBorderColorIds + 3, 1);
    case P_border_inline: {
        const PropId w[2] = {P_border_left_width, P_border_right_width};
        const PropId s[2] = {P_border_left_style, P_border_right_style};
        const PropId k[2] = {P_border_left_color, P_border_right_color};
        return borderShorthand(v, w, s, k, 2);
    }
    case P_border_block: {
        const PropId w[2] = {P_border_top_width, P_border_bottom_width};
        const PropId s[2] = {P_border_top_style, P_border_bottom_style};
        const PropId k[2] = {P_border_top_color, P_border_bottom_color};
        return borderShorthand(v, w, s, k, 2);
    }
    case P_outline: {
        const PropId w = P_outline_width, s = P_outline_style, k = P_outline_color;
        return borderShorthand(v, &w, &s, &k, 1);
    }
    case P_border_width: {
        if (v.size() > 4) return false;
        static const int kIndex[4][4] = {{0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
        for (int side = 0; side < 4; side++)
            if (!borderWidthDecl(kBorderWidthIds[side], v[size_t(kIndex[v.size() - 1][side])])) return false;
        return true;
    }
    case P_border_style: case P_border_color: {
        if (v.size() > 4) return false;
        static const int kIndex[4][4] = {{0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
        for (int side = 0; side < 4; side++) {
            const Comp& k = v[size_t(kIndex[v.size() - 1][side])];
            if (prop == P_border_style) {
                int style;
                if (!borderStyleKeyword(k, &style)) return false;
                keyword(kBorderStyleIds[side], style);
            } else {
                Color col;
                if (!colorValue(k, &col)) return false;
                color(kBorderColorIds[side], col);
            }
        }
        return true;
    }
    case P_border_radius: {
        // horizontal radii [/ vertical radii]; the vertical ones are ignored
        std::vector<Comp> h;
        for (const Comp& k : v) {
            if (k.delim('/')) break;
            h.push_back(k);
        }
        return sides(kRadiusIds, h, LF_PERCENT);
    }
    case P_background: return backgroundShorthand(v);
    case P_background_position_x: case P_background_position_y: {
        // Approximated through background-position with the other axis at 0.
        Background bg;
        BgLayer pos;
        std::vector<Comp> one{c};
        if (v.size() != 1 || !position(one, &pos)) return false;
        if (prop == P_background_position_y) {
            if (c.ident("top") || c.ident("bottom") || c.ident("center")) pos.x = Length::percent(0);
            else {
                pos.y = pos.x;
                pos.x = Length::percent(0);
            }
        } else {
            pos.y = Length::percent(0);
        }
        bg.positions.push_back(pos);
        reference(P_background_position, std::move(bg));
        return true;
    }
    case P_font: return fontShorthand(v);
    case P_list_style: {
        int type = -1, pos = -1;
        std::string url;
        bool haveImage = false, none = false;
        for (const Comp& k : v) {
            int value;
            if (k.ident("none")) none = true;
            else if (k.ident("inside")) pos = 1;
            else if (k.ident("outside")) pos = 0;
            else if (listTypeKeyword(k, &value)) type = value;
            else if (urlValue(k, &url)) haveImage = true;
            else if (k.type() == CssToken::String) type = int(ListType::None);
            else if (k.type() == CssToken::Ident) type = int(ListType::Decimal);
            else return false;
        }
        keyword(P_list_style_type, type >= 0 ? type : none ? int(ListType::None) : int(ListType::Disc));
        keyword(P_list_style_position, pos > 0 ? 1 : 0);
        if (haveImage) reference(P_list_style_image, url);
        else keyword(P_list_style_image, 0);
        return true;
    }
    case P_overflow: {
        if (v.size() > 2) return false;
        std::vector<Comp> x{v[0]}, y{v[v.size() - 1]};
        return parse(P_overflow_x, x) && parse(P_overflow_y, y);
    }
    case P_text_decoration: {
        int bits = 0, style = 0;
        Color col{0, true};
        for (const Comp& k : v) {
            static const KeywordMap kStyles[] = {{"solid", 0}, {"double", 1}, {"dotted", 2}, {"dashed", 3}, {"wavy", 4}};
            Declaration tmp;
            if (k.ident("none")) continue;
            if (k.ident("underline")) bits |= TD_UNDERLINE;
            else if (k.ident("overline")) bits |= TD_OVERLINE;
            else if (k.ident("line-through")) bits |= TD_LINE_THROUGH;
            else if (k.ident("blink") || k.ident("auto") || k.ident("from-font")) continue;
            else if (lookup(k, kStyles, std::size(kStyles), &style)) continue;
            else if (colorValue(k, &col)) continue;
            else if (lengthDecl(k, LF_PERCENT, &tmp)) continue;     // thickness
            else return false;
        }
        keyword(P_text_decoration_line, bits);
        keyword(P_text_decoration_style, style);
        color(P_text_decoration_color, col);
        return true;
    }
    case P_flex: {
        double grow = 0, shrink = 1;
        Declaration basis = make(P_flex_basis, Declaration::Len);
        basis.lengthKind = Length::Auto;
        if (v.size() == 1 && c.ident("none")) {
            shrink = 0;
        } else if (v.size() == 1 && c.ident("auto")) {
            grow = 1;
        } else if (v.size() == 1 && c.ident("initial")) {
        } else {
            int numbers = 0;
            bool haveBasis = false;
            grow = 1;       // omitted grow defaults to 1 in the shorthand
            basis.lengthKind = Length::Px;
            basis.number = 0;
            basis.unit = Unit::Percent;
            bool sawGrow = false;
            for (const Comp& k : v) {
                double n;
                if (numbers < 2 && k.type() == CssToken::Number && numberValue(k, &n) && n >= 0 &&
                    !(numbers == 2)) {
                    // A bare 0 after two numbers is the basis.
                    if (numbers == 0) { grow = n; sawGrow = true; }
                    else shrink = n;
                    numbers++;
                } else if (!haveBasis) {
                    Declaration b = make(P_flex_basis, Declaration::Len);
                    if (k.ident("content")) b.lengthKind = Length::Auto;
                    else if (!lengthDecl(k, LF_AUTO | LF_PERCENT | LF_CONTENT | LF_NUMBER, &b)) return false;
                    basis = b;
                    haveBasis = true;
                } else {
                    return false;
                }
            }
            (void)sawGrow;
            if (v.size() > 3) return false;
        }
        number(P_flex_grow, grow);
        number(P_flex_shrink, shrink);
        out->push_back(std::move(basis));
        return true;
    }
    case P_flex_flow: {
        bool haveDir = false, haveWrap = false;
        for (const Comp& k : v) {
            std::vector<Comp> one{k};
            size_t before = out->size();
            if (!haveDir && parse(P_flex_direction, one)) haveDir = true;
            else if (!haveWrap && (out->resize(before), parse(P_flex_wrap, one))) haveWrap = true;
            else return false;
        }
        if (!haveDir) keyword(P_flex_direction, 0);
        if (!haveWrap) keyword(P_flex_wrap, 0);
        return true;
    }
    case P_gap: return pair(P_row_gap, P_column_gap, v, LF_PERCENT | LF_NORMAL);
    case P_grid_column: return gridPlacement(P_grid_column_start, P_grid_column_end, v);
    case P_grid_row: return gridPlacement(P_grid_row_start, P_grid_row_end, v);
    case P_grid_area: {
        // row-start / column-start / row-end / column-end
        std::vector<std::vector<Comp>> parts(1);
        for (const Comp& k : v) {
            if (k.delim('/')) parts.emplace_back();
            else parts.back().push_back(k);
        }
        if (parts.size() > 4) return false;
        GridLine lines[4];
        for (size_t i = 0; i < parts.size(); i++)
            if (!gridLine(parts[i], &lines[i])) return false;
        auto fallback = [&](size_t i, size_t from) {
            if (parts.size() <= i && lines[from].kind == GridLine::Name) lines[i] = lines[from];
        };
        fallback(1, 0);
        fallback(2, 0);
        fallback(3, 1);
        reference(P_grid_row_start, lines[0]);
        reference(P_grid_column_start, lines[1]);
        reference(P_grid_row_end, lines[2]);
        reference(P_grid_column_end, lines[3]);
        return true;
    }
    case P_grid_template: {
        // none | rows / columns | [names]? "areas" size? ... [/ columns]
        if (v.size() == 1 && c.ident("none")) {
            reference(P_grid_template_rows, GridTemplate());
            reference(P_grid_template_columns, GridTemplate());
            reference(P_grid_template_areas, std::vector<std::vector<std::string>>());
            return true;
        }
        std::vector<Comp> rows, cols, areaStrings, rowSizes;
        bool slash = false, hasStrings = false;
        for (const Comp& k : v) hasStrings = hasStrings || k.type() == CssToken::String;
        for (const Comp& k : v) {
            if (k.delim('/')) {
                if (slash) return false;
                slash = true;
            } else if (slash) {
                cols.push_back(k);
            } else if (k.type() == CssToken::String) {
                // a row without an explicit size is auto
                if (areaStrings.size() > rowSizes.size()) rowSizes.push_back(k);
                areaStrings.push_back(k);
            } else if (hasStrings && k.type() != CssToken::LBracket) {
                rowSizes.push_back(k);
            } else if (!hasStrings) {
                rows.push_back(k);
            }
        }
        if (hasStrings) {
            GridTemplate tpl;
            size_t sizeIndex = 0;
            for (size_t i = 0; i < areaStrings.size(); i++) {
                GridTrack tr;
                if (sizeIndex < rowSizes.size() && rowSizes[sizeIndex].type() != CssToken::String) {
                    if (!trackSize(rowSizes[sizeIndex], &tr)) return false;
                }
                sizeIndex++;
                tpl.tracks.push_back(tr);
            }
            if (!gridAreas(areaStrings)) return false;
            reference(P_grid_template_rows, std::move(tpl));
        } else {
            if (!slash || rows.empty()) return false;
            if (!gridTemplate(P_grid_template_rows, rows)) return false;
            reference(P_grid_template_areas, std::vector<std::vector<std::string>>());
        }
        if (cols.empty()) reference(P_grid_template_columns, GridTemplate());
        else if (!gridTemplate(P_grid_template_columns, cols)) return false;
        return true;
    }
    case P_place_items: case P_place_content: case P_place_self: {
        PropId a = prop == P_place_items ? P_align_items : prop == P_place_content ? P_align_content : P_align_self;
        PropId j = prop == P_place_items ? P_justify_items : prop == P_place_content ? P_justify_content : P_justify_self;
        if (v.size() > 2) return false;
        int first, second;
        std::vector<Comp> one{v[0]}, two{v[v.size() - 1]};
        if (!alignKeyword(one, &first, false) || !alignKeyword(two, &second, false)) return false;
        keyword(a, first);
        keyword(j, second);
        return true;
    }
    case P_white_space_collapse: {
        static const KeywordMap kMap[] = {
            {"collapse", 0}, {"preserve", 3}, {"preserve-breaks", 4}, {"break-spaces", 5},
        };
        int value;
        if (v.size() != 1 || !lookup(c, kMap, std::size(kMap), &value)) return false;
        keyword(P_white_space, value);
        return true;
    }
    case P_text_wrap:
        if (v.size() != 1 || c.type() != CssToken::Ident) return false;
        if (c.ident("nowrap")) keyword(P_white_space, 1);
        else if (c.ident("wrap")) keyword(P_white_space, 0);
        return true;        // balance, pretty, stable: accepted without effect
    case P_ignored:
        return true;
    default:
        return false;
    }
}

const PropId* shorthandLonghands(PropId prop, size_t* count) {
#define LIST(...) { static const PropId k[] = {__VA_ARGS__}; *count = std::size(k); return k; }
    switch (prop) {
    case P_margin: LIST(P_margin_top, P_margin_right, P_margin_bottom, P_margin_left)
    case P_padding: LIST(P_padding_top, P_padding_right, P_padding_bottom, P_padding_left)
    case P_inset: LIST(P_top, P_right, P_bottom, P_left)
    case P_margin_inline: LIST(P_margin_left, P_margin_right)
    case P_margin_block: LIST(P_margin_top, P_margin_bottom)
    case P_padding_inline: LIST(P_padding_left, P_padding_right)
    case P_padding_block: LIST(P_padding_top, P_padding_bottom)
    case P_inset_inline: LIST(P_left, P_right)
    case P_inset_block: LIST(P_top, P_bottom)
    case P_border: LIST(P_border_top_width, P_border_right_width, P_border_bottom_width, P_border_left_width,
                        P_border_top_style, P_border_right_style, P_border_bottom_style, P_border_left_style,
                        P_border_top_color, P_border_right_color, P_border_bottom_color, P_border_left_color)
    case P_border_top: LIST(P_border_top_width, P_border_top_style, P_border_top_color)
    case P_border_right: LIST(P_border_right_width, P_border_right_style, P_border_right_color)
    case P_border_bottom: LIST(P_border_bottom_width, P_border_bottom_style, P_border_bottom_color)
    case P_border_left: LIST(P_border_left_width, P_border_left_style, P_border_left_color)
    case P_border_inline: LIST(P_border_left_width, P_border_left_style, P_border_left_color,
                               P_border_right_width, P_border_right_style, P_border_right_color)
    case P_border_block: LIST(P_border_top_width, P_border_top_style, P_border_top_color,
                              P_border_bottom_width, P_border_bottom_style, P_border_bottom_color)
    case P_border_width: LIST(P_border_top_width, P_border_right_width, P_border_bottom_width, P_border_left_width)
    case P_border_style: LIST(P_border_top_style, P_border_right_style, P_border_bottom_style, P_border_left_style)
    case P_border_color: LIST(P_border_top_color, P_border_right_color, P_border_bottom_color, P_border_left_color)
    case P_border_radius: LIST(P_border_top_left_radius, P_border_top_right_radius,
                               P_border_bottom_right_radius, P_border_bottom_left_radius)
    case P_background: LIST(P_background_color, P_background_image, P_background_position, P_background_size,
                            P_background_repeat, P_background_origin, P_background_clip, P_background_attachment)
    case P_background_position_x: case P_background_position_y: LIST(P_background_position)
    case P_font: LIST(P_font_style, P_font_variant_caps, P_font_weight, P_font_size, P_line_height, P_font_family)
    case P_list_style: LIST(P_list_style_type, P_list_style_position, P_list_style_image)
    case P_outline: LIST(P_outline_width, P_outline_style, P_outline_color)
    case P_overflow: LIST(P_overflow_x, P_overflow_y)
    case P_text_decoration: LIST(P_text_decoration_line, P_text_decoration_style, P_text_decoration_color)
    case P_flex: LIST(P_flex_grow, P_flex_shrink, P_flex_basis)
    case P_flex_flow: LIST(P_flex_direction, P_flex_wrap)
    case P_gap: LIST(P_row_gap, P_column_gap)
    case P_grid_column: LIST(P_grid_column_start, P_grid_column_end)
    case P_grid_row: LIST(P_grid_row_start, P_grid_row_end)
    case P_grid_area: LIST(P_grid_row_start, P_grid_column_start, P_grid_row_end, P_grid_column_end)
    case P_grid_template: LIST(P_grid_template_rows, P_grid_template_columns, P_grid_template_areas)
    case P_place_items: LIST(P_align_items, P_justify_items)
    case P_place_content: LIST(P_align_content, P_justify_content)
    case P_place_self: LIST(P_align_self, P_justify_self)
    case P_white_space_collapse: case P_text_wrap: LIST(P_white_space)
    case P_border_spacing_x: LIST(P_border_spacing_x, P_border_spacing_y)
    case P_transform_origin_x: LIST(P_transform_origin_x, P_transform_origin_y)
    case P_object_position_x: LIST(P_object_position_x, P_object_position_y)
    default:
        *count = 0;
        return nullptr;
    }
#undef LIST
}

}  // namespace

bool parsePropertyValue(PropId prop, const CssToken* begin, const CssToken* end, const ParseContext& ctx,
                        bool important, std::vector<Declaration>* out) {
    std::vector<Comp> comps = splitComponents(begin, end);
    if (comps.empty() || comps.size() > 4096) return false;
    // CSS-wide keywords
    if (comps.size() == 1 && comps[0].type() == CssToken::Ident) {
        Declaration::Kind kind = Declaration::Keyword;
        if (comps[0].ident("inherit")) kind = Declaration::Inherit;
        else if (comps[0].ident("initial")) kind = Declaration::Initial;
        else if (comps[0].ident("unset") || comps[0].ident("revert") || comps[0].ident("revert-layer"))
            kind = Declaration::Unset;
        if (kind != Declaration::Keyword) {
            ValueParser p{ctx, important, out};
            if (prop == P_ignored) return true;
            if (prop == P_all) {
                for (int i = 0; i < P_LONGHAND_COUNT; i++)
                    if (i != P_direction) p.wide(PropId(i), kind);
                return true;
            }
            size_t n;
            const PropId* list = shorthandLonghands(prop, &n);
            if (list)
                for (size_t i = 0; i < n; i++) p.wide(list[i], kind);
            else if (prop < P_LONGHAND_COUNT) p.wide(prop, kind);
            else return false;
            return true;
        }
    }
    if (prop == P_all) return false;
    size_t before = out->size();
    ValueParser p{ctx, important, out};
    if (!p.parse(prop, comps)) {
        out->resize(before);
        return false;
    }
    if (p.deferred) {
        // Parse again for each element (see ParseContext::resolver).
        out->resize(before);
        Declaration d;
        d.prop = prop;
        d.kind = Declaration::Variable;
        d.important = important;
        auto list = std::make_shared<TokenList>(std::vector<CssToken>(begin, end));
        list->baseUrl = ctx.baseUrl;
        d.ref = list;
        out->push_back(std::move(d));
    }
    return true;
}

std::vector<BgLayer> Background::layers() const {
    std::vector<BgLayer> out;
    for (size_t i = 0; i < images.size(); i++) {
        BgLayer l;
        l.image = images[i];
        if (!positions.empty()) {
            const BgLayer& p = positions[i % positions.size()];
            l.x = p.x, l.y = p.y, l.fromRight = p.fromRight, l.fromBottom = p.fromBottom;
        }
        if (!sizes.empty()) l.size = sizes[i % sizes.size()];
        if (!repeats.empty()) {
            l.repeatX = repeats[i % repeats.size()].first;
            l.repeatY = repeats[i % repeats.size()].second;
        }
        if (!origins.empty()) l.origin = origins[i % origins.size()];
        if (!clips.empty()) l.clip = clips[i % clips.size()];
        if (!fixed.empty()) l.fixed = fixed[i % fixed.size()];
        out.push_back(std::move(l));
    }
    return out;
}

}  // namespace web
