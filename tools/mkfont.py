#!/usr/bin/env python3
"""Generate the console font and the boot splash images
(kernel/drivers/video/font_data.c and splash_data.c).

    tools/mkfont.py --font-dir DIR [--wordmark-font Inter.ttf] [--preview out.png]

DIR holds JetBrainsMono-Regular.ttf and JetBrainsMono-Bold.ttf (SIL Open Font
License 1.1).  Text glyphs are rendered from the font; box drawing and block
elements are computed so that they join exactly at the cell borders.

The generated files are committed, so ordinary builds never run this script: it
is the only tool that needs Pillow.
"""
import argparse
import os
import unicodedata

from PIL import Image, ImageDraw, ImageFont

WIDTH, HEIGHT = 9, 18
SIZE = 15                       # the advance is 0.6 em: exactly 9 pixels
BASELINE = 14
CX, CY = WIDTH // 2, HEIGHT // 2 - 1

RANGES = [
    (0x0020, 0x007e), (0x00a0, 0x017f), (0x0192, 0x0192), (0x0218, 0x021b),
    (0x02c6, 0x02c7), (0x02d8, 0x02dd), (0x0384, 0x0386), (0x0388, 0x038a),
    (0x038c, 0x038c), (0x038e, 0x03a1), (0x03a3, 0x03ce), (0x0400, 0x045f),
    (0x0490, 0x0493), (0x02bc, 0x02bc), (0x2010, 0x2015), (0x2018, 0x201e), (0x2020, 0x2022),
    (0x2026, 0x2026), (0x2030, 0x2030), (0x2032, 0x2033), (0x2039, 0x203a),
    (0x2044, 0x2044), (0x2070, 0x2070), (0x2074, 0x2079), (0x2080, 0x2089),
    (0x20ac, 0x20ac), (0x20b4, 0x20b4), (0x20bd, 0x20bd), (0x20bf, 0x20bf),
    (0x2116, 0x2116), (0x2122, 0x2122), (0x2126, 0x2126), (0x2190, 0x2195),
    (0x21b5, 0x21b5), (0x21d0, 0x21d4), (0x2202, 0x2202), (0x2206, 0x2206),
    (0x220f, 0x220f), (0x2211, 0x2212), (0x221a, 0x221a), (0x221e, 0x221e),
    (0x222b, 0x222b), (0x2248, 0x2248), (0x2260, 0x2261), (0x2264, 0x2265),
    (0x23ba, 0x23bd), (0x2500, 0x259f), (0x25a0, 0x25a1), (0x25aa, 0x25ab), (0x25b2, 0x25b2),
    (0x25b6, 0x25b6), (0x25ba, 0x25ba), (0x25bc, 0x25bc), (0x25c0, 0x25c0),
    (0x25c4, 0x25c4), (0x25c6, 0x25c7), (0x25ca, 0x25cb), (0x25cf, 0x25cf),
    (0x2605, 0x2606), (0x2611, 0x2611), (0x2713, 0x2714), (0x2717, 0x2718),
    (0x276f, 0x276f), (0xfffd, 0xfffd),
]

LIGHT, HEAVY, DOUBLE = 1, 2, 3
WEIGHTS = {"LIGHT": LIGHT, "SINGLE": LIGHT, "HEAVY": HEAVY, "DOUBLE": DOUBLE}
ARMS = {"LEFT": "l", "RIGHT": "r", "UP": "u", "DOWN": "d", "HORIZONTAL": "lr", "VERTICAL": "ud"}


def box_arms(name):
    """'VERTICAL HEAVY AND RIGHT LIGHT' -> weight of each of the four arms."""
    parts = [part.split() for part in name.split(" AND ")]
    common = next(WEIGHTS[w] for part in parts for w in part if w in WEIGHTS)
    arms = dict.fromkeys("lrud", 0)
    for part in parts:
        weight = next((WEIGHTS[w] for w in part if w in WEIGHTS), common)
        for word in part:
            for arm in ARMS.get(word, ""):
                arms[arm] = weight
    return arms


