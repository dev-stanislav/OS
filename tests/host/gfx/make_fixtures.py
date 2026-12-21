#!/usr/bin/env python3
"""Regenerates fixtures.h, the reference files of the libgfx tests.

The files come from independent encoders (zlib from the Python standard
library, Pillow for JPEG), so the decoders are not only tested against our own
encoders.  Pillow is needed to run this script, not to run the tests; the
output is committed.

    python3 tests/host/gfx/make_fixtures.py > tests/host/gfx/fixtures.h
"""
import io
import struct
import sys
import zlib

from PIL import Image

out = []


def emit(name, data):
    out.append("static const unsigned char %s[] = {" % name)
    for i in range(0, len(data), 20):
        out.append("    " + ",".join(str(b) for b in data[i:i + 20]) + ",")
    out.append("};")


# --- deflate ---------------------------------------------------------------
TEXT = (b"It was the best of times, it was the worst of times, it was the age of "
        b"wisdom, it was the age of foolishness, it was the epoch of belief, it was "
        b"the epoch of incredulity, it was the season of Light, it was the season of "
        b"Darkness, it was the spring of hope, it was the winter of despair. ") * 3


def raw_deflate(data, level):
    c = zlib.compressobj(level, zlib.DEFLATED, -15)
    return c.compress(data) + c.flush()


emit("fx_text", TEXT)
emit("fx_deflate_dynamic", raw_deflate(TEXT, 9))
emit("fx_deflate_fixed", raw_deflate(b"abcabcabc", 9))
emit("fx_deflate_stored", raw_deflate(TEXT[:100], 0))
emit("fx_zlib", zlib.compress(TEXT, 6))


# --- PNG -------------------------------------------------------------------
def chunk(kind, body):
    return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))


def paeth(a, b, c):
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    return a if pa <= pb and pa <= pc else b if pb <= pc else c


def filter_row(kind, row, prev, bpp):
    res = bytearray([kind])
    for i, v in enumerate(row):
        a = row[i - bpp] if i >= bpp else 0
        b = prev[i]
        c = prev[i - bpp] if i >= bpp else 0
        pred = [0, a, b, (a + b) // 2, paeth(a, b, c)][kind]
        res.append((v - pred) & 255)
    return bytes(res)


def png(width, height, depth, ctype, rows, extra=b"", interlace=0, filters=(0, 1, 2, 3, 4)):
    """rows: list of byte strings, one unfiltered scanline each (pass rows when interlaced)."""
    bpp = max(1, {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ctype] * depth // 8)
    raw = b""
    prev = None
    for i, row in enumerate(rows):
        if prev is None or len(prev) != len(row):
            prev = bytes(len(row))
        raw += filter_row(filters[i % len(filters)], row, prev, bpp)
        prev = row
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, depth, ctype, 0, 0, interlace))
            + extra + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


# 5 x 6 RGBA, one filter type per row.  Pixel (x, y) = (x*50, y*40, x*y*8, 255 - x*20 - y*10)
rows = [bytes(v for x in range(5) for v in (x * 50, y * 40, x * y * 8, 255 - x * 20 - y * 10)) for y in range(6)]
emit("fx_png_rgba", png(5, 6, 8, 6, rows))

# 9 x 9 palette image with 2 bits per pixel, tRNS, Adam7.  Index (x, y) = (x + 2 * y) % 4.
PASSES = [(0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4), (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2)]
rows = []
for x0, y0, dx, dy in PASSES:
    for y in range(y0, 9, dy):
        idx = [(x + 2 * y) % 4 for x in range(x0, 9, dx)]
        if not idx:
            continue
        bits = "".join(format(i, "02b") for i in idx)
        bits += "0" * (-len(bits) % 8)
        rows.append(bytes(int(bits[i:i + 8], 2) for i in range(0, len(bits), 8)))
plte = chunk(b"PLTE", bytes([255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255]))
trns = chunk(b"tRNS", bytes([255, 128, 0]))
emit("fx_png_pal2_adam7", png(9, 9, 2, 3, rows, plte + trns, interlace=1, filters=(0,)))

# 3 x 2 grey + alpha, 16 bits.  Sample (x, y): grey = 0x1234 * (x + 1), alpha = 0xffff - 0x2000 * y
rows = [b"".join(struct.pack(">HH", (0x1234 * (x + 1)) & 0xffff, 0xffff - 0x2000 * y) for x in range(3)) for y in range(2)]
emit("fx_png_ga16", png(3, 2, 16, 4, rows, filters=(4, 3)))


