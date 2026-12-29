"""Build two native games, their original pixel art, and a Win32 setup application."""
import argparse
from pathlib import Path
from random import Random
import struct
import subprocess
import tempfile

from winexamples import SOURCES, build

GAMES = SOURCES / 'games'
KEY = 0xff00ff
GLYPHS = {
    'A': (14, 17, 17, 31, 17, 17, 17), 'B': (30, 17, 17, 30, 17, 17, 30),
    'C': (15, 16, 16, 16, 16, 16, 15), 'D': (30, 17, 17, 17, 17, 17, 30),
    'E': (31, 16, 16, 30, 16, 16, 31), 'F': (31, 16, 16, 30, 16, 16, 16),
    'G': (15, 16, 16, 19, 17, 17, 15), 'H': (17, 17, 17, 31, 17, 17, 17),
    'I': (31, 4, 4, 4, 4, 4, 31), 'J': (7, 2, 2, 2, 2, 18, 12),
    'K': (17, 18, 20, 24, 20, 18, 17), 'L': (16, 16, 16, 16, 16, 16, 31),
    'M': (17, 27, 21, 21, 17, 17, 17), 'N': (17, 25, 21, 21, 19, 17, 17),
    'O': (14, 17, 17, 17, 17, 17, 14), 'P': (30, 17, 17, 30, 16, 16, 16),
    'Q': (14, 17, 17, 17, 21, 18, 13), 'R': (30, 17, 17, 30, 20, 18, 17),
    'S': (15, 16, 16, 14, 1, 1, 30), 'T': (31, 4, 4, 4, 4, 4, 4),
    'U': (17, 17, 17, 17, 17, 17, 14), 'V': (17, 17, 17, 17, 17, 10, 4),
    'W': (17, 17, 17, 21, 21, 21, 10), 'X': (17, 17, 10, 4, 10, 17, 17),
    'Y': (17, 17, 10, 4, 4, 4, 4), 'Z': (31, 1, 2, 4, 8, 16, 31),
}