def box_glyph(arms):
    cell = Image.new("L", (WIDTH, HEIGHT), 0)

    def fill(x0, y0, x1, y1, value=255):
        for y in range(max(y0, 0), min(y1 + 1, HEIGHT)):
            for x in range(max(x0, 0), min(x1 + 1, WIDTH)):
                cell.putpixel((x, y), value)

    horizontal = max(arms["l"], arms["r"])
    vertical = max(arms["u"], arms["d"])
    # Half thickness of the crossing line: how far an arm must reach to join it.
    reach_x = 1 if vertical in (HEAVY, DOUBLE) else 0
    reach_y = 1 if horizontal in (HEAVY, DOUBLE) else 0
    if horizontal == DOUBLE and vertical == LIGHT and arms["l"] and arms["r"]:
        reach_y = -1            # a stem touches the near line only
    if vertical == DOUBLE and horizontal == LIGHT and arms["u"] and arms["d"]:
        reach_x = -1
    for arm, weight in arms.items():
        if not weight:
            continue
        half = 0 if weight == LIGHT else 1
        if arm == "l":
            fill(0, CY - half, CX + reach_x, CY + half)
        elif arm == "r":
            fill(CX - reach_x, CY - half, WIDTH - 1, CY + half)
        elif arm == "u":
            fill(CX - half, 0, CX + half, CY + reach_y)
        else:
            fill(CX - half, CY - reach_y, CX + half, HEIGHT - 1)
    # The gap of double lines, cut out last so that it stays open at joints.
    corner = vertical != DOUBLE
    if arms["l"] == DOUBLE:
        fill(0, CY, CX - (1 if corner else 0), CY, 0)
    if arms["r"] == DOUBLE:
        fill(CX + (1 if corner else 0), CY, WIDTH - 1, CY, 0)
    corner = horizontal != DOUBLE
    if arms["u"] == DOUBLE:
        fill(CX, 0, CX, CY - (1 if corner else 0), 0)
    if arms["d"] == DOUBLE:
        fill(CX, CY + (1 if corner else 0), CX, HEIGHT - 1, 0)
    if horizontal == DOUBLE and vertical == LIGHT and arms["u"] and arms["d"]:
        fill(CX, 0, CX, HEIGHT - 1)
    if horizontal == DOUBLE and vertical == LIGHT and not (arms["u"] and arms["d"]) \
            and arms["l"] and arms["r"]:
        fill(0, CY, WIDTH - 1, CY, 0)
    if vertical == DOUBLE and horizontal == LIGHT and arms["l"] and arms["r"]:
        fill(0, CY, WIDTH - 1, CY)
    if vertical == DOUBLE and horizontal == LIGHT and not (arms["l"] and arms["r"]) \
            and arms["u"] and arms["d"]:
        fill(CX, 0, CX, HEIGHT - 1, 0)
    return cell


def smooth(draw_function, scale=8):
    big = Image.new("L", (WIDTH * scale, HEIGHT * scale), 0)
    draw_function(ImageDraw.Draw(big), scale)
    return big.resize((WIDTH, HEIGHT), Image.BOX)


def arc_glyph(arms):
    def draw(d, s):
        cx, cy = (CX + 0.5) * s, (CY + 0.5) * s
        radius = CX * s
        x = cx + (radius if arms["r"] else -radius)
        y = cy + (radius if arms["d"] else -radius)
        half = s / 2
        start = {(1, 1): 180, (0, 1): 270, (0, 0): 0, (1, 0): 90}[(bool(arms["r"]) * 1, bool(arms["d"]) * 1)]
        outer = radius + half
        d.arc([x - outer, y - outer, x + outer, y + outer], start, start + 90, 255, s)
        if arms["r"]:
            d.rectangle([x, cy - half, WIDTH * s, cy + half - 1], 255)
        else:
            d.rectangle([0, cy - half, x, cy + half - 1], 255)
        if arms["d"]:
            d.rectangle([cx - half, y, cx + half - 1, HEIGHT * s], 255)
        else:
            d.rectangle([cx - half, 0, cx + half - 1, y], 255)
    return smooth(draw)


