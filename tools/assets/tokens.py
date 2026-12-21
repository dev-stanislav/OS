#!/usr/bin/env python3
"""The Luma colour tokens: one source, three outputs, checked for contrast.

    tokens.py           write the outputs
    tokens.py --check   verify contrast and that the outputs are up to date

Outputs: assets/mockups/tokens.css (HTML references), assets/tokens/luma_tokens.hpp
(constants for C++) and the tables in docs/DESIGN.md between the markers.
Colours are #RRGGBB or #RRGGBB/alpha.
"""
import os
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
CSS, HPP = "assets/mockups/tokens.css", "assets/tokens/luma_tokens.hpp"
DOC, BEGIN, END = "docs/DESIGN.md", "<!-- tokens:begin %s -->", "<!-- tokens:end %s -->"

# role: (light, dark, use)
COLORS = {
    "window": ("#F4F3F0", "#262523", "window background, dialogs, settings pages"),
    "content": ("#FFFFFF", "#1C1B1A", "documents, lists, text areas"),
    "content-alt": ("#F8F7F5", "#222120", "every second row of a table"),
    "sidebar": ("#EAE8E3", "#2C2A28", "sidebar when transparency is off; see Materials"),
    "toolbar": ("#FBFAF8", "#32302D", "title bar and toolbar of the active window"),
    "toolbar-inactive": ("#F4F3F0", "#292826", "the same, inactive window"),
    "card": ("#FFFFFF", "#302E2B", "grouped settings, tiles"),
    "control": ("#FFFFFF", "#43403C", "buttons, pop-up buttons"),
    "control-hover": ("#F6F4F0", "#4D4A45", ""),
    "control-pressed": ("#E6E3DD", "#383532", ""),
    "segment": ("#FFFFFF", "#5C5852", "selected segment, active tab, on top of `track`"),
    "control-disabled": ("#F1EFEB", "#302E2B", ""),
    "control-border": ("#26231F/0.20", "#FFFFFF/0.10", "1 px inside buttons"),
    "field": ("#FFFFFF", "#1C1B1A", "text fields, unchecked boxes"),
    "field-border": ("#8F897E", "#837E75", "fields, check boxes, radios, switch (off)"),
    "track": ("#26231F/0.12", "#FFFFFF/0.14", "slider, progress, segmented background"),
    "hover": ("#26231F/0.06", "#FFFFFF/0.07", "toolbar buttons, rows under the pointer"),
    "pressed": ("#26231F/0.12", "#FFFFFF/0.04", "the same, pressed"),
    "separator": ("#26231F/0.12", "#FFFFFF/0.10", "1 px lines inside a surface"),
    "separator-strong": ("#26231F/0.20", "#000000/0.45", "between title bar, sidebar and content"),
    "text": ("#26231F", "#F2F0EC", "primary text and symbols"),
    "text-secondary": ("#5F5A52", "#B8B3A9", "labels, secondary columns, symbols"),
    "text-tertiary": ("#6E685F", "#A19B90", "placeholders, captions, shortcuts; not on `control`"),
    "text-disabled": ("#A8A298", "#69655E", "disabled; exempt from contrast rules"),
    "selection-inactive": ("#DCD9D3", "#45423E", "selection without keyboard focus; text stays `text`"),
    "danger": ("#BE2F2A", "#FF9387", "destructive text and symbols"),
    "danger-fill": ("#C2352F", "#C8423A", "destructive button, close button under the pointer"),
    "warning": ("#8A5300", "#F4B94F", "warning text and symbols"),
    "success": ("#2A6E36", "#7FCB8E", "success text and symbols"),
    "menu": ("#FBFAF8", "#33312E", "menus, popovers when transparency is off"),
    "tooltip": ("#35322D", "#4B4843", "tool tips"),
    "on-tooltip": ("#F7F5F1", "#F7F5F1", "text in tool tips"),
    "on-accent": ("#FFFFFF", "#FFFFFF", "text and symbols on any accent fill or danger-fill"),
    "lumen": ("#F5A524", "#FFB938", "the light: running mark, window buttons under the pointer; never text"),
    "on-lumen": ("#2F2208", "#2F2208", "symbols on lumen"),
    "wallpaper-text": ("#FFFFFF", "#FFFFFF", "desktop labels, login; always with the label shadow"),
}

# accent: light (fill, hover, pressed, text), dark (fill, hover, pressed, text)
ACCENTS = {
    "tide": (("#0B6E84", "#095F73", "#074F60", "#0B6A7F"), ("#1A7D93", "#2289A0", "#146779", "#6CC6D8")),
    "cobalt": (("#2C5DB0", "#254F97", "#1E417D", "#2A59AA"), ("#4272C4", "#4A7ED6", "#345DA3", "#94B8F2")),
    "iris": (("#5F4DA3", "#52428E", "#443676", "#5C4A9F"), ("#7561BC", "#806CC8", "#5F4E9C", "#B9ABEB")),
    "rose": (("#B4345A", "#9C2C4D", "#82243F", "#AE3056"), ("#C4486D", "#CC5479", "#A03857", "#F2A0B7")),
    "ember": (("#B84A18", "#A04014", "#873510", "#AE4414"), ("#BF5422", "#C75C2A", "#A24519", "#F5A47C")),
    "honey": (("#946000", "#815400", "#6D4700", "#8A5900"), ("#966405", "#9C6A0A", "#7D5203", "#F0BE58")),
    "moss": (("#3F7536", "#36652E", "#2D5526", "#3B7032"), ("#4A8040", "#508745", "#3C6A34", "#96CC88")),
    "graphite": (("#5B564E", "#4D4942", "#3F3B36", "#57524B"), ("#757067", "#7B756C", "#5D5952", "#C9C4BA")),
}
DEFAULT = "tide"

