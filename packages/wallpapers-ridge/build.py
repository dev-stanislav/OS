#!/usr/bin/env python3
"""Draws the wallpapers of this package: build.py OUTPUT-DIRECTORY [WIDTH HEIGHT]

Only the standard library.  A picture is a stack of layers, each with a curve as
its upper edge and a vertical gradient below it.  Pictures are assembled column by
column from slices of prepared gradients and turned around at the end, which is
fast enough without numpy.  An ordered 8x8 dither hides the steps between colours
and still compresses well.
"""
import json
import math
import os
import random
import struct
import sys
import zlib

BAYER = [[0, 32, 8, 40, 2, 34, 10, 42], [48, 16, 56, 24, 50, 18, 58, 26],
         [12, 44, 4, 36, 14, 46, 6, 38], [60, 28, 52, 20, 62, 30, 54, 22],
         [3, 35, 11, 43, 1, 33, 9, 41], [51, 19, 59, 27, 49, 17, 57, 25],
         [15, 47, 7, 39, 13, 45, 5, 37], [63, 31, 55, 23, 61, 29, 53, 21]]


def linear(text):
    return [((int(text[i:i + 2], 16) / 255 + 0.055) / 1.055) ** 2.4 for i in (1, 3, 5)]


def encoded(v):
    return 255 * (1.055 * max(v, 0) ** (1 / 2.4) - 0.055)


def mix(a, b, t):
    return [x + (y - x) * t for x, y in zip(a, b)]


def smooth(t):
    t = min(max(t, 0), 1)
    return t * t * (3 - 2 * t)


class Picture:
    def __init__(self, width, height):
        self.w, self.h = width, height
        self.columns = [bytearray(height * 3) for _ in range(width)]

    def gradient(self, color):
        """color(y in 0..1) -> linear rgb.  Eight dithered versions of one column."""
        values = [[encoded(c) for c in color(y / (self.h - 1))] for y in range(self.h)]
        result = []
        for dx in range(8):
            column = bytearray()
            for y, rgb in enumerate(values):
                offset = (BAYER[y & 7][dx] + 0.5) / 64
                column += bytes(min(255, int(v + offset)) for v in rgb)
            result.append(bytes(column))
        return result

    def layer(self, edge, color):
        """Everything below edge(x) (in pixels); color as in gradient()."""
        fill = self.gradient(color)
        tops = [edge(x) for x in range(self.w + 1)]
        for x, column in enumerate(self.columns):
            source, a, b = fill[x & 7], tops[x], tops[x + 1]
            # The edge crosses the column on a slope: cover pixels in proportion.
            middle, spread = (a + b) / 2, max(1.0, abs(a - b))
            first = max(0, math.floor(middle - spread / 2 - 0.5))
            last = max(first, min(self.h, math.ceil(middle + spread / 2 + 0.5)))
            for y in range(first, last):
                cover = min(max((y + 0.5 - middle) / spread + 0.5, 0), 1)
                for i in range(3 * y, 3 * y + 3):
                    column[i] = round(column[i] + (source[i] - column[i]) * cover)
            if last < self.h:
                column[3 * last:] = source[3 * last:]

    def disc(self, cx, cy, r, color, glow):
        """A sun or moon with a soft halo; glow = (radius, strength)."""
        reach = glow[0] * 3
        for x in range(max(0, int(cx - reach)), min(self.w, int(cx + reach) + 1)):
            column = self.columns[x]
            for y in range(max(0, int(cy - reach)), min(self.h, int(cy + reach) + 1)):
                d = math.hypot(x + 0.5 - cx, y + 0.5 - cy)
                cover = min(max(r - d + 0.5, 0), 1)
                if d > reach and not cover:
                    continue
                halo = glow[1] * math.exp(-(max(d - r, 0) / glow[0]) ** 1.3) * smooth((reach - d) / (reach * 0.4))
                a = cover + (1 - cover) * halo
                dither = (BAYER[y & 7][x & 7] + 0.5) / 64
                for i in range(3):
                    v = column[3 * y + i]
                    column[3 * y + i] = min(255, int(v + (color[i] - v) * a + dither)) if a > 0.002 else v

    def png(self):
        data, stride = b"".join(self.columns), self.h * 3
        raw = bytearray()
        for y in range(self.h):
            row = bytearray(self.w * 3)
            for c in range(3):
                row[c::3] = data[3 * y + c::stride]
            # No row filter: rows repeat every eight lines because of the dither,
            # and deflate finds that by itself.
            raw += b"\0" + row
        def chunk(kind, body):
            return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
        return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", self.w, self.h, 8, 2, 0, 0, 0)) +
                chunk(b"sRGB", b"\0") + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b""))


