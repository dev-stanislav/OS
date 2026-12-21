#!/usr/bin/env python3
"""Verify assets/dist without extra packages: completeness, the SVG subset of
libgfx, font tables and coverage, picture sizes, sound format, cursor index and
the contrast of the colour tokens.  Exit status 1 when anything is wrong."""
import json
import os
import re
import struct
import subprocess
import sys
import wave
import xml.etree.ElementTree as ElementTree

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
DIST = os.path.join(ROOT, "assets", "dist")
NS = "{http://www.w3.org/2000/svg}"

APPS = """files terminal settings activity editor notes calculator clock calendar photos screenshot player
    browser appcenter studio diskutil sysinfo archive help devtools paint mines free tbf matrix installer
    recovery users network launcher trash trash-full generic-app""".split()
FILES = """folder folder-open folder-documents folder-downloads folder-pictures folder-music folder-desktop
    folder-home folder-apps folder-system document text code image audio video archive package executable config
    disk disk-external disk-image network-place unknown symlink""".split()
CURSORS = """arrow text hand move resize-ns resize-ew resize-nesw resize-nwse crosshair not-allowed wait grab
    grabbing""".split()
SOUNDS = "startup notification error trash screenshot volume lock unlock".split()
FONTS = "Inter-Regular Inter-Medium Inter-SemiBold Inter-Bold JetBrainsMono-Regular JetBrainsMono-Bold".split()

PAINT = {"fill", "stroke", "stroke-width", "stroke-linecap", "stroke-linejoin", "opacity", "fill-opacity",
         "stroke-opacity", "fill-rule", "transform"}
SHAPES = {"g": set(), "path": {"d"}, "rect": {"x", "y", "width", "height", "rx", "ry"}, "circle": {"cx", "cy", "r"},
          "ellipse": {"cx", "cy", "rx", "ry"}, "line": {"x1", "y1", "x2", "y2"}, "polyline": {"points"}, "polygon": {"points"}}
OTHER = {"svg": {"width", "height", "viewBox"}, "defs": set(), "stop": {"offset", "stop-color", "stop-opacity"},
         "linearGradient": {"id", "gradientUnits", "x1", "y1", "x2", "y2", "href"},
         "radialGradient": {"id", "gradientUnits", "cx", "cy", "r", "href"}}
COLOR = re.compile(r"#[0-9A-Fa-f]{6}$|none$|currentColor$|url\(#([\w-]+)\)$")
PATH = re.compile(r"[MmLlHhVvCcSsQqTtAaZz0-9eE+\-., ]+$")

errors = []


def fail(name, message):
    errors.append("%s: %s" % (os.path.relpath(name, ROOT), message))


def check_svg(path, size, mono=False):
    try:
        root = ElementTree.parse(path).getroot()
    except (OSError, ElementTree.ParseError) as error:
        return fail(path, error)
    if root.get("viewBox") != "0 0 %d %d" % (size, size):
        fail(path, "viewBox %s" % root.get("viewBox"))
    ids = {e.get("id") for e in root.iter() if e.get("id")}
    for e in root.iter():
        tag = e.tag.replace(NS, "")
        allowed = SHAPES[tag] | PAINT if tag in SHAPES else OTHER.get(tag)
        if allowed is None:
            fail(path, "element <%s>" % tag)
            continue
        for key, value in e.attrib.items():
            if key not in allowed:
                fail(path, "attribute %s on <%s>" % (key, tag))
            if key in ("fill", "stroke", "stop-color"):
                match = COLOR.match(value)
                if not match or match.group(1) and match.group(1) not in ids:
                    fail(path, "colour %s" % value)
                if mono and value not in ("none", "currentColor"):
                    fail(path, "symbol with colour %s" % value)
            if key == "d" and not (PATH.match(value) and value[0] == "M"):
                fail(path, "path data %.40s" % value)
        if tag.endswith("Gradient") and not 2 <= len(e) <= 8:
            fail(path, "%d gradient stops" % len(e))


def check_names(folder, wanted):
    have = {n[:-4] for n in os.listdir(folder) if n.endswith(".svg")}
    for name in sorted(set(wanted) - have):
        fail(os.path.join(folder, name + ".svg"), "missing")
    return sorted(have)


def font_characters(data):
    """Tables and characters of a TrueType file (cmap format 4)."""
    count = struct.unpack(">H", data[4:6])[0]
    tables = {data[o:o + 4].decode(): struct.unpack(">LL", data[o + 8:o + 16]) for o in range(12, 12 + 16 * count, 16)}
    base = tables["cmap"][0]
    sub = base + struct.unpack(">L", data[base + 8:base + 12])[0]
    form, _, _, double = struct.unpack(">HHHH", data[sub:sub + 8])
    if form != 4:
        raise ValueError("cmap format %d" % form)
    n = double // 2
    ends = struct.unpack(">%dH" % n, data[sub + 14:sub + 14 + double])
    starts = struct.unpack(">%dH" % n, data[sub + 16 + double:sub + 16 + 2 * double])
    return tables, {c for a, b in zip(starts, ends) for c in range(a, b + 1) if c != 0xFFFF}