# material: blur sigma (as CSS blur()), saturation, tint light, tint dark
MATERIALS = {
    "menu-bar": (24, 1.4, "#FAF8F5/0.72", "#201F1D/0.62"),
    "dock": (24, 1.4, "#F6F3EE/0.55", "#2B2927/0.55"),
    "menu": (30, 1.5, "#FBFAF8/0.88", "#33312E/0.86"),
    "panel": (36, 1.5, "#F4F2EE/0.80", "#282624/0.78"),
    "sidebar": (36, 1.3, "#EAE8E3/0.86", "#2C2A28/0.86"),
}

# (foreground, background, minimum)
PAIRS = [(f, b, 4.5) for f in ("text", "text-secondary", "text-tertiary")
         for b in ("window", "content", "content-alt", "sidebar", "toolbar", "card", "control", "menu")
         if (f, b) != ("text-tertiary", "control")]
PAIRS += [("text", "control-pressed", 4.5), ("text", "segment", 4.5), ("text", "selection-inactive", 4.5), ("text-secondary", "selection-inactive", 4.5),
          ("danger", "window", 4.5), ("danger", "card", 4.5), ("danger", "menu", 4.5), ("warning", "window", 4.5),
          ("success", "window", 4.5), ("warning", "content", 4.5), ("success", "content", 4.5),
          ("on-accent", "danger-fill", 4.5), ("on-tooltip", "tooltip", 4.5), ("on-lumen", "lumen", 4.5),
          ("field-border", "window", 3), ("field-border", "content", 3), ("field-border", "card", 3)]


def parse(text):
    value, _, alpha = text.partition("/")
    return [int(value[i:i + 2], 16) for i in (1, 3, 5)], float(alpha or 1)


def luminance(rgb):
    v = [c / 255 for c in rgb]
    v = [c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4 for c in v]
    return 0.2126 * v[0] + 0.7152 * v[1] + 0.0722 * v[2]


def contrast(front, back):
    a, b = sorted((luminance(parse(front)[0]), luminance(parse(back)[0])), reverse=True)
    return (a + 0.05) / (b + 0.05)


def css(text):
    rgb, alpha = parse(text)
    return "rgba(%d,%d,%d,%g)" % (*rgb, alpha) if alpha < 1 else text


def argb(text):
    rgb, alpha = parse(text)
    return "0x%02X%02X%02X%02X" % (round(alpha * 255), *rgb)


def camel(name):
    return "".join(p.capitalize() for p in name.split("-"))


def make_css():
    out = ["/* Generated by tools/assets/tokens.py */"]
    for index, theme in enumerate(("light", "dark")):
        out.append(':root[data-theme="%s"] {' % theme)
        out += ["  --%s: %s;" % (n, css(v[index])) for n, v in COLORS.items()]
        for name, (blur, saturation, *tint) in MATERIALS.items():
            out.append("  --m-%s: %s;" % (name, css(tint[index])))
            out.append("  --f-%s: blur(%dpx) saturate(%s);" % (name, blur, saturation))
        out.append("}")
        for name, variants in ACCENTS.items():
            fill, hover, pressed, text = variants[index]
            out.append(':root[data-theme="%s"][data-accent="%s"], :root[data-theme="%s"] .accent-%s '
                       '{ --accent: %s; --accent-hover: %s; --accent-pressed: %s; --accent-text: %s; }'
                       % (theme, name, theme, name, fill, hover, pressed, text))
    return "\n".join(out) + "\n"


def make_hpp():
    out = ["// Generated by tools/assets/tokens.py from the design system (docs/DESIGN.md).",
           "// Colours are 0xAARRGGBB, not premultiplied, as in libgfx.", "#pragma once", "#include <stdint.h>", "",
           "namespace luma {", "", "struct Palette {"]
    fields = [camel(n) for n in COLORS]
    lower = [f[0].lower() + f[1:] for f in fields]
    out += ["    uint32_t %s;" % f for f in lower] + ["};", ""]
    for index, theme in enumerate(("Light", "Dark")):
        out.append("inline constexpr Palette k%s = {" % theme)
        out += ["    .%s = %s," % (f, argb(v[index])) for f, v in zip(lower, COLORS.values())] + ["};", ""]
    out += ["struct Accent {", "    const char *name;", "    uint32_t fill, hover, pressed, text;", "};",
            "// [accent][0 light, 1 dark]; the first one is the default.", "inline constexpr Accent kAccents[%d][2] = {" % len(ACCENTS)]
    for name, variants in ACCENTS.items():
        out.append("    {%s}," % ", ".join('{"%s", %s}' % (name, ", ".join(argb(c) for c in v)) for v in variants))
    out += ["};", "", "struct Material {", "    int sigma;            // Gaussian; gfx_blur() takes the double as its radius", "    float saturation;", "    uint32_t tint[2];     // light, dark", "};"]
    for name, (blur, saturation, light, dark) in MATERIALS.items():
        out.append("inline constexpr Material k%sMaterial = {%d, %sf, {%s, %s}};" % (camel(name), blur, saturation, argb(light), argb(dark)))
    return "\n".join(out + ["", "}  // namespace luma"]) + "\n"