# --- GIF -------------------------------------------------------------------
def lzw(indices, min_bits):
    clear, end = 1 << min_bits, (1 << min_bits) + 1
    table = {bytes([i]): i for i in range(clear)}
    nxt, width = end + 1, min_bits + 1
    bits, nbits, res = 0, 0, bytearray()

    def put(code):
        nonlocal bits, nbits
        bits |= code << nbits
        nbits += width
        while nbits >= 8:
            res.append(bits & 255)
            bits >>= 8
            nbits -= 8

    put(clear)
    cur = b""
    for i in indices:
        k = cur + bytes([i])
        if k in table:
            cur = k
            continue
        put(table[cur])
        table[k] = nxt
        nxt += 1
        if nxt > (1 << width) and width < 12:
            width += 1
        if nxt >= 4095:
            put(clear)
            table = {bytes([i]): i for i in range(clear)}
            nxt, width = end + 1, min_bits + 1
        cur = bytes([i])
    put(table[cur])
    put(end)
    if nbits:
        res.append(bits & 255)
    blocks = b"".join(bytes([len(res[i:i + 255])]) + bytes(res[i:i + 255]) for i in range(0, len(res), 255))
    return bytes([min_bits]) + blocks + b"\0"


def gif_frame(x, y, w, h, indices, delay, disposal, transparent=None, interlace=False, local=None):
    packed = disposal << 2 | (1 if transparent is not None else 0)
    gce = b"\x21\xf9\x04" + struct.pack("<BHB", packed, delay, transparent or 0) + b"\0"
    if interlace:
        order = [r for start, step in ((0, 8), (4, 8), (2, 4), (1, 2)) for r in range(start, h, step)]
        indices = [indices[r * w + c] for r in order for c in range(w)]
    flags = (0x40 if interlace else 0) | (0x80 | 1 if local else 0)
    desc = b"\x2c" + struct.pack("<HHHHB", x, y, w, h, flags) + (local or b"")
    return gce + desc + lzw(indices, 2)


# Screen 8 x 6, global palette: 0 black, 1 red, 2 green, 3 blue.
gif = b"GIF89a" + struct.pack("<HHBBB", 8, 6, 0x80 | 1, 0, 0) + bytes([0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255])
# frame 1: everything red, keep
gif += gif_frame(0, 0, 8, 6, [1] * 48, 10, 1)
# frame 2: 4 x 4 at (2, 1), interlaced, index 0 transparent, restore to background afterwards
f2 = [(0 if (c + r) % 2 else 2) for r in range(4) for c in range(4)]
gif += gif_frame(2, 1, 4, 4, f2, 20, 2, transparent=0, interlace=True)
# frame 3: 2 x 2 at (6, 4) with a local palette (0 white, 1 yellow ...), restore to previous
gif += gif_frame(6, 4, 2, 2, [0, 1, 1, 0], 0, 3, local=bytes([255, 255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0]))
# frame 4: one blue pixel at (0, 0)
gif += gif_frame(0, 0, 1, 1, [3], 5, 1)
gif += b"\x3b"
emit("fx_gif", gif)


# --- JPEG ------------------------------------------------------------------
def test_image():
    """48 x 32: a grey ramp on the left, four flat 16 x 16 blocks on the right."""
    im = Image.new("RGB", (48, 32))
    px = im.load()
    flat = {(0, 0): (220, 40, 40), (1, 0): (40, 180, 60), (0, 1): (50, 70, 220), (1, 1): (230, 210, 50)}
    for y in range(32):
        for x in range(48):
            if x < 16:
                v = 16 + x * 8 + y * 3
                px[x, y] = (v, v, v)
            else:
                px[x, y] = flat[((x - 16) // 16, y // 16)]
    return im


def jpeg(im, **kw):
    buf = io.BytesIO()
    im.save(buf, "JPEG", quality=95, **kw)
    return buf.getvalue()


im = test_image()
emit("fx_jpeg_444", jpeg(im, subsampling=0))
emit("fx_jpeg_422", jpeg(im, subsampling=1))
emit("fx_jpeg_420", jpeg(im, subsampling=2))
emit("fx_jpeg_grey", jpeg(im.convert("L")))
emit("fx_jpeg_progressive", jpeg(im, subsampling=2, progressive=True))
emit("fx_jpeg_restart", jpeg(im, subsampling=2, restart_marker_blocks=1))
emit("fx_jpeg_prog_restart", jpeg(im, subsampling=0, progressive=True, restart_marker_blocks=2))
exif = Image.Exif()
exif[0x0112] = 6
emit("fx_jpeg_orient6", jpeg(im, subsampling=0, exif=exif))
cmyk = Image.new("CMYK", (16, 16), (0, 255, 255, 0))     # pure red ink mix
emit("fx_jpeg_cmyk", jpeg(cmyk))

sys.stdout.write("/* Generated by make_fixtures.py; do not edit. */\n" + "\n".join(out) + "\n")
