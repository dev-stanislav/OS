#!/usr/bin/env python3
"""Prepare the system fonts: subset, convert to TrueType outlines, strip.

Needs fontTools (pip install fonttools).  Asset preparation only: its results
are committed, the MiniOS build never runs this.

    fonts.py <directory with Inter-*.otf> <directory with JetBrainsMono-*.ttf>

What it does to the originals:
  * keeps the characters listed in RANGES;
  * converts Inter's cubic (CFF) outlines to quadratic ones, 0.4/1000 em error;
  * drops hinting and every layout feature except kerning;
  * maps 0-9 of Inter to its tabular figures, so numbers in tables, clocks and
    progress texts do not jitter.  (The originals: feature `tnum`.)
"""
import argparse
import os
import sys

from fontTools import subset
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont, newTable

OUT = os.path.join(os.path.dirname(__file__), "..", "..", "assets", "dist", "Fonts")

RANGES = [
    (0x20, 0x7E), (0xA0, 0xFF),             # Basic Latin, Latin-1
    (0x100, 0x17F),                         # Latin Extended-A
    (0x18F, 0x18F), (0x192, 0x192), (0x218, 0x21B), (0x259, 0x259),
    (0x2BB, 0x2BC), (0x2C6, 0x2C7), (0x2D8, 0x2DD), (0x300, 0x304), (0x306, 0x308),
    (0x391, 0x3A9), (0x3B1, 0x3C9),         # Greek letters (maths, units)
    (0x400, 0x45F), (0x490, 0x491),         # Cyrillic: ru, uk, be, bg, sr, mk
    (0x2010, 0x2015), (0x2018, 0x201E), (0x2020, 0x2022), (0x2026, 0x2026),
    (0x2009, 0x200A), (0x202F, 0x202F), (0x2030, 0x2030), (0x2032, 0x2033),
    (0x2039, 0x203A), (0x2044, 0x2044), (0x2070, 0x2070), (0x2074, 0x2079), (0x2080, 0x2089),
    (0x20A0, 0x20BF),                       # currency
    (0x2113, 0x2113), (0x2116, 0x2117), (0x2122, 0x2122), (0x2126, 0x2126),
    (0x2190, 0x2199), (0x21A9, 0x21AA), (0x21B5, 0x21B5), (0x21BA, 0x21BB),
    (0x21E5, 0x21E7), (0x2202, 0x2202), (0x2206, 0x2206), (0x220F, 0x220F),
    (0x2211, 0x2212), (0x2215, 0x2215), (0x2219, 0x221A), (0x221E, 0x221E),
    (0x222B, 0x222B), (0x2248, 0x2248), (0x2260, 0x2260), (0x2264, 0x2265),
    (0x2300, 0x2300), (0x2303, 0x2305), (0x2318, 0x2318), (0x2325, 0x2326), (0x232B, 0x232B),
    (0x23CE, 0x23CF), (0x238B, 0x238B),
    (0x25A0, 0x25A1), (0x25AA, 0x25AB), (0x25B2, 0x25B3), (0x25B6, 0x25B8), (0x25BA, 0x25BA),
    (0x25BC, 0x25BE), (0x25C0, 0x25C2), (0x25C6, 0x25C7), (0x25CA, 0x25CC), (0x25CF, 0x25CF),
    (0x2600, 0x2600), (0x2605, 0x2606), (0x2660, 0x2667), (0x2713, 0x2713), (0x2717, 0x2717),
    (0xFFFD, 0xFFFD),
]
MONO_EXTRA = [(0x2500, 0x259F), (0x2591, 0x2593), (0xE0A0, 0xE0A2), (0xE0B0, 0xE0B3),
              (0x25D0, 0x25D7), (0x2800, 0x2800)]

INTER = ["Regular", "Medium", "SemiBold", "Bold"]
MONO = ["Regular", "Bold"]


# Characters the originals lack, drawn with an equivalent glyph: code -> code.
ALIASES = {0xAD: 0x2D, 0x2215: 0x2044, 0x2219: 0xB7, 0x25B8: 0x25B6, 0x25BE: 0x25BC, 0x25C2: 0x25C0,
           0x2011: 0x2D, 0x2009: 0x20, 0x200A: 0x20, 0x202F: 0x20, 0x2015: 0x2014}


def codepoints(ranges):
    return sorted({c for first, last in ranges for c in range(first, last + 1)})


def cut(font, unicodes, features):
    options = subset.Options()
    options.layout_features = features
    options.hinting = False
    options.legacy_kern = False
    options.glyph_names = True
    options.notdef_outline = True
    options.recalc_bounds = True
    options.name_IDs = [0, 1, 2, 3, 4, 5, 6, 13, 14, 16, 17]
    options.name_languages = [0x409]
    options.drop_tables += ["DSIG", "STAT", "GDEF", "BASE", "meta", "gasp"]
    tool = subset.Subsetter(options)
    tool.populate(unicodes=unicodes)
    tool.subset(font)


