#!/usr/bin/env python3
"""Paint the Luma wallpapers (numpy and Pillow; the results are committed).

    wallpapers.py [name ...]        all of them without arguments

One idea in four places: a low light at a horizon.  Every scene exists as `-light`
(shortly after sunrise) and `-dark` (the light just below the horizon).  Scenes
are computed in linear light at 1.5x size with float precision and dithered with
fine grain before quantisation, so the long gradients do not band.
"""
import json
import os
import sys

import numpy as np
from PIL import Image

OUT = os.path.join(os.path.dirname(__file__), "..", "..", "assets", "dist", "Wallpapers")
W, H, SS = 1920, 1200, 1.5
QUALITY, LIMIT = 96, 390_000        # start here, go down until the file fits


def color(text):
    """#rrggbb to linear light."""
    v = np.array([int(text[i:i + 2], 16) for i in (1, 3, 5)], np.float32) / 255
    return np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4).astype(np.float32)


def smooth(edge0, edge1, x):
    t = np.clip((x - edge0) / (edge1 - edge0), 0, 1)
    return t * t * (3 - 2 * t)


def ramp(t, *stops):
    """Colour ramp through (position, "#rrggbb") with smooth (cubic) joints."""
    xs = np.array([s[0] for s in stops], np.float32)
    cs = np.stack([color(s[1]) ** (1 / 2.2) for s in stops])
    # Slopes limited so that no channel overshoots between its stops.
    secants = np.diff(cs, axis=0) / np.diff(xs)[:, None]
    before, after = np.vstack([secants[:1], secants]), np.vstack([secants, secants[-1:]])
    product, total = before * after, before + after
    slopes = np.where(product > 0, 2 * product / np.where(product > 0, total, 1), 0)
    t = np.clip(t, xs[0], xs[-1])
    k = np.clip(np.searchsorted(xs, t, side="right") - 1, 0, len(xs) - 2)
    h = (xs[k + 1] - xs[k])[..., None]
    u = ((t - xs[k]) / (xs[k + 1] - xs[k]))[..., None]
    value = ((2 * u ** 3 - 3 * u ** 2 + 1) * cs[k] + (u ** 3 - 2 * u ** 2 + u) * h * slopes[k]
             + (3 * u ** 2 - 2 * u ** 3) * cs[k + 1] + (u ** 3 - u ** 2) * h * slopes[k + 1])
    return np.clip(value, 0, 1) ** 2.2


def mix(a, b, t):
    return a + (b - a) * np.asarray(t, np.float32)[..., None]


def grid():
    w, h = int(W * SS), int(H * SS)
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    return (x + 0.5) / w * (W / H), (y + 0.5) / h      # y in 0..1, x in 0..1.6


def waves(x, seed, octaves, base, gain=0.5):
    """A smooth one dimensional curve in -1..1, the same for every run."""
    rng = np.random.default_rng(seed)
    out, amplitude, total = np.zeros_like(x), 1.0, 0.0
    for k in range(octaves):
        out += amplitude * np.sin(x * base * 1.93 ** k + rng.uniform(0, 6.283))
        total, amplitude = total + amplitude, amplitude * gain
    return out / total