def mix(a, b, step, n):
    def channel(shift):
        x, y = (a >> shift) & 255, (b >> shift) & 255
        return ((x * (n - step) + y * step) // n) << shift
    return sum(channel(i) for i in (0, 8, 16))


class Canvas:
    """Each painted unit is a 2 by 2 square in the game's client area."""

    def __init__(self, width, height, color=KEY):
        self.w, self.h = width, height
        self.rows = [[color] * width for _ in range(height)]

    def rect(self, x, y, w, h, color):
        lo, hi = max(x, 0), min(x + w, self.w)
        if lo >= hi:
            return
        for row in range(max(y, 0), min(y + h, self.h)):
            self.rows[row][lo:hi] = [color] * (hi - lo)

    def bevel(self, x, y, w, h, c):
        self.rect(x + 2, y, w - 4, h, c)
        self.rect(x + 1, y + 1, w - 2, h - 2, c)
        self.rect(x, y + 2, w, h - 4, c)

    def gradient(self, y, height, top, bottom):
        for i in range(height):
            self.rect(0, i + y, self.w, 1, mix(top, bottom, i, height - 1))

    def text(self, x, y, word, color, scale=1):
        for char in word:
            for j, bits in enumerate(GLYPHS.get(char, ())):
                for i in range(5):
                    if bits & (16 >> i):
                        self.rect(x + i * scale, y + j * scale, scale, scale, color)
            x += 6 * scale

    def save(self, path):
        # Top-down, DWORD-aligned BGRX. The same assets load with native LoadImageW.
        width, height = self.w * 2, self.h * 2
        length = width * height * 4
        with path.open('wb') as stream:
            stream.write(struct.pack('<2sIHHI', b'BM', 54 + length, 0, 0, 54))
            stream.write(struct.pack('<IiiHHIIiiII', 40, width, -height, 1, 32, 0, length, 0, 0, 0, 0))
            for row in self.rows:
                pixels = b''.join(struct.pack('<I', color | 0xff000000) * 2 for color in row)
                stream.write(pixels * 2)


def dusk():
    c = Canvas(320, 200)
    random = Random(5701)
    c.gradient(0, 90, 0x12183c, 0x804995)
    c.gradient(90, 44, 0x804995, 0xff8972)
    c.gradient(134, 66, 0xff8972, 0x352456)
    for _ in range(84):
        x, y = random.randrange(320), random.randrange(21, 98)
        color = random.choice([0xe8d6fc, 0xffb6bd, 0xbaa4db, 0x8865ba])
        if random.randrange(10) == 1:
            c.rect(x - 1, y, 3, 1, color)
            c.rect(x, y - 1, 1, 3, color)
        else:
            c.rect(x, y, 1, 1, color)
    for y in range(-34, 35):
        radius = int((34 * 34 - y * y) ** .5)
        if y in (6, 12, 18, 19, 24, 25, 29, 30):
            continue
        c.rect(240 - radius, 92 + y, radius * 2, 1, mix(0xfff1ac, 0xff7776, y + 34, 68))
    for x, y, w in [(7, 79, 50), (90, 96, 41), (276, 66, 38), (180, 112, 47)]:
        c.rect(x, y, w, 1, 0xf4a5b9)
        c.rect(x + 5, y - 2, w // 2, 2, 0xc780ac)
        c.rect(x + 15, y + 3, w // 3, 1, 0xc580b1)
    for layer, ground in enumerate((0x754987, 0x523471, 0x31275b)):
        y = 112 + layer * 12
        for x in range(0, 320, 3):
            y = min(135 + layer * 10, max(103 + layer * 11, y + random.randint(-3, 3)))
            c.rect(x, y, 3, 180 - y, ground)
    for layer, ground in enumerate((0x382858, 0x221d43, 0x121931)):
        x = -4
        while x < 320:
            width, y = random.randint(5, 17), random.randint(111, 149) + layer * 13
            c.rect(x, y, width, 185 - y, ground)
            if random.randrange(3) == 0:
                c.rect(x + 1, y - 6, 1, 6, ground)
                c.rect(x + 1, y - 7, 1, 1, 0xff828c)
            for j in range(y + 3, 179, 5):
                for i in range(x + 2, x + width - 2, 4):
                    if random.randrange(4) == 1:
                        c.rect(i, j, 2, 1, random.choice([0xef88a0, 0x69d8ef, 0x9762ae]))
            x += width + random.randint(0, 2)
    c.rect(0, 0, 320, 23, 0x111632)
    c.rect(0, 22, 320, 1, 0x594385)
    c.text(10, 5, 'DUSK', 0xffebc6, 2)
    c.text(68, 5, 'RUN', 0x66f4e7, 2)
    c.rect(0, 180, 320, 20, 0x111632)
    c.rect(0, 180, 320, 1, 0x594385)
    return c


def flight():
    c = Canvas(160, 144)
    for x in (0, 32):
        # Twin-engine courier, two frames of exhaust.
        for j, size in enumerate(((6, 4, 7, 5, 3) if x else (3, 7, 5, 8, 6))):
            c.rect(x + 9 - size, 6 + j, size, 1, 0x5ae9ff if j % 2 else 0x2faee5)
            c.rect(x + 7, 6 + j, 3, 1, 0xeeffff)
        for j in range(6):
            c.rect(x + 8 + j, 1 + j, j + 2, 1, 0x172657)
            c.rect(x + 9 + j, 1 + j, j, 1, 0xff666f)
            c.rect(x + 8 + j, 14 - j, j + 2, 1, 0x172657)
            c.rect(x + 9 + j, 14 - j, j, 1, 0xffad61)
        c.bevel(x + 9, 4, 20, 8, 0x14204e)
        c.bevel(x + 10, 5, 20, 6, 0xffefb3)
        c.rect(x + 10, 9, 18, 2, 0xff8965)
        c.bevel(x + 15, 3, 10, 5, 0x172957)
        c.rect(x + 17, 4, 5, 2, 0x6bfff7)
        c.rect(x + 19, 5, 5, 2, 0x3bc0e0)
        c.rect(x + 9, 6, 5, 3, 0xf2586b)
        c.rect(x + 9, 6, 4, 1, 0xffffff)
        c.rect(x + 29, 7, 2, 2, 0xffffff)
    for x in (64, 88):
        c.bevel(x + 4, 4, 16, 12, 0x160f37)
        c.bevel(x + 5, 5, 14, 10, 0xb33872)
        c.bevel(x + 6, 6, 12, 8, 0x451940)
        c.rect(x + 8, 8, 8, 3, 0xff4f6d)
        c.rect(x + 10, 9, 4, 1, 0xfff2bb)
        for i in range(4):
            left = x + i * 2
            for a in (left, x + 22 - i * 2):
                c.rect(a, i + 1, 2, 3, 0xff6b5c)
                c.rect(a, 16 - i, 2, 3, 0xff6b5c)
        c.rect(x + 1, 8, 3, 4, 0xff927a if x == 64 else 0xff4f6d)
        c.rect(x + 20, 8, 3, 4, 0xff927a if x == 64 else 0xff4f6d)
    for i, width in enumerate([7, 5, 3]):
        x = 120 + i * 16
        for j in range(-7, 8):
            n = (7 - abs(j)) * width // 7
            c.rect(x - n, 8 + j, n * 2 + 1, 1, 0x0e4557)
            if n:
                c.rect(x - n + 1, 8 + j, n, 1, 0xc4fff8)
                c.rect(x + 1, 8 + j, n - 1, 1, 0x33ebd6)
    for y, title, accent in [(24, 'DUSK RUN', 0x65f7de), (64, 'PAUSED', 0xffefb3), (104, 'CRASH', 0xff826d)]:
        c.bevel(2, y + 2, 148, 36, 0x24163e)
        c.bevel(1, y, 148, 36, accent)
        c.bevel(2, y + 1, 146, 34, 0x141c3c)
        c.text(76 - 6 * len(title), y + 5, title, accent, 2)
    return c


def port():
    c = Canvas(320, 200, 0x123755)
    c.gradient(0, 200, 0x175479, 0x13868c)
    random = Random(450)
    for _ in range(500):
        x, y = random.randrange(320), random.randrange(200)
        water = random.choice([0x1c6886, 0x3498a1, 0x1b8797, 0x126685])
        c.rect(x, y, random.randrange(3, 11), 1, water)
        c.rect(x + 2, y + 2, 5, 1, water)
    c.rect(0, 0, 320, 26, 0x0e2c44)
    c.rect(0, 25, 320, 1, 0x489b9f)
    c.text(10, 6, 'TIDE', 0xfce9bc, 2)
    c.text(68, 6, 'YARD', 0x6ceddd, 2)
    c.bevel(234, 36, 78, 154, 0x13435b)
    c.bevel(233, 34, 78, 154, 0x0e2c44)
    c.text(242, 44, 'CARGO', 0xffca6c)
    c.rect(242, 75, 60, 1, 0x2b576b)
    c.text(242, 84, 'CONTROLS', 0x6ceddd)
    c.rect(242, 143, 60, 1, 0x2b576b)
    return c


def tiles():
    c = Canvas(18 * 7, 18)
    for x in (0, 18, 36):
        c.rect(x, 0, 18, 18, 0x663f3b)
        for j in range(0, 18, 6):
            c.rect(x, j, 17, 5, 0xc78a54)
            c.rect(x, j, 17, 1, 0xf4b873)
            c.rect(x + (j // 2) + 3, j + 2, 5, 1, 0xdb9f60)
            c.rect(x + 1, j + 2, 1, 1, 0x91613e)
    c.rect(18, 0, 18, 18, 0x123449)
    c.bevel(18, 0, 17, 17, 0x537489)
    c.bevel(18, 0, 17, 14, 0xa6c7c6)
    c.bevel(19, 1, 15, 12, 0x77989e)
    c.rect(20, 2, 12, 1, 0xc3ded7)
    c.rect(25, 0, 3, 17, 0x3d596e)
    c.rect(26, 0, 1, 13, 0x60808b)
    for x in (20, 30):
        c.rect(x, 9, 2, 2, 0x39546e)
    for j in range(-6, 7):
        for i in range(-6, 7):
            d = i * i + j * j
            if d <= 39:
                c.rect(44 + i, 8 + j, 1, 1, 0x7effe9 if d >= 23 or d <= 3 else 0x266473)
    for x, color, line in [(54, 0xe57534, 0xffd67b), (72, 0x149c8a, 0x78ffe9)]:
        c.bevel(x, 0, 17, 17, 0x532d31)
        c.bevel(x + 1, 1, 15, 14, color)
        c.rect(x + 2, 2, 13, 12, line)
        c.rect(x + 3, 3, 11, 10, color)
        for i in range(10):
            j = 3 + i if x == 54 else 10 - i
            if x == 54:
                c.rect(x + 12 - i, j, 2, 1, line)
            else:
                j = 11 - abs(i - 3)
            c.rect(x + 3 + i, j, 2, 2, line)
    for x in (90, 108):
        c.bevel(x + 2, 12, 14, 5, 0x714436)
        c.rect(x + 5, 11, 3, 5, 0x183955)
        c.rect(x + 10, 11, 3, 5, 0x183955)
        c.bevel(x + 3, 8, 12, 6, 0x125268)
        c.rect(x + 5, 10, 8, 3, 0x47cebf)
        c.rect(x + 7, 10, 2, 3, 0xf7dfc4)
        c.bevel(x + 3, 1, 12, 10, 0x18314a)
        c.rect(x + 4, 5, 10, 4, 0xffbb81)
        c.rect(x + 5, 9, 8, 1, 0xe48c60)
        for dx in (6, 11):
            c.rect(x + dx + (1 if x == 90 else -1), 6, 1, 2, 0x17324c)
        c.bevel(x + 3, 0, 12, 5, 0xfc5d46)
        c.rect(x + 2, 3, 14, 2, 0xff8e46)
        c.rect(x + 6, 1, 5, 1, 0xffd45b)
    return c


def maps():
    data = bytearray()
    levels = (GAMES / 'docks.txt').read_text(encoding='ascii').strip().split('\n\n')
    if len(levels) != 8:
        raise ValueError('Tide Yard requires eight docks')
    for level in levels:
        lines = level.splitlines()
        if len(lines) > 8 or any(len(row) > 12 for row in lines) or set(level) - set('#.@+$*\n-'):
            raise ValueError('Invalid dock layout')
        if level.count('@') != 1 or level.count('$') != level.count('+') or not level.count('$'):
            raise ValueError('Each dock needs a worker, a pad and a crate per pad')
        width = max(map(len, lines))
        rows = [line.ljust(width, '-').center(12, '-') for line in lines]
        top = (8 - len(rows)) // 2
        data.extend(('-' * (top * 12) + ''.join(rows)).ljust(96, '-').encode('ascii'))
    return bytes(data)


def payload(folder):
    folder.mkdir(exist_ok=True, parents=True)
    build(GAMES / 'DuskRun.c', folder / 'DuskRun.exe', True, False)
    build(GAMES / 'TideYard.c', folder / 'TideYard.exe', False, False)
    for name, render in [('Dusk', dusk), ('Flight', flight), ('Port', port), ('Tiles', tiles)]:
        render().save(folder / (name + '.bmp'))
    (folder / 'Docks.dat').write_bytes(maps())
    files = ['DuskRun.exe', 'Dusk.bmp', 'Flight.bmp', 'TideYard.exe', 'Port.bmp', 'Tiles.bmp', 'Docks.dat']
    script = ''.join(f'{i} RCDATA "{name}"\n' for i, name in enumerate(files, 101))
    (folder / 'arcade.rc').write_text(script, encoding='ascii')
    subprocess.run(['llvm-rc', '/no-preprocess', '/FO', 'arcade.res', 'arcade.rc'], cwd=folder, check=True)
    return (folder / 'arcade.res').resolve()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='minios-arcade-') as directory:
        resources = payload(Path(directory))
        build(GAMES / 'ArcadeSetup.c', args.output, True, False, resources=resources)


if __name__ == '__main__':
    main()