def tabular_digits(font):
    """Point the digits at the glyphs that `tnum` would select."""
    mapping = {}
    gsub = font["GSUB"].table
    for record in gsub.FeatureList.FeatureRecord:
        if record.FeatureTag != "tnum":
            continue
        for index in record.Feature.LookupListIndex:
            for sub in gsub.LookupList.Lookup[index].SubTable:
                mapping.update(getattr(getattr(sub, "ExtSubTable", sub), "mapping", {}))
    for table in font["cmap"].tables:
        for code in range(0x30, 0x3A):
            if code in table.cmap:
                table.cmap[code] = mapping.get(table.cmap[code], table.cmap[code])


def to_truetype(font, max_error):
    glyphs = {}
    source = font.getGlyphSet()
    for name in font.getGlyphOrder():
        pen = TTGlyphPen(source)
        source[name].draw(Cu2QuPen(pen, max_error, reverse_direction=True))
        glyphs[name] = pen.glyph()
    font["loca"] = newTable("loca")
    font["glyf"] = glyf = newTable("glyf")
    glyf.glyphOrder = font.getGlyphOrder()
    glyf.glyphs = glyphs
    for name in glyphs:
        glyphs[name].recalcBounds(glyf)
        width, _ = font["hmtx"][name]
        font["hmtx"][name] = (width, getattr(glyphs[name], "xMin", 0))
    maxp = font["maxp"]
    maxp.tableVersion = 0x00010000
    for field in ("maxZones", "maxTwilightPoints", "maxStorage", "maxFunctionDefs",
                  "maxInstructionDefs", "maxStackElements", "maxSizeOfInstructions"):
        setattr(maxp, field, 1 if field == "maxZones" else 0)
    font["head"].glyphDataFormat = 0
    font["head"].indexToLocFormat = 0
    del font["CFF "]
    font.sfntVersion = "\000\001\000\000"


def finish_characters(font):
    """Aliases for missing characters, and a quiet box for unknown ones."""
    for table in font["cmap"].tables:
        for code, other in ALIASES.items():
            if code not in table.cmap and other in table.cmap:
                table.cmap[code] = table.cmap[other]
    em = font["head"].unitsPerEm
    advance = font["hmtx"][".notdef"][0]
    advance = advance if advance < em * 0.7 else round(em * 0.62)
    left, right, bottom, top = round(em * 0.08), advance - round(em * 0.08), 0, round(em * 0.72)
    line = round(em * 0.06)
    pen = TTGlyphPen(None)
    for points in ([(left, bottom), (left, top), (right, top), (right, bottom)],
                   [(left + line, bottom + line), (right - line, bottom + line),
                    (right - line, top - line), (left + line, top - line)]):
        pen.moveTo(points[0])
        for point in points[1:]:
            pen.lineTo(point)
        pen.closePath()
    glyph = pen.glyph()
    glyph.recalcBounds(font["glyf"])
    font["glyf"][".notdef"] = glyph
    font["hmtx"][".notdef"] = (advance, left)


def simplify_layout(font):
    """Plain pair lookups (no extension wrappers); no empty layout tables."""
    for tag in ("GSUB", "GPOS"):
        if tag not in font:
            continue
        lookups = font[tag].table.LookupList
        if not lookups or not lookups.Lookup:
            del font[tag]
            continue
        for lookup in lookups.Lookup:
            if lookup.LookupType == 9:
                lookup.SubTable = [s.ExtSubTable for s in lookup.SubTable]
                lookup.LookupType = lookup.SubTable[0].LookupType


def save(font, name):
    finish_characters(font)
    simplify_layout(font)
    font["post"].formatType = 3.0           # glyph names are not needed at run time
    font["post"].extraNames, font["post"].mapping = [], {}
    # One Unicode cmap (format 4) is enough: everything is in the BMP.
    font["cmap"].tables = [t for t in font["cmap"].tables
                           if (t.platformID, t.platEncID) == (3, 1)]
    path = os.path.join(OUT, name)
    font.save(path)
    check = TTFont(path)
    print("%-28s %4d glyphs %4d characters %6.1f KB  %s" % (
        name, len(check.getGlyphOrder()), len(check.getBestCmap()),
        os.path.getsize(path) / 1024, " ".join(sorted(check.keys()))))


def main():
    parser = argparse.ArgumentParser(description="Prepare the MiniOS system fonts.")
    parser.add_argument("inter")
    parser.add_argument("mono")
    args = parser.parse_args()
    os.makedirs(OUT, exist_ok=True)
    for style in INTER:
        font = TTFont(os.path.join(args.inter, "Inter-%s.otf" % style))
        tabular_digits(font)
        cut(font, codepoints(RANGES), ["kern"])
        to_truetype(font, font["head"].unitsPerEm * 0.0004)
        save(font, "Inter-%s.ttf" % style)
    for style in MONO:
        font = TTFont(os.path.join(args.mono, "JetBrainsMono-%s.ttf" % style))
        cut(font, codepoints(RANGES + MONO_EXTRA), [])
        save(font, "JetBrainsMono-%s.ttf" % style)
    return 0


if __name__ == "__main__":
    sys.exit(main())