def finish(image, name, seed=1, grain=1.1):
    """Filmic shoulder, down-sampling, grain, JPEG and thumbnail."""
    image = np.clip(image, 0, None)
    image = np.where(image > 0.8, 0.8 + 0.2 * (1 - np.exp(-(image - 0.8) / 0.2)), image)
    srgb = np.where(image <= 0.0031308, image * 12.92, 1.055 * np.clip(image, 1e-6, None) ** (1 / 2.4) - 0.055)
    planes = [np.asarray(Image.fromarray(srgb[..., c].astype(np.float32), "F").resize((W, H), Image.LANCZOS))
              for c in range(3)]
    srgb = np.stack(planes, -1) * 255
    rng = np.random.default_rng(seed)
    noise = rng.normal(0, grain, (H, W, 1)) + rng.uniform(-0.5, 0.5, (H, W, 3))
    pixels = np.clip(np.rint(srgb + noise), 0, 255).astype(np.uint8)
    os.makedirs(os.path.join(OUT, "thumbnails"), exist_ok=True)
    path = os.path.join(OUT, name + ".jpg")
    picture = Image.fromarray(pixels)
    # Low qualities quantise the chroma of dark gradients into visible steps.
    for quality in range(QUALITY, 80, -1):
        picture.save(path, quality=quality, subsampling=2, optimize=True)
        if os.path.getsize(path) <= LIMIT:
            break
    picture.resize((320, 200), Image.LANCZOS).save(
        os.path.join(OUT, "thumbnails", name + ".jpg"), quality=88, optimize=True)
    print("%-18s quality %d, %4d KB" % (name, quality, os.path.getsize(path) // 1024))


def glow(x, y, cx, cy, radius):
    return np.exp(-((x - cx) ** 2 + (y - cy) ** 2) / (2 * radius * radius))


# --- Scenes ----------------------------------------------------------------------
def horizon(dark):
    """The signature picture: the curve of a planet and the first light on it."""
    x, y = grid()
    cx, cy, r = 0.86, 2.62, 2.02
    d = np.hypot(x - cx, y - cy) - r             # distance above the surface
    along = (x - cx) / 0.8                       # position of the light on the curve
    if dark:
        sky = ramp(d, (-0.1, "#1E5468"), (0.0, "#1B4C60"), (0.10, "#133746"), (0.28, "#0E2530"), (0.62, "#0C1A21"))
        ground = ramp(-d, (0, "#14313D"), (0.10, "#0D222B"), (0.42, "#081318"))
        heat, core, reach = "#FFAE4A", "#FFE3A8", 0.20
    else:
        sky = ramp(d, (-0.1, "#F8DDB1"), (0.0, "#F7DDB3"), (0.12, "#EBDCC4"), (0.32, "#BFD3D3"), (0.62, "#8DB8C3"))
        ground = ramp(-d, (0, "#2F8397"), (0.12, "#1B6479"), (0.42, "#0D4153"))
        heat, core, reach = "#FFC065", "#FFF1CE", 0.26
    side = np.exp(-(along / 0.62) ** 2)
    # Light scattered in the air: strong close to the surface, spread along it.
    air = np.exp(-np.clip(d, 0, None) / (0.035 + (0.05 if dark else 0.09) * side)) * side
    sky = mix(sky, color(heat), air * (0.80 if dark else 0.72))
    halo = np.exp(-((x - cx) / (reach * 1.5)) ** 2 - ((y - cy + r) / (reach * 0.62)) ** 2)
    sky = sky + color(core) * (halo * (0.34 if dark else 0.26))[..., None]
    edge = np.exp(-np.abs(d) / 0.0045) * np.exp(-(along / 0.5) ** 2)
    ground = mix(ground, color(heat), np.exp(d / 0.035) * side * (0.55 if dark else 0.42) * (d < 0))
    # Two soft folds in the ground give it scale.
    for depth, seed, strength in ((0.085, 3, 0.20), (0.19, 5, 0.28)):
        fold = -d - depth - 0.018 * waves(x, seed, 3, 3.1)
        ground = ground * (1 - strength * smooth(0.0, 0.004, fold) * np.exp(-np.clip(fold, 0, None) / 0.16))[..., None]
    cover = smooth(-0.0009, 0.0009, d)
    out = mix(ground, sky, cover)
    return out + color(core) * (edge * (0.95 if dark else 0.5))[..., None]


def dunes(dark):
    """Ridges in grazing light; each one is brighter where it turns to the sun."""
    x, y = grid()
    if dark:
        out = ramp(y, (0, "#0D1E27"), (0.26, "#173B49"), (0.42, "#6B5A4C"), (0.50, "#C98242"))
        near, far, lit = "#0A1216", "#5A4A44", "#E08F45"
    else:
        out = ramp(y, (0, "#9CC3CB"), (0.22, "#CFDCD3"), (0.40, "#F5E2BE"), (0.50, "#FBD9A0"))
        near, far, lit = "#8A4A24", "#E9BE8C", "#FFDFA6"
    sx, sy = 1.13, 0.405
    sun = smooth(0.0530, 0.0518, np.hypot(x - sx, y - sy))
    out = out + color("#FFB45A") * (glow(x, y, sx, sy, 0.17) * (0.34 if dark else 0.22))[..., None]
    out = mix(out, color("#FFDFA0" if dark else "#FFF6DD"), sun)
    rng = np.random.default_rng(21)
    layers = 6
    for k in range(layers):
        t = k / (layers - 1)
        base = 0.470 + 0.40 * t ** 1.5
        height = 0.020 + 0.150 * t
        spacing = 0.30 + 0.62 * t
        # Dunes stand at irregular distances; `u` runs from valley to valley.
        count = int(2.2 / spacing) + 3
        peaks = -0.45 + spacing * (np.arange(count) + rng.uniform(-0.22, 0.22, count)) + rng.uniform(0, spacing)
        tall = rng.uniform(0.62, 1.0, count)
        crest = np.full_like(x[0], 9.0)
        owner = np.zeros(x.shape[1], np.int64)
        for j in range(count):
            u = (x[0] - peaks[j]) / spacing
            # Long windward side on the left, a steeper slip face on the right.
            reach = np.where(u < 0, np.abs(u) / 1.25, np.abs(u) / 0.86)
            top = base - height * tall[j] * (1.16 / (1 + (reach / 0.42) ** 2) - 0.16)
            soft = 0.004 * np.exp(-(u / 0.03) ** 2)              # worn peak
            top = top + soft
            owner = np.where(top < crest, j, owner)
            crest = np.minimum(crest, top)
        inside = y - crest[None, :]
        cover = smooth(-0.0006, 0.0006, inside)
        body = mix(color(far), color(near), t ** 0.9)
        # The ridge winds down from each peak and parts sunlit sand from shade.
        depth = np.clip(inside, 0, None)
        lit_amount = np.zeros_like(x)
        weight = np.zeros_like(x)
        for j in range(count):
            wind = peaks[j] - depth * 0.55 + 0.10 * spacing * np.sin(depth / height * 2.6 + j * 2.1) * np.clip(depth / height, 0, 1)
            u = (x - wind) / spacing
            width = 0.0025 + 0.10 * np.clip(depth / (height + 0.03), 0, 1.5) ** 1.5
            side = smooth(-width, width, u)
            near_peak = np.exp(-(u / 0.42) ** 2) + 1e-6
            lit_amount += near_peak * side
            weight += near_peak
        lit_amount /= weight
        fade = np.exp(-depth / (0.06 + 0.26 * t))
        surface = mix(body, color(lit), lit_amount * (0.22 + 0.62 * fade) * (0.80 if dark else 0.92))
        surface = surface * (1 - (1 - lit_amount) * (0.42 if dark else 0.26) * (0.35 + 0.65 * fade))[..., None]
        surface = surface * (1 - 0.30 * t * smooth(0.0, 0.40, inside))[..., None]
        haze = (1 - t) ** 1.3 * (0.42 if dark else 0.50)
        surface = mix(surface, color("#B8754A" if dark else "#F6DDB4"), np.full_like(x, haze))
        out = mix(out, surface, cover)
    return out


def tide(dark):
    """Open water: long swells whose faces carry the reflected light."""
    x, y = grid()
    line = 0.44
    if dark:
        sky = ramp(y, (0, "#0B1A21"), (0.22, "#113240"), (0.38, "#2C5561"), (0.44, "#8A6B4C"))
        deep, face, spark = "#06141A", "#1E5263", "#FFC069"
    else:
        sky = ramp(y, (0, "#A9CBD0"), (0.24, "#D5E0D8"), (0.38, "#F3E7CB"), (0.44, "#FBE3B4"))
        deep, face, spark = "#0F5A6E", "#7FBBC4", "#FFF0CC"
    sx = 0.52
    sky = sky + color("#FFB45A") * (np.exp(-((x - sx) / 0.36) ** 2 - ((y - line) / 0.10) ** 2) * (0.42 if dark else 0.20))[..., None]
    disc = smooth(0.0742, 0.0730, np.hypot(x - sx, y - (line + 0.012)))
    sky = mix(sky, color("#FFD998" if dark else "#FFF7E2"), disc)
    # Perspective: distance on the water grows towards the horizon.
    v = np.clip((y - line) / (1 - line), 1e-4, 1)
    dist = 1 / (v + 0.028)
    px = (x - 0.8) * dist
    rng = np.random.default_rng(9)
    tilt = np.zeros_like(x)
    for k in range(20):
        f = 2.6 * 1.27 ** k
        angle = rng.uniform(-0.42, 0.42)
        phase = f * (dist * 1.9 * np.cos(angle) + px * np.sin(angle)) + rng.uniform(0, 6.283)
        # Waves smaller than a pixel would only alias.
        visible = np.exp(-(f * dist * dist / 950) ** 2)
        tilt += np.cos(phase + 0.5 * np.sin(phase)) * visible * (0.45 + 0.55 * np.sin(k * 0.5 + 0.4))
    tilt /= 2.5
    water = mix(color(deep), color(face), np.clip(0.30 + 0.30 * tilt + 0.45 * (1 - v) ** 3, 0.02, 1))
    glade = np.exp(-((x - sx) / (0.055 + 0.34 * v)) ** 2)
    glint = smooth(0.10, 0.95, tilt + 0.55 * glade) * glade
    water = mix(water, color(spark), np.clip(glint * (0.92 - 0.42 * v), 0, 1))
    water = mix(water, color("#D99A55" if dark else "#F9E3B8"), np.exp(-v / 0.035) * (0.25 + 0.55 * np.exp(-((x - sx) / 0.4) ** 2)))
    return mix(sky, water, smooth(line - 0.0006, line + 0.0006, y))


def aperture(dark):
    """Overlapping sheets of paper around a round opening; light comes through."""
    x, y = grid()
    cx, cy = 0.98, 0.56
    # Through the opening: the mark of the system, light over a curved horizon.
    line = cy + 0.052 + np.hypot(x - cx, 0.42) - 0.42
    if dark:
        out = ramp(line - y, (0, "#FFC772"), (0.10, "#EE9A45"), (0.30, "#A9592C"))
        water = ramp(y - line, (0, "#2B6A7B"), (0.16, "#0C2E3B"))
        tones = ["#7A4630", "#4E3B36", "#24505F", "#1B4150", "#153440", "#102730", "#0C1C23"]
        shadow, rim = 0.62, 0.30
    else:
        out = ramp(line - y, (0, "#FFE9B4"), (0.10, "#FFD27A"), (0.30, "#F5AC45"))
        water = ramp(y - line, (0, "#3D97AB"), (0.16, "#0E6076"))
        tones = ["#FFF6E4", "#F6EEDF", "#E3E8DF", "#C9DCDA", "#A9CCD1", "#86B8C2", "#659FAE"]
        shadow, rim = 0.30, 0.75
    out = mix(water, out, smooth(-0.0008, 0.0008, line - y))
    for k, tone in enumerate(tones):
        radius = 0.180 + 0.112 * k + 0.012 * k * k
        # Every opening is an ellipse of its own, a little off the previous one.
        a = 0.55 + k * 0.93
        ox, oy = cx + 0.018 * k * np.cos(a), cy + 0.022 * k * np.sin(a)
        angle = np.arctan2(y - oy, x - ox)
        wobble = 1 + min(k, 3) / 3 * (0.05 * np.sin(2 * angle + a) + 0.022 * np.sin(3 * angle - 1.7 * a))
        d = np.hypot(x - ox, y - oy) - radius * wobble
        # Shadow on the sheets below: the light is above, so it falls down.
        below = np.hypot(x - ox, y - oy - 0.022) - radius * wobble
        out = out * (1 - shadow * smooth(-0.085, 0.03, below) ** 1.6)[..., None]
        sheet = color(tone) * (1.05 - 0.16 * np.clip(d / 0.4, 0, 1) + 0.10 * (0.5 - y))[..., None]
        facing = smooth(-0.4, 1.0, (y - oy) / np.maximum(np.hypot(x - ox, y - oy), 1e-3))
        edge = np.exp(-np.clip(d, 0, None) / 0.0026) * (0.25 + 0.75 * facing)
        sheet = mix(sheet, color("#FFE9C2" if dark else "#FFFFFF"), edge * rim)
        warm = np.exp(-np.clip(d, 0, None) / 0.05) * np.exp(-k / 2.2)
        sheet = mix(sheet, color("#F0A04B" if dark else "#FFE2AE"), warm * 0.45)
        out = mix(out, sheet, smooth(-0.0008, 0.0008, d))
    return out


def swell():
    """Original glass ribbons, defined by six curves and coloured rim lights."""
    w, h = W, H
    y, x = np.mgrid[0:h, 0:w].astype("float32")
    x, y = x / w, y / h

    def ramp(v, stops):
        return np.stack(
            [
                np.interp(
                    v,
                    [k for k, c in stops],
                    [(int(c, 16) >> i) & 255 for k, c in stops],
                )
                for i in (16, 8, 0)
            ],
            axis=2,
        )

    def blend(arr, col, m):
        m = np.clip(m, 0, 1)[:, :, None]
        return arr * (1 - m) + col * m

    def spot(x0, y0, width, height):
        return np.exp(-(((x - x0) / width) ** 2) - ((y - y0) / height) ** 2)

    im = ramp(
        y + x * 0.34,
        [
            (0, "0a54db"),
            (0.31, "1698fd"),
            (0.56, "53d3ff"),
            (0.88, "b1baff"),
            (1, "c274ff"),
        ],
    )
    im = blend(im, [31, 28, 179], spot(0.94, 0.0, 0.54, 0.46))
    im = blend(im, [255, 168, 227], spot(1, 0.45, 0.30, 0.36))
    im = blend(im, [119, 249, 255], spot(0.11, 0.37, 0.4, 0.25))

    def sweep(line, width, palette, shine, opacity=1):
        nonlocal im
        d = (y - line) / width
        a = ramp(d, palette)
        im = blend(im, a, np.clip(d * 350 + 0.5, 0, 1) * opacity)
        im = blend(im, [230, 252, 255], np.exp(-abs(d) * 300) * shine)
        im = blend(im, [207, 250, 255], np.exp(-abs(d) * 39) * shine * 0.2)

    sweep(
        0.01 + 1.28 * x - 0.97 * x**2 + 0.08 * np.sin(x * 8),
        0.25 + 0.55 * x,
        [(0, "9eeaff"), (0.12, "4dd8ff"), (0.55, "1c70fa"), (0.9, "6528dc")],
        0.8,
        0.55 * (1 - x),
    )
    sweep(
        0.41 + 0.24 * np.sin(4.7 * x - 0.45) - 0.195 * x,
        0.18 + 0.3 * x,
        [
            (0, "d7fcff"),
            (0.03, "9aeaff"),
            (0.20, "5093fa"),
            (0.44, "194ada"),
            (0.82, "563df6"),
            (1, "4051ed"),
        ],
        1,
        0.45 + 0.35 * x,
    )
    sweep(
        0.54 + 0.17 * np.sin(5.6 * x - 1.35) - 0.31 * x,
        0.65 - 0.14 * x,
        [
            (0, "84fcff"),
            (0.02, "44dcfe"),
            (0.22, "018cff"),
            (0.53, "1d45ed"),
            (0.68, "212cd4"),
            (1, "2620be"),
        ],
        0.9,
        0.85,
    )
    im = blend(im, [245, 124, 236], spot(0.92, 0.51, 0.28, 0.25) * 0.86)
    sweep(
        0.49 + 0.27 * np.sin(4.6 * x + 0.32) + 0.02 * x,
        0.25 + 0.18 * x,
        [
            (0, "93aaff"),
            (0.04, "575df4"),
            (0.33, "4530d9"),
            (0.69, "1429bc"),
            (1, "1c199d"),
        ],
        0.64,
        0.25 + 0.62 * x,
    )
    im = blend(im, [255, 171, 160], spot(0.985, 0.69, 0.2, 0.2) * 0.93)
    sweep(
        0.79 - 0.285 * np.sin(4.3 * x + 1.37) - 0.42 * x,
        0.3 + 0.37 * x,
        [
            (0, "c1faff"),
            (0.014, "6be7ff"),
            (0.08, "25b4fc"),
            (0.22, "0070e9"),
            (0.48, "0c33c0"),
            (0.74, "08289b"),
            (1, "0d1b94"),
        ],
        1,
        0.88 - 0.41 * x,
    )
    im = blend(im, [6, 18, 133], spot(0.3, 0.9, 0.41, 0.38) * 0.68)
    sweep(
        0.82 + 0.165 * np.sin(6 * x - 1.44) - 0.14 * x,
        0.63 - 0.42 * x,
        [
            (0, "8deaff"),
            (0.035, "2abfff"),
            (0.37, "076de7"),
            (0.74, "2d36d3"),
            (1, "362cbb"),
        ],
        0.95,
        0.72,
    )
    im = blend(im, [49, 23, 161], spot(0.56, 0.98, 0.22, 0.33) * 0.35)
    im = blend(im, [76, 214, 255], spot(0.99, 1.03, 0.25, 0.27) * 0.76)
    im += np.random.default_rng(523).normal(0, 0.65, (h, w, 1))
    image = Image.fromarray(np.uint8(im.clip(0, 255)))
    image.save(os.path.join(OUT, "swell.jpg"), quality=94, subsampling=0, optimize=True)
    image.resize((320, 200), Image.LANCZOS).save(
        os.path.join(OUT, "thumbnails", "swell.jpg"), quality=93
    )


SCENES = {"horizon": horizon, "dunes": dunes, "tide": tide, "aperture": aperture}


def index():
    """What the settings application offers: one entry per scene."""
    names = {"horizon": "Horizon", "dunes": "Dunes", "tide": "Tide", "aperture": "Aperture"}
    sets = [{"id": s, "name": names[s], "light": s + "-light.jpg", "dark": s + "-dark.jpg"} for s in SCENES]
    sets.insert(0, {"id": "swell", "name": "Swell", "light": "swell.jpg", "dark": "swell.jpg"})
    with open(os.path.join(OUT, "wallpapers.json"), "w", newline="\n") as out:
        json.dump({"default": "swell", "thumbnails": "thumbnails", "sets": sets}, out, indent=2)
        out.write("\n")


def main():
    wanted = sys.argv[1:] or ["%s-%s" % (s, m) for s in SCENES for m in ("light", "dark")]
    if len(sys.argv) == 1:
        wanted.append("swell")
    for k, name in enumerate(wanted):
        if name == "swell":
            swell()
            continue
        scene, mode = name.rsplit("-", 1)
        finish(SCENES[scene](mode == "dark"), name, seed=k + 1)
    index()


if __name__ == "__main__":
    main()