def check_font(path):
    with open(path, "rb") as file:
        data = file.read()
    if data[:4] != b"\0\1\0\0" or len(data) > 150 * 1024:
        return fail(path, "not TrueType or larger than 150 KB")
    tables, characters = font_characters(data)
    for tag in ("cmap", "glyf", "head", "hhea", "hmtx", "loca", "maxp", "name", "OS/2"):
        if tag not in tables:
            fail(path, "no table " + tag)
    if "Inter" in path and "GPOS" not in tables:
        fail(path, "no kerning")
    sample = "AZaz09~\u00a0éßŁžşАЯаяҐґЄєІіЇїЎўЁё–—‘’“”„«»…•€₴£¥→←↑↓×÷±≤≥≠≈∞−√●○■▲▼◆✓"
    if "Mono" in path:
        sample += "─│┌┐└┘├┤┬┴┼═║╔╗╚╝█▀▄▌▐░▒▓"
    missing = [c for c in sample if ord(c) not in characters]
    if missing:
        fail(path, "missing characters " + " ".join(missing))


def jpeg_size(path):
    with open(path, "rb") as file:
        data = file.read()
    at = 2
    while data[:2] == b"\xff\xd8" and at + 9 < len(data) and data[at] == 0xFF:
        marker, length = data[at + 1], struct.unpack(">H", data[at + 2:at + 4])[0]
        if marker == 0xC0:                  # baseline only: progressive is C2
            height, width = struct.unpack(">HH", data[at + 5:at + 9])
            return width, height, len(data)
        at += 2 + length
    return 0, 0, len(data)


def main():
    icons = os.path.join(DIST, "Icons")
    for name in check_names(os.path.join(icons, "apps"), APPS):
        check_svg(os.path.join(icons, "apps", name + ".svg"), 64)
    for name in check_names(os.path.join(icons, "files"), FILES):
        check_svg(os.path.join(icons, "files", name + ".svg"), 64)
    symbols = check_names(os.path.join(icons, "symbols"), [])
    for name in symbols:
        check_svg(os.path.join(icons, "symbols", name + ".svg"), 20, mono=True)
    if len(symbols) < 130:
        fail(icons, "only %d symbols" % len(symbols))
    check_svg(os.path.join(icons, "logo.svg"), 64)
    check_svg(os.path.join(icons, "logo-mono.svg"), 64, mono=True)

    folder = os.path.join(DIST, "Cursors")
    with open(os.path.join(folder, "cursors.json"), encoding="utf-8") as file:
        index = json.load(file)
    for name in CURSORS:
        if name not in index["cursors"]:
            fail(folder, "no cursor " + name)
    for theme in index["themes"].values():
        for cursor in index["cursors"].values():
            if not all(0 <= v < index["size"] for v in cursor["hotspot"]):
                fail(folder, "hot spot outside")
            for frame in cursor["frames"]:
                check_svg(os.path.join(folder, theme["directory"], frame), index["size"])

    for name in FONTS:
        check_font(os.path.join(DIST, "Fonts", name + ".ttf"))
    for name in ("Inter-OFL.txt", "JetBrainsMono-OFL.txt"):
        if not os.path.exists(os.path.join(DIST, "Fonts", "licenses", name)):
            fail(name, "missing licence")

    folder = os.path.join(DIST, "Wallpapers")
    with open(os.path.join(folder, "wallpapers.json"), encoding="utf-8") as file:
        sets = json.load(file)["sets"]
    for entry in sets:
        for name in (entry["light"], entry["dark"]):
            width, height, size = jpeg_size(os.path.join(folder, name))
            if (width, height) != (1920, 1200) or size > 400 * 1024:
                fail(os.path.join(folder, name), "%dx%d, %d bytes" % (width, height, size))
            if jpeg_size(os.path.join(folder, "thumbnails", name))[:2] != (320, 200):
                fail(os.path.join(folder, "thumbnails", name), "wrong size")

    for name in SOUNDS:
        path = os.path.join(DIST, "Sounds", name + ".wav")
        with wave.open(path) as sound:
            if (sound.getnchannels(), sound.getsampwidth(), sound.getframerate()) != (1, 2, 48000):
                fail(path, "format")
            if sound.getnframes() > 3 * 48000:
                fail(path, "too long")

    if subprocess.call([sys.executable, os.path.join(ROOT, "tools", "assets", "tokens.py"), "--check"]):
        errors.append("tokens")
    print("\n".join(errors) if errors else "assets: %d applications, %d file kinds, %d symbols, %d wallpapers, all valid" % (
        len(APPS), len(FILES), len(symbols), 2 * len(sets)))
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