def tables():
    colors = ["| Role | Light | Dark | Use |", "|---|---|---|---|"]
    for name, (light, dark, use) in COLORS.items():
        colors.append("| `%s` | `%s` | `%s` | %s |" % (name, light, dark, use))
    accents = ["| Accent | Light: fill / hover / pressed / text | on-accent, text on window, on content | Dark: fill / hover / pressed / text | on-accent, text on window, on content |",
               "|---|---|---|---|---|"]
    for name, variants in ACCENTS.items():
        cells = []
        for index, v in enumerate(variants):
            cells += [" ".join("`%s`" % c for c in v), "%.1f · %.1f · %.1f" % (
                contrast("#FFFFFF", v[0]), contrast(v[3], COLORS["window"][index]), contrast(v[3], COLORS["content"][index]))]
        accents.append("| %s | %s |" % ("**%s**" % name if name == DEFAULT else name, " | ".join(cells)))
    ratios = ["| Pair | Light | Dark | Needs |", "|---|---|---|---|"]
    for front, back, need in PAIRS:
        ratios.append("| `%s` on `%s` | %.1f | %.1f | %s |" % (
            front, back, contrast(COLORS[front][0], COLORS[back][0]), contrast(COLORS[front][1], COLORS[back][1]), need))
    materials = ["| Material | Blur sigma | Saturation | Tint light | Tint dark | Transparency off |", "|---|---|---|---|---|---|"]
    solid = {"menu-bar": "toolbar", "dock": "window", "menu": "menu", "panel": "window", "sidebar": "sidebar"}
    for name, (blur, saturation, light, dark) in MATERIALS.items():
        materials.append("| `%s` | %d px | %s | `%s` | `%s` | `%s` |" % (name, blur, saturation, light, dark, solid[name]))
    return {"colors": colors, "accents": accents, "contrast": ratios, "materials": materials}


def problems():
    bad = []
    for front, back, need in PAIRS:
        for index, theme in enumerate(("light", "dark")):
            ratio = contrast(COLORS[front][index], COLORS[back][index])
            if ratio < need:
                bad.append("%s: %s on %s is %.2f, needs %s" % (theme, front, back, ratio, need))
    for name, variants in ACCENTS.items():
        for index, (fill, hover, pressed, text) in enumerate(variants):
            theme = ("light", "dark")[index]
            for state in (fill, hover, pressed):
                if contrast("#FFFFFF", state) < 4.5 and state != hover or contrast("#FFFFFF", state) < 4:
                    bad.append("%s %s: white on %s is %.2f" % (theme, name, state, contrast("#FFFFFF", state)))
            for back in ("window", "content", "card", "sidebar"):
                if contrast(text, COLORS[back][index]) < 4.5:
                    bad.append("%s %s: text on %s is %.2f" % (theme, name, back, contrast(text, COLORS[back][index])))
            # The shape of a filled control against its surroundings.
            if contrast(fill, COLORS["window"][index]) < 3 or contrast(fill, COLORS["card"][index]) < 2.5:
                bad.append("%s %s: fill on window %.2f, card %.2f" % (theme, name, contrast(fill, COLORS["window"][index]), contrast(fill, COLORS["card"][index])))
    return bad


def main():
    bad = problems()
    for line in bad:
        print("contrast:", line)
    outputs = {CSS: make_css(), HPP: make_hpp()}
    path = os.path.join(ROOT, DOC)
    if os.path.exists(path):
        doc = open(path, encoding="utf-8").read()
        for name, rows in tables().items():
            begin, end = BEGIN % name, END % name
            if begin in doc:
                head, rest = doc.split(begin, 1)
                doc = head + begin + "\n" + "\n".join(rows) + "\n" + end + rest.split(end, 1)[1]
        outputs[DOC] = doc
    for name, text in outputs.items():
        path = os.path.join(ROOT, name)
        if "--check" in sys.argv:
            if not os.path.exists(path) or open(path, encoding="utf-8").read() != text:
                bad.append(name)
                print("out of date:", name)
        else:
            with open(path, "w", encoding="utf-8", newline="\n") as out:
                out.write(text)
    if not bad:
        print("tokens: %d colours, %d accents, %d checked pairs, all pass" % (len(COLORS), len(ACCENTS), len(PAIRS)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