def ridge_line(rng, width, base, height, roughness, points):
    """Midpoint displacement, then softened: a believable mountain silhouette."""
    values, amplitude = [rng.uniform(-1, 1) for _ in range(points + 1)], 0.5
    while len(values) < width // 3:
        finer = []
        for a, b in zip(values, values[1:]):
            finer += [a, (a + b) / 2 + rng.uniform(-amplitude, amplitude)]
        values, amplitude = finer + [values[-1]], amplitude * roughness
    scale = (len(values) - 1) / width

    def at(x):
        p = min(max(x * scale, 0), len(values) - 1.001)
        i = int(p)
        t = p - i
        return base - height * (values[i] + (values[i + 1] - values[i]) * t)
    return at


def ridge(width, height, dark):
    p = Picture(width, height)
    if dark:
        sky = [(0, "#0B1720"), (0.35, "#11303B"), (0.62, "#274B57"), (1, "#3D5E66")]
        far, near, haze = "#2B4A57", "#070E13", "#3E606A"
        light = (0xE9, 0xF0, 0xEC)
    else:
        sky = [(0, "#8FB6C0"), (0.30, "#C9D3C8"), (0.52, "#F3DDB8"), (1, "#F9E4C2")]
        far, near, haze = "#D9BFA4", "#2C4350", "#F2DDBE"
        light = (0xFF, 0xF6, 0xDC)
    stops = [(t, linear(c)) for t, c in sky]

    def sky_color(y):
        for (t0, a), (t1, b) in zip(stops, stops[1:]):
            if y <= t1:
                return mix(a, b, smooth((y - t0) / (t1 - t0)))
        return stops[-1][1]
    p.layer(lambda x: -10, sky_color)
    p.disc(width * 0.67, height * (0.27 if dark else 0.36), height * (0.034 if dark else 0.048), light,
           (height * (0.05 if dark else 0.075), 0.30 if dark else 0.55))
    rng = random.Random(41)
    far, near, haze = linear(far), linear(near), linear(haze)
    count = 6
    for i in range(count):
        t = i / (count - 1)
        base = height * (0.50 + 0.40 * t ** 1.15)
        amplitude = height * (0.055 + 0.035 * math.sin(math.pi * t))
        line = ridge_line(rng, width, base, amplitude, 0.54, 6 - (i > 3))
        body = mix(far, near, t ** 0.85)
        # Haze collects in the valley in front of the next ridge.
        foot = mix(body, haze, 0.62 * (1 - t) ** 0.8)

        def color(y, base=base / height, body=body, foot=foot):
            return mix(body, foot, smooth((y - base + 0.03) / 0.15))
        p.layer(line, color)
    return p.png()


def drift(width, height, dark):
    p = Picture(width, height)
    if dark:
        bands = ["#0E2029", "#12303D", "#17424F", "#1F5560", "#8A5A2E", "#3E2C1E", "#101A1F"]
        top = "#0A161C"
    else:
        bands = ["#BBD5D6", "#93BFC4", "#5E9CA8", "#2F7486", "#F0B45E", "#E9CFA2", "#F6E9D0"]
        top = "#DCE7E2"
    p.layer(lambda x: -10, lambda y: linear(top))
    for i, name in enumerate(bands):
        t = i / (len(bands) - 1)
        color = linear(name)
        phase, base = 0.9 + i * 0.42, height * (0.18 + 0.66 * t ** 1.05)

        def edge(x, i=i, t=t, base=base, phase=phase):
            u = x / width
            return base + height * (0.105 * (1 - 0.35 * t) * math.sin(2.6 * u + phase) +
                                    0.030 * math.sin(6.1 * u + 2.1 * phase) + 0.10 * (0.5 - u))
        shade = mix(color, linear("#000000"), 0.42 if dark else 0.16)
        # Brighter, not whiter: the bands keep their colour towards the light.
        gain = min(1.9 if dark else 1.3, 0.96 / max(color))
        lit = mix([c * gain for c in color], linear("#FFFFFF"), 0.0 if dark else 0.10)

        def tone(y, base=base / height, lit=lit, shade=shade):
            return mix(lit, shade, smooth((y - base + 0.12) / 0.34))
        p.layer(edge, tone)
    return p.png()


def main():
    out = os.path.join(sys.argv[1], "Wallpapers")
    size = (int(sys.argv[2]), int(sys.argv[3])) if len(sys.argv) > 3 else (1920, 1200)
    os.makedirs(os.path.join(out, "thumbnails"), exist_ok=True)
    sets = []
    for name, title, draw in (("ridge", "Ridge", ridge), ("drift", "Drift", drift)):
        entry = {"id": name, "name": title}
        for variant in ("light", "dark"):
            file = "%s-%s.png" % (name, variant)
            for where, (w, h) in ((file, size), ("thumbnails/" + file, (320, 200))):
                with open(os.path.join(out, where), "wb") as f:
                    f.write(draw(w, h, variant == "dark"))
            entry[variant] = file
        sets.append(entry)
    with open(os.path.join(out, "wallpapers.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump({"thumbnails": "thumbnails", "sets": sets}, f, indent=2)
        f.write("\n")


if __name__ == "__main__":
    main()