def box_drawing(code):
    name = unicodedata.name(chr(code)).replace("BOX DRAWINGS ", "")
    if "DIAGONAL" in name:
        def diagonal(d, s):
            if code != 0x2572:
                d.line([0, HEIGHT * s, WIDTH * s, 0], 255, s)
            if code != 0x2571:
                d.line([0, 0, WIDTH * s, HEIGHT * s], 255, s)
        return smooth(diagonal)
    if "ARC" in name:
        return arc_glyph(box_arms(name.replace("ARC ", "")))
    if "DASH" in name:
        count = {"DOUBLE": 2, "TRIPLE": 3, "QUADRUPLE": 4}[name.split()[1]]
        half = 1 if name.startswith("HEAVY") else 0
        cell = Image.new("L", (WIDTH, HEIGHT), 0)
        horizontal = name.endswith("HORIZONTAL")
        length = WIDTH if horizontal else HEIGHT
        for t in range(length):
            if (t * count * 3 // length) % 3 == 2:
                continue
            for o in range(-half, half + 1):
                cell.putpixel((t, CY + o) if horizontal else (CX + o, t), 255)
        return cell
    return box_glyph(box_arms(name))


def block_element(code):
    cell = Image.new("L", (WIDTH, HEIGHT), 0)
    d = ImageDraw.Draw(cell)

    def rows(eighths):
        return HEIGHT * eighths // 8

    def cols(eighths):
        return (WIDTH * eighths + 4) // 8

    def rect(x0, y0, x1, y1, value=255):
        if x1 > x0 and y1 > y0:
            d.rectangle([x0, y0, x1 - 1, y1 - 1], value)

    if code == 0x2580:
        rect(0, 0, WIDTH, rows(4))
    elif 0x2581 <= code <= 0x2588:
        rect(0, HEIGHT - rows(code - 0x2580), WIDTH, HEIGHT)
    elif 0x2589 <= code <= 0x258f:
        rect(0, 0, max(1, cols(0x2590 - code)), HEIGHT)
    elif code == 0x2590:
        rect(cols(4), 0, WIDTH, HEIGHT)
    elif 0x2591 <= code <= 0x2593:
        rect(0, 0, WIDTH, HEIGHT, 64 * (code - 0x2590))
    elif code == 0x2594:
        rect(0, 0, WIDTH, rows(1))
    elif code == 0x2595:
        rect(WIDTH - 1, 0, WIDTH, HEIGHT)
    else:
        # Quadrants: bit 0 upper left, 1 upper right, 2 lower left, 3 lower right.
        mask = [4, 8, 1, 13, 9, 7, 11, 2, 6, 14][code - 0x2596]
        mx, my = cols(4), rows(4)
        for bit, box in enumerate([(0, 0, mx, my), (mx, 0, WIDTH, my),
                                   (0, my, mx, HEIGHT), (mx, my, WIDTH, HEIGHT)]):
            if mask >> bit & 1:
                rect(*box)
    return cell


def text_glyph(font, code):
    cell = Image.new("L", (WIDTH, HEIGHT), 0)
    ImageDraw.Draw(cell).text((0, BASELINE), chr(code), font=font, fill=255, anchor="ls")
    return cell


def missing_glyph():
    cell = Image.new("L", (WIDTH, HEIGHT), 0)
    ImageDraw.Draw(cell).rectangle([1, 3, WIDTH - 2, BASELINE], outline=200)
    return cell


def scan_line(code):
    """DEC horizontal scan lines 1, 3, 7 and 9."""
    cell = Image.new("L", (WIDTH, HEIGHT), 0)
    y = [0, CY // 2, (CY + HEIGHT) // 2, HEIGHT - 1][code - 0x23ba]
    ImageDraw.Draw(cell).line([0, y, WIDTH - 1, y], 255)
    return cell


def render(font, code):
    if 0x2500 <= code <= 0x257f:
        return box_drawing(code)
    if 0x2580 <= code <= 0x259f:
        return block_element(code)
    if 0x23ba <= code <= 0x23bd:
        return scan_line(code)
    return text_glyph(font, code)


def available_codes(font):
    """Characters of RANGES that the font has (or that are drawn here)."""
    notdef = bytes(font.getmask("\U0010fffe"))
    codes = []
    for first, last in RANGES:
        for code in range(first, last + 1):
            drawn_here = 0x2500 <= code <= 0x259f or 0x23ba <= code <= 0x23bd or code in (0x20, 0xa0)
            if drawn_here or bytes(font.getmask(chr(code))) != notdef:
                codes.append(code)
    return sorted(set(codes) - {0xfffd})


def pack(cell):
    """4 bits per pixel, row after row without padding, first pixel low."""
    nibbles = [(value * 15 + 127) // 255 for value in cell.tobytes()]
    nibbles += [0] * (len(nibbles) % 2)
    return [nibbles[i] | nibbles[i + 1] << 4 for i in range(0, len(nibbles), 2)]


LOGO = 96


def logo_masks():
    """The MiniOS mark (assets/dist/Icons/logo.svg): a disc cut by the horizon."""
    scale = 8
    size = LOGO * scale
    unit = size / 64

    def disc(cx, cy, radius):
        mask = Image.new("L", (size, size), 0)
        ImageDraw.Draw(mask).ellipse([(cx - radius) * unit, (cy - radius) * unit,
                                      (cx + radius) * unit, (cy + radius) * unit], 255)
        return mask

    whole, black = disc(32, 32, 26), Image.new("L", (size, size), 0)
    sky = Image.composite(black, whole, disc(32, 86.85, 56))
    sea = Image.composite(whole, black, disc(32, 92.12, 56))
    return [mask.resize((LOGO, LOGO), Image.BOX) for mask in (sky, sea)]


def write_splash(path, font_path):
    font = ImageFont.truetype(font_path, 34)
    left, top, right, bottom = font.getbbox("MiniOS")
    word = Image.new("L", (right - left, bottom - top), 0)
    ImageDraw.Draw(word).text((-left, -top), "MiniOS", font=font, fill=255)
    sky, sea = logo_masks()
    with open(path, "w", newline="\n") as out:
        out.write("/* Generated by tools/mkfont.py.  Do not edit.  The word mark is set in Inter,\n"
                  " * Copyright 2016 The Inter Project Authors, SIL Open Font License 1.1. */\n"
                  "#include \"draw.h\"\n\n")
        for name, image in (("sky", sky), ("sea", sea), ("word", word)):
            data = pack(image)
            out.write("static const u8 %s_bits[] = {\n" % name)
            for i in range(0, len(data), 24):
                out.write("    %s,\n" % ",".join(str(byte) for byte in data[i:i + 24]))
            out.write("};\nconst struct coverage splash_%s = {%d, %d, %s_bits};\n\n"
                      % (name, image.width, image.height, name))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--font-dir", required=True)
    parser.add_argument("--output", default="kernel/drivers/video/font_data.c")
    parser.add_argument("--wordmark-font", help="also regenerate the splash images")
    parser.add_argument("--splash-output", default="kernel/drivers/video/splash_data.c")
    parser.add_argument("--preview", help="also write an image with every glyph")
    args = parser.parse_args()
    fonts = [ImageFont.truetype(os.path.join(args.font_dir, "JetBrainsMono-%s.ttf" % weight), SIZE,
                                layout_engine=ImageFont.Layout.BASIC) for weight in ("Regular", "Bold")]
    codes = available_codes(fonts[0])
    glyphs = [[missing_glyph()] + [render(font, code) for code in codes] for font in fonts]

    ranges = []
    for index, code in enumerate(codes, 1):
        if ranges and ranges[-1][0] + ranges[-1][1] == code:
            ranges[-1][1] += 1
        else:
            ranges.append([code, 1, index])
    size = (WIDTH * HEIGHT + 1) // 2
    with open(args.output, "w", newline="\n") as out:
        out.write("/* Generated by tools/mkfont.py from JetBrains Mono %d px.  Do not edit.\n"
                  " * Copyright 2020 The JetBrains Mono Project Authors, SIL Open Font License 1.1. */\n"
                  "#include \"font.h\"\n\n" % SIZE)
        out.write("const struct font_range font_ranges[] = {\n")
        for first, count, index in ranges:
            out.write("    {0x%04x, %d, %d},\n" % (first, count, index))
        out.write("};\nconst unsigned font_range_count = %d;\n\n" % len(ranges))
        out.write("/* Regular, then bold.  Glyph 0 marks missing characters. */\n")
        out.write("const unsigned font_glyph_count = %d;\n"
                  "const u8 font_glyphs[][FONT_GLYPH_BYTES] = {\n" % len(glyphs[0]))
        for weight in glyphs:
            for cell in weight:
                data = pack(cell)
                assert len(data) == size
                out.write("    {%s},\n" % ",".join(str(byte) for byte in data))
        out.write("};\n")
    print("%d glyphs in %d ranges" % (len(codes) + 1, len(ranges)))

    if args.wordmark_font:
        write_splash(args.splash_output, args.wordmark_font)
    if args.preview:
        columns = 64
        rows = (len(codes) + columns) // columns + 1
        sheet = Image.new("L", (columns * WIDTH, 2 * rows * HEIGHT), 16)
        for w, weight in enumerate(glyphs):
            for i, cell in enumerate(weight):
                sheet.paste(cell, (i % columns * WIDTH, (w * rows + i // columns) * HEIGHT))
        sheet.resize((sheet.width * 2, sheet.height * 2), Image.NEAREST).save(args.preview)


if __name__ == "__main__":
    main()
