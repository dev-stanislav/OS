#!/usr/bin/env python3
"""Generate the coloured icons: assets/dist/Icons/{apps,files}/*.svg and the logo.

The shape system.  An application is a *lit slab*: a 54x53.5 tile with radius
15 standing on a 2.5 px ledge.  Light always comes from straight above, so the
face is a little brighter at the top, the upper edge catches a thin highlight
and everything on the slab casts a short hard shadow straight down.  The
amber half disc or disc ("the light") appears at most once per icon.

Only what libgfx draws is used: no filters, masks, clips, CSS or text; gradients
use userSpaceOnUse coordinates and at most 8 stops.
"""
import math
import os

from symbols import cog, fmt, polar

OUT = os.path.join(os.path.dirname(__file__), "..", "..", "assets", "dist", "Icons")

# name: (top of face, bottom of face, ledge)
TILES = {
    "paper":    ("#FDFCFA", "#E9E6E0", "#BDB8AE"),
    "stone":    ("#D3CEC5", "#ACA69B", "#857F74"),
    "ink":      ("#4A4742", "#2A2826", "#141312"),
    "tide":     ("#2C93A8", "#0C6379", "#07404F"),
    "deep":     ("#1F5468", "#10303F", "#081A23"),
    "sky":      ("#8CC7D8", "#4C9BB4", "#2F6E84"),
    "honey":    ("#FBC65A", "#EB9A1E", "#A9660B"),
    "ember":    ("#F28A54", "#D2551F", "#8F3410"),
    "rose":     ("#E87A92", "#BF3A5C", "#7E1F39"),
    "moss":     ("#7DB06A", "#467F3C", "#2A5324"),
    "iris":     ("#9384C9", "#5C4B9B", "#392C68"),
    "cobalt":   ("#5C8FDB", "#2C5DB0", "#193B76"),
}
CREAM, INK, AMBER, HONEY = "#FBF9F5", "#2F2C29", "#FFB938", "#F2A62B"


class Icon:
    def __init__(self, size=64):
        self.size, self.defs, self.body = size, [], []

    def add(self, *items):
        self.body += items
        return self

    def linear(self, y0, y1, *stops, x0=0, x1=0):
        """Returns a paint; stops are colours, or (offset, colour[, opacity])."""
        name = "g%d" % (len(self.defs) + 1)
        rows = []
        for i, stop in enumerate(stops):
            if isinstance(stop, str):
                stop = (i / (len(stops) - 1), stop)
            alpha = ' stop-opacity="%s"' % stop[2] if len(stop) > 2 else ""
            rows.append('<stop offset="%s" stop-color="%s"%s/>' % (fmt(stop[0]), stop[1], alpha))
        self.defs.append('<linearGradient id="%s" gradientUnits="userSpaceOnUse" x1="%s" y1="%s" x2="%s" y2="%s">%s'
                         '</linearGradient>' % (name, fmt(x0), fmt(y0), fmt(x1), fmt(y1), "".join(rows)))
        return "url(#%s)" % name

    def tile(self, name):
        top, bottom, ledge = TILES[name]
        edge = 0.9 if name in ("paper", "stone") else 0.38
        self.add(rect(5, 6.5, 54, 53.5, 15, ledge),
                 rect(5, 4, 54, 53.5, 15, self.linear(4, 57.5, top, bottom)),
                 '<rect x="5.5" y="4.5" width="53" height="52.5" rx="14.5" fill="none" stroke="%s" stroke-width="1"/>'
                 % self.linear(4, 30, (0, "#FFFFFF", edge), (1, "#FFFFFF", 0)))
        return self

    def lift(self, *shapes, dy=1.5, opacity=0.2, shadow=None):
        """Draw shapes with their short shadow: the same outlines moved down."""
        for shape in shadow or shapes:
            self.add('<g transform="translate(0 %s)" opacity="%s">%s</g>' % (fmt(dy), opacity, blacken(shape)))
        return self.add(*shapes)

    def text(self):
        defs = "\n  <defs>%s\n  </defs>" % "".join("\n    " + d for d in self.defs) if self.defs else ""
        return ('<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d" viewBox="0 0 %d %d">%s%s\n</svg>\n'
                % (self.size, self.size, self.size, self.size, defs, "".join("\n  " + b for b in self.body)))


def blacken(shape):
    """The shape with every paint replaced by black."""
    for key in ('fill="', 'stroke="'):
        out, i = "", 0
        while True:
            j = shape.find(key, i)
            if j < 0:
                break
            j += len(key)
            end = shape.index('"', j)
            out += shape[i:j] + ("none" if shape[j:end] == "none" else "#000000")
            i = end
        shape = out + shape[i:]
    return shape


def rect(x, y, w, h, r, fill, extra=""):
    return '<rect x="%s" y="%s" width="%s" height="%s" rx="%s" fill="%s"%s/>' % (
        fmt(x), fmt(y), fmt(w), fmt(h), fmt(r), fill, " " + extra if extra else "")


def circle(x, y, r, fill, extra=""):
    return '<circle cx="%s" cy="%s" r="%s" fill="%s"%s/>' % (fmt(x), fmt(y), fmt(r), fill, " " + extra if extra else "")


def path(d, fill, extra=""):
    return '<path d="%s" fill="%s"%s/>' % (d, fill, " " + extra if extra else "")


def line(d, color, width, extra=""):
    return ('<path d="%s" fill="none" stroke="%s" stroke-width="%s" stroke-linecap="round" stroke-linejoin="round"%s/>'
            % (d, color, fmt(width), " " + extra if extra else ""))


def half(cx, y, r):
    """The light: a half disc standing on the line y."""
    return "M%s %sa%s %s 0 0 1 %s 0z" % (fmt(cx - r), fmt(y), fmt(r), fmt(r), fmt(2 * r))


# --- Applications ---------------------------------------------------------------
APPS = {}


def app(name, tile=None):
    def register(draw):
        def build():
            icon = Icon()
            if tile:
                icon.tile(tile)
            draw(icon)
            return icon
        APPS[name] = build
        return draw
    return register


@app("files", "tide")
def files(i):
    i.lift(rect(20, 14, 24, 26, 3, CREAM), dy=1)
    i.add(rect(24, 19, 12, 2.2, 1.1, "#B9D3D8"), rect(24, 23.5, 16, 2.2, 1.1, "#B9D3D8"))
    i.lift(path("M13 27.5a3.5 3.5 0 0 1 3.5-3.5h8.2a3.5 3.5 0 0 1 2.6 1.15l1.9 2.1A3.5 3.5 0 0 0 31.8 28.4H47.5A3.5 3.5 0 0 1 51 31.9V45a4 4 0 0 1-4 4H17a4 4 0 0 1-4-4z",
                i.linear(24, 49, "#FFD479", "#F2A62B")))
    i.add(line("M14.5 45.5V27.5a2 2 0 0 1 2-2h8.2", "#FFFFFF", 1, 'stroke-opacity="0.45"'),
          path(half(32, 44, 5.5), "#FFF6DF", 'fill-opacity="0.95"'), rect(23, 44, 18, 1.8, 0.9, "#FFF6DF"))


@app("terminal", "ink")
def terminal(i):
    i.lift(line("M18.5 21.5L28.5 30.75 18.5 40", AMBER, 5), dy=1.75, opacity=0.35)
    i.lift(rect(32, 38, 14.5, 4.6, 2.3, CREAM), dy=1.75, opacity=0.35)


@app("settings", "stone")
def settings(i):
    i.lift(path(cog(32, 30.75, 19.5, 14.6, 8), i.linear(11, 50, "#5A564F", "#322F2B"),
                'stroke="#45413B" stroke-width="2.5" stroke-linejoin="round"'), opacity=0.25)
    i.add(circle(32, 30.75, 8.2, "#E4DFD6"), circle(32, 30.75, 8.2, "none", 'stroke="#23211E" stroke-width="1" stroke-opacity="0.5"'),
          path(half(32, 31.75, 5), "#E89A1C"), rect(26, 32.75, 12, 1.6, 0.8, "#8A8378"))


@app("activity", "ink")
def activity(i):
    i.add(*[rect(12, y, 40, 1, 0.5, "#FFFFFF", 'fill-opacity="0.1"') for y in (19, 27, 35, 43)])
    i.lift(line("M12 34h8l5-16.5 8.5 27 6-16 2.75 5.5H52", "#8FD07A", 4), opacity=0.35)
    i.add(circle(52, 34, 3.4, AMBER))


@app("editor", "paper")
def editor(i):
    for y, w in ((16.5, 25), (24, 31), (31.5, 18), (39, 22)):
        i.add(rect(15, y, w, 3, 1.5, "#B7B1A6"))
    i.add(rect(37, 29, 2.6, 8, 1.3, "#0C6379"))
    i.lift(path("M46.2 23.6l4.4 4.4-14 14-6.2 1.8 1.8-6.2z", i.linear(24, 44, "#2C93A8", "#0C6379")),
           path("M46.2 23.6l1.5-1.5a3.1 3.1 0 0 1 4.4 4.4L50.6 28z", "#F2A62B"), dy=1.5)
    i.add(path("M31.5 39.8l-1.1 4 4-1.1z", INK))


@app("notes", "honey")
def notes(i):
    i.lift(path("M18 13h28a4 4 0 0 1 4 4v22L39 50H18a4 4 0 0 1-4-4V17a4 4 0 0 1 4-4z", i.linear(13, 50, "#FFFFFF", "#F6EFE0")))
    i.add(path("M50 39H42.5A3.5 3.5 0 0 0 39 42.5V50z", "#E3D6BA"))
    for y, w in ((21, 24), (28, 24), (35, 15)):
        i.add(rect(20, y, w, 2.8, 1.4, "#C9BFAA"))


@app("calculator", "ink")
def calculator(i):
    i.add(rect(14, 12, 36, 11, 3.5, "#CFE3E0"), rect(37, 15.5, 9, 4, 1.2, "#33504F"), rect(31, 15.5, 4, 4, 1.2, "#33504F"))
    for row in range(3):
        for col in range(4):
            color = (AMBER if row < 2 else "#EE7A40") if col == 3 else ("#F1EEE8" if row else "#A7A198")
            i.add(rect(14 + col * 9.4, 27 + row * 8.2, 7.8, 6.6, 2.4, color))


@app("clock", "paper")
def clock(i):
    i.lift(circle(32, 30.75, 20, i.linear(10, 51, "#3F3B36", "#262321")), opacity=0.18)
    for k in range(12):
        x, y = polar(32, 30.75, 16.4, k * 30)
        i.add(circle(x, y, 1.5 if k % 3 == 0 else 0.85, "#D9D4CA"))
    i.add(line("M32 30.75L25 23.5", CREAM, 3.4), line("M32 30.75L41.5 24", CREAM, 2.6),
          line("M32 30.75v13", AMBER, 1.4), circle(32, 30.75, 2.7, AMBER))


@app("calendar", "paper")
def calendar(i):
    i.add(path("M20 4h24a15 15 0 0 1 15 15v0.5H5V19A15 15 0 0 1 20 4z", i.linear(4, 19.5, "#E87A92", "#C9446A")),
          rect(5, 19.5, 54, 1, 0, "#000000", 'fill-opacity="0.12"'))
    i.add(circle(20, 11.75, 2.3, "#7E1F39"), circle(44, 11.75, 2.3, "#7E1F39"))
    for row in range(3):
        for col in range(5):
            if (row, col) in ((0, 0), (2, 4)):
                continue
            i.add(rect(12.4 + col * 8.3, 26 + row * 9, 6, 5.6, 1.8, "#C6C0B5"))
    i.lift(circle(32, 37.7, 6.4, "#D2551F"), dy=1.25)
    i.add(rect(29.4, 35.1, 5.2, 5.2, 1.6, "#FFF3E6"))


@app("photos", "deep")
def photos(i):
    i.add(rect(5, 4, 54, 53.5, 15, i.linear(4, 44, "#6FB7CC", (0.62, "#F7DDB0"), (1, "#F9C879"))),
          circle(32, 33, 9.5, "#FFF1CC"),
          path("M5 40C13 31 20 29.5 27 34.5S41 43 59 32.5V42.5a15 15 0 0 1-15 15H20A15 15 0 0 1 5 42.5z", i.linear(30, 58, "#2F8A9D", "#0C5B70")),
          path("M5 47.5c9-5.5 17-6 25-2S47 49.5 58.6 43.5A15 15 0 0 1 44 57.5H20A15 15 0 0 1 5 47.5z", i.linear(43, 58, "#123F4E", "#0B2A36")),
          '<rect x="5.5" y="4.5" width="53" height="52.5" rx="14.5" fill="none" stroke="%s" stroke-width="1"/>'
          % i.linear(4, 30, (0, "#FFFFFF", 0.6), (1, "#FFFFFF", 0)))


@app("screenshot", "stone")
def screenshot(i):
    i.lift(rect(16, 18, 32, 25.5, 3.5, i.linear(18, 43, "#2C93A8", "#0C5B70")))
    i.add(path(half(32, 36.5, 6.5), AMBER), rect(16, 36.5, 32, 7, 0, "#0A4557"),
          path("M16 36h32v4a3.5 3.5 0 0 1-3.5 3.5h-25A3.5 3.5 0 0 1 16 40z", "#0A4557"))
    i.lift(line("M12 20.5V17a4 4 0 0 1 4-4h4M44 13h4a4 4 0 0 1 4 4v3.5M52 41v3.5a4 4 0 0 1-4 4h-4M20 48.5h-4a4 4 0 0 1-4-4V41", CREAM, 3.4), dy=1.25)


@app("player", "rose")
def player(i):
    i.lift(circle(32, 30.75, 18, CREAM))
    i.add(path("M27 22.4v16.7a1.7 1.7 0 0 0 2.6 1.45l13.3-8.35a1.7 1.7 0 0 0 0-2.9L29.6 20.95A1.7 1.7 0 0 0 27 22.4z", "#BF3A5C"))


@app("browser", "cobalt")
def browser(i):
    i.lift(circle(32, 30.75, 19, i.linear(12, 50, "#FFFFFF", "#DCE6F5")))
    blue = "#2C5DB0"
    i.add(line("M13.6 30.75h36.8M32 12.4c5.4 5 8 11.1 8 18.35s-2.6 13.35-8 18.35c-5.4-5-8-11.1-8-18.35s2.6-13.35 8-18.35zM16.4 21h31.2M16.4 40.5h31.2", blue, 2.2))
    i.lift(circle(45.5, 41.5, 7.2, AMBER), dy=1.25)
    i.add(circle(45.5, 41.5, 7.2, "none", 'stroke="#FFFFFF" stroke-width="2"'))


@app("appcenter", "ember")
def appcenter(i):
    i.lift(rect(14.5, 13.5, 15.5, 15.5, 4.5, CREAM), circle(41.8, 21.2, 8.2, AMBER),
           path("M20.7 34.2a1.85 1.85 0 0 1 3.1 0l7.2 11.6a1.85 1.85 0 0 1-1.55 2.8H15.05a1.85 1.85 0 0 1-1.55-2.8z", "#7C2C0C"),
           rect(38.9, 32.8, 5.8, 15.8, 2.4, CREAM), rect(33.9, 37.8, 15.8, 5.8, 2.4, CREAM))


@app("studio", "deep")
def studio(i):
    i.lift(line("M23 20L12.5 30.75 23 41.5M41 20l10.5 10.75L41 41.5", "#9ADBE8", 4.6), dy=1.75, opacity=0.35)
    i.lift(line("M35.5 16.5l-7 28.5", AMBER, 4.4), dy=1.75, opacity=0.35)


@app("diskutil", "stone")
def diskutil(i):
    i.lift(path("M17 15h30a4 4 0 0 1 3.9 3.1L54 38v7.5a4 4 0 0 1-4 4H14a4 4 0 0 1-4-4V38l3.1-19.9A4 4 0 0 1 17 15z", i.linear(15, 50, "#FFFFFF", "#DEDAD2")))
    i.add(path("M10 38h44v7.5a4 4 0 0 1-4 4H14a4 4 0 0 1-4-4z", "#C4BEB3"), circle(47, 43.8, 1.9, "#2E8B57"), rect(16, 42.8, 14, 2, 1, "#8E877B"))
    i.add(circle(32, 26.5, 8.6, "#0C6379"), path("M32 26.5V17.9a8.6 8.6 0 0 1 8.1 11.5z", AMBER), circle(32, 26.5, 3.2, "#F4F2EE"))


@app("sysinfo", "tide")
def sysinfo(i):
    pins = "".join("M%d 12v6M%d 43.5v6M12.7 %sh6M45.3 %sh6" % (x, x, fmt(x - 1.25), fmt(x - 1.25)) for x in (24, 32, 40))
    i.lift(line(pins, "#BFE3EA", 3.2), dy=1.25)
    i.lift(rect(17, 15.75, 30, 30, 6, i.linear(16, 46, "#FFFFFF", "#DDEBEE")))
    i.add(circle(32, 24, 2.6, "#D2551F"), rect(29.9, 28.75, 4.2, 11, 2.1, "#0C4A5C"))


@app("archive", "honey")
def archive(i):
    i.lift(path("M14 25h36v20a4 4 0 0 1-4 4H18a4 4 0 0 1-4-4z", i.linear(25, 49, "#FFF7E6", "#F1DEB6")), rect(11.5, 14, 41, 12, 3.5, CREAM))
    i.add(rect(14, 26, 36, 2, 0, "#000000", 'fill-opacity="0.12"'), rect(28, 14, 8, 22, 0, "#C97A12"),
          rect(28, 14, 8, 12, 0, "#DD8D1D"))
    i.lift(rect(26.5, 31, 11, 8, 2.6, "#7A4406"), dy=1)
    i.add(rect(30, 34, 4, 2, 1, "#FFD479"))


@app("help", "moss")
def help_(i):
    i.lift(line("M23.5 23.5a8.6 8.6 0 1 1 13.2 7.2c-3 1.9-4.7 3.5-4.7 6.8", CREAM, 5.4), circle(32, 46, 3.4, AMBER))


@app("devtools", "ink")
def devtools(i):
    i.lift(path("M38.6 12.6a12 12 0 0 0-11.1 16.2L14.2 42.1a4.6 4.6 0 0 0 0 6.5 4.6 4.6 0 0 0 6.5 0L34 35.3A12 12 0 0 0 49.8 20l-7.4 7.2-5.4-1.4-1.4-5.4 7.2-7.4a12 12 0 0 0-4.2-0.4z",
                i.linear(12, 50, "#F6F3EE", "#B9B3A8")), opacity=0.35)
    i.add(circle(17.6, 45.1, 2, INK))
    i.lift(line("M39.5 38l-4.6 4.8 4.6 4.8M46 38l4.6 4.8-4.6 4.8", AMBER, 3.2), opacity=0.35)


@app("paint", "paper")
def paint(i):
    i.add(line("M13.5 38c4-9 9-1 13-8s-6-9 0-14.5 11 3 19-1.5", "#C9446A", 5.4),
          line("M15 47.5c7-5 11 2 18-3s4-10 10-12", "#2C93A8", 5.4))
    i.lift(path("M50.9 14.6l-13.6 17 4.1 3.3 12-18.2a1.7 1.7 0 0 0-2.5-2.1z", "#8A5A2B"),
           path("M37.3 31.6l4.1 3.3-1.5 2.2-4.4-3.5z", "#B9B3A8"),
           path("M35.5 33.6l4.4 3.5c.8 5.2-4 8.4-10.4 7.4 3-1.6 1.7-8.9 6-10.9z", AMBER))


@app("mines", "moss")
def mines(i):
    for r in range(3):
        for c in range(3):
            if (r, c) != (1, 1):
                i.add(rect(12.5 + 13.4 * c, 11.3 + 13.4 * r, 12.2, 12.2, 3, "#FFFFFF", 'fill-opacity="%s"' % (0.26 if (r + c) % 2 else 0.14)))
    spikes = "".join("M%s %sL%s %s" % tuple(fmt(v) for v in (*polar(32, 30.75, 8, a), *polar(32, 30.75, 13.6, a))) for a in range(0, 360, 45))
    i.lift(line(spikes, INK, 3.4), circle(32, 30.75, 10, i.linear(21, 41, "#4A4742", "#1F1D1B")))
    i.add(circle(28.6, 27.2, 2.3, "#FFFFFF", 'fill-opacity="0.75"'), circle(34.6, 33.4, 2.2, "#F0683A"))


@app("free", "iris")
def free(i):
    i.lift(path("M13 21a3.5 3.5 0 0 1 3.5-3.5h31A3.5 3.5 0 0 1 51 21v18.5a2 2 0 0 1-2 2H15a2 2 0 0 1-2-2z", i.linear(17, 42, "#FFFFFF", "#E2DDF2")))
    for k in range(4):
        i.add(rect(17.2 + k * 7.8, 22.5, 6, 11, 1.6, "#5C4B9B" if k < 2 else AMBER if k == 2 else "#C9C1E4"))
    i.lift(*[rect(15.3 + k * 5, 41.5, 3, 5, 1, "#FFD479") for k in range(7)], dy=1)


@app("tbf", "cobalt")
def tbf(i):
    i.lift(rect(12, 14, 40, 34, 4, "#14294B"))
    i.add(rect(14.5, 17, 17, 28, 2, "#2C5DB0"), rect(33, 17, 16.5, 28, 2, "#2C5DB0"))
    for k in range(4):
        i.add(rect(17, 20.5 + 6 * k, 9 if k % 2 else 11.5, 2.6, 1.3, "#BFD5F5"),
              rect(35.5, 20.5 + 6 * k, 11 if k % 2 else 8, 2.6, 1.3, "#BFD5F5"))
    i.add(rect(14.5, 24.6, 17, 6.4, 1.4, AMBER), rect(17, 26.5, 9, 2.6, 1.3, "#3A2500"))


@app("matrix", "ink")
def matrix(i):
    columns = ((14.5, 13, 4), (22.7, 21, 5), (30.9, 11, 5), (39.1, 25, 4), (47.3, 14, 4))
    for x, y, count in columns:
        for k in range(count):
            head = k == count - 1
            i.add(rect(x - 2.2, y + k * 6.6, 4.6, 4.6, 1.3, "#EAF8DF" if head else "#7BC462",
                       "" if head else 'fill-opacity="%s"' % fmt(0.25 + 0.75 * (k + 1) / count)))


@app("installer", "tide")
def installer(i):
    i.lift(path("M12 37.5h10a3 3 0 0 1 2.7 1.7l.6 1.2a3 3 0 0 0 2.7 1.7h8a3 3 0 0 0 2.7-1.7l.6-1.2a3 3 0 0 1 2.7-1.7H52V45a4 4 0 0 1-4 4H16a4 4 0 0 1-4-4z", CREAM))
    i.lift(path("M29 13.5h6a1.5 1.5 0 0 1 1.5 1.5v9.5h4.7a1.5 1.5 0 0 1 1.1 2.5L33.1 36.6a1.5 1.5 0 0 1-2.2 0L21.7 27a1.5 1.5 0 0 1 1.1-2.5h4.7V15a1.5 1.5 0 0 1 1.5-1.5z", AMBER))


@app("recovery", "ember")
def recovery(i):
    i.lift(circle(32, 30.75, 14.2, "none", 'stroke="%s" stroke-width="10.5"' % CREAM))
    for a in (45, 135, 225, 315):
        pts = [polar(32, 30.75, r, a + d) for r, d in ((9, -18), (19.4, -15), (19.4, 15), (9, 18))]
        i.add(path("M%s %sL%s %sA19.4 19.4 0 0 1 %s %sL%s %sA9 9 0 0 0 %s %sz" % tuple(
            fmt(v) for p in pts + [pts[0]] for v in p), "#8F3410"))


@app("users", "sky")
def users(i):
    i.lift(circle(41.5, 24, 6.6, "#D9EDF2"), path("M31 45c.5-7.5 4.5-11 10.5-11s10 3.5 10.5 11a1.8 1.8 0 0 1-1.8 1.9H32.8A1.8 1.8 0 0 1 31 45z", "#D9EDF2"), dy=1.25)
    i.lift(circle(25.5, 21.5, 7.8, i.linear(14, 30, "#FFCB66", "#F2A62B")),
           path("M12 45.5C12.5 36.5 17.5 32 25.5 32S38.5 36.5 39 45.5a2.2 2.2 0 0 1-2.2 2.3H14.2A2.2 2.2 0 0 1 12 45.5z", CREAM))


@app("network", "deep")
def network(i):
    i.lift(line("M32 21v11M18.5 42v-4.5a5 5 0 0 1 5-5h17a5 5 0 0 1 5 5V42", "#9ADBE8", 3.4), opacity=0.35)
    i.lift(circle(32, 18.5, 7.2, AMBER), circle(18.5, 43, 6.2, CREAM), circle(45.5, 43, 6.2, CREAM), opacity=0.35)


@app("launcher", "paper")
def launcher(i):
    colors = ("#2C93A8", "#E46A33", "#C9446A", "#5E9A4F", None, "#2C5DB0", "#7565B4", "#3F3B36", "#0C6379")
    for k, color in enumerate(colors):
        x, y = 18.5 + 13.5 * (k % 3), 17.25 + 13.5 * (k // 3)
        i.lift(circle(x, y, 5.2 if color else 5.8, color or HONEY), dy=1, opacity=0.14)


def bin_(i, full):
    i.add('<ellipse cx="32" cy="57.5" rx="17" ry="3" fill="#000000" fill-opacity="0.16"/>')
    i.add('<ellipse cx="32" cy="15.5" rx="21" ry="5.5" fill="#7D776C"/>')
    if full:
        i.add(path("M15 16l3.5-7.5 7 1.5 4.5-5 6.5 3.5 6-2 2.5 5.5 4 4.5-6 5H22z", "#F7F4EE"),
              path("M18.5 8.5l7 1.5-2.5 6.5zM30 5l6.5 3.5-5 6zM42.5 6.5L45 12l-7 3.5z", "#DDD7CB"),
              path("M36.5 8.5L42.5 6.5 38 15.5 31.5 14.5z", "#FFD479"))
    i.add(path("M11 15.5c0 3 9.4 5.5 21 5.5s21-2.5 21-5.5l-4 37.6C48.7 56.3 41.2 58 32 58s-16.7-1.7-17-4.9z", i.linear(15, 58, "#EDEAE4", "#B4AEA3")))
    i.add(line("M20.5 27l2 24.5M32 28v24.5M43.5 27l-2 24.5", "#8E877B", 2.6, 'stroke-opacity="0.75"'),
          line("M11.5 15.5c0 3 9.2 5.2 20.5 5.2s20.5-2.2 20.5-5.2", "#FFFFFF", 1.6))


APPS["trash"] = lambda: (lambda i: (bin_(i, False), i)[1])(Icon())
APPS["trash-full"] = lambda: (lambda i: (bin_(i, True), i)[1])(Icon())


@app("generic-app", "paper")
def generic(i):
    i.add(rect(14, 13, 36, 35.5, 9, "none", 'stroke="#BFB9AD" stroke-width="2.4"'),
          path(half(32, 34, 9), "#CFC9BE"), rect(19.5, 36.5, 25, 2.8, 1.4, "#CFC9BE"))


# --- Files ---------------------------------------------------------------------
FILES = {}


def folder(glyph=None, tone=("#FFDB8C", "#F0A530", "#D98B17"), open_=False):
    def build():
        i = Icon()
        back, front = tone[2], i.linear(20, 54, tone[0], tone[1])
        i.add(path("M5 15.5A4.5 4.5 0 0 1 9.5 11h13.2a4.5 4.5 0 0 1 3.3 1.45l2.5 2.7a4.5 4.5 0 0 0 3.3 1.45H54.5A4.5 4.5 0 0 1 59 21.1V48.5a5 5 0 0 1-5 5H10a5 5 0 0 1-5-5z", back))
        if open_:
            i.add(rect(11, 19, 42, 20, 2, "#FFFFFF"), rect(11, 27, 42, 12, 0, "#E8E3D8"),
                  path("M10.7 28.5H60a2.5 2.5 0 0 1 2.4 3.2L56.7 51a4 4 0 0 1-3.8 2.8H8.5A3.5 3.5 0 0 1 5 50.3l2.2-19.2a3.6 3.6 0 0 1 3.5-2.6z", front),
                  line("M10.7 29.1H60", "#FFFFFF", 1, 'stroke-opacity="0.55"'))
        else:
            i.add(rect(8.5, 18.5, 47, 12, 2, "#FFFFFF", 'fill-opacity="0.85"'),
                  path("M5 26a4 4 0 0 1 4-4h46a4 4 0 0 1 4 4v23a5 5 0 0 1-5 5H10a5 5 0 0 1-5-5z", front),
                  line("M6 25.5a3 3 0 0 1 3-3h46a3 3 0 0 1 3 3", "#FFFFFF", 1, 'stroke-opacity="0.6"'))
        for part in glyph or []:
            i.add(part)
        return i
    return build


BROWN = "#8A5206"


def mark(d, width=2.8):
    return line(d, BROWN, width, 'stroke-opacity="0.78"')


FILES["folder"] = folder()
FILES["folder-open"] = folder(open_=True)
FILES["folder-documents"] = folder([mark("M25 29.5h9.5l5 5v11h-14.5zM29 38h6.5M29 42h6.5", 2.4)])
FILES["folder-downloads"] = folder([mark("M32 29.5v12M26.5 36.5l5.5 5.5 5.5-5.5M24.5 47h15")])
FILES["folder-pictures"] = folder([mark("M23 30.5h18v15.5H23zM23.5 43.5l5.5-5 3.5 3 3-3 5 4.5", 2.4), circle(28.3, 34.8, 1.5, BROWN, 'fill-opacity="0.78"')])
FILES["folder-music"] = folder([mark("M28 44v-12l10.5-2v11.5", 2.6), circle(25.7, 44, 2.7, BROWN, 'fill-opacity="0.78"'), circle(36.2, 41.5, 2.7, BROWN, 'fill-opacity="0.78"')])
FILES["folder-desktop"] = folder([mark("M22.5 30.5h19v12h-19zM32 42.5v4M27.5 47h9", 2.4)])
FILES["folder-home"] = folder([mark("M23 38l9-8 9 8M25.5 36.5V46.5h13V36.5", 2.6)])
FILES["folder-apps"] = folder([mark("M24.5 30.5h5.5v5.5h-5.5zM24.5 40.5h5.5v5.5h-5.5zM34.5 40.5h5.5v5.5h-5.5zM37.25 30a3.25 3.25 0 1 1 0 6.5 3.25 3.25 0 1 1 0-6.5z", 2.4)])
FILES["folder-system"] = folder([
    path(cog(32, 38.5, 9, 6.6, 8), "none", 'stroke="#3A3631" stroke-opacity="0.8" stroke-width="2.4" stroke-linejoin="round"'),
    circle(32, 38.5, 2.6, "#3A3631", 'fill-opacity="0.8"')], ("#DDD8CE", "#B3AC9F", "#8E877B"))


def page(draw=None, band=None):
    """A sheet with a folded corner; `band` colours a label at the bottom."""
    def build():
        i = Icon()
        i.add(path("M16 5.5h21.5L52 20v36a4 4 0 0 1-4 4H16a4 4 0 0 1-4-4V9.5a4 4 0 0 1 4-4z", "#000000", 'fill-opacity="0.12"'),
              path("M16 4h21.5L52 18.5V54.5a4 4 0 0 1-4 4H16a4 4 0 0 1-4-4V8a4 4 0 0 1 4-4z", i.linear(4, 58, "#FFFFFF", "#EFECE6"), 'stroke="#B9B3A8" stroke-width="1"'),
              path("M37.5 4L52 18.5H41.5a4 4 0 0 1-4-4z", "#D8D3C9"))
        if draw:
            draw(i)
        return i
    return build


def rows(i, color="#BDB7AB", y0=26, count=4, x=19):
    for k in range(count):
        i.add(rect(x, y0 + 6.5 * k, (26, 22, 26, 15)[k % 4], 2.6, 1.3, color))


FILES["document"] = page(lambda i: rows(i) or i.add(rect(19, 14, 12, 5, 1.5, "#2C93A8")))
FILES["text"] = page(lambda i: rows(i, "#8F897E", 25, 5))
FILES["code"] = page(lambda i: i.add(line("M26 29l-7 7.5 7 7.5M38 29l7 7.5-7 7.5", "#0C6379", 3.4), line("M34 27l-4 19", "#E58A12", 3.2)))
FILES["config"] = page(lambda i: i.add(path(cog(32, 37, 11.5, 8.6, 8), "#6B665C", 'stroke="#6B665C" stroke-width="1.6" stroke-linejoin="round"'), circle(32, 37, 4.2, "#F6F4EF")))
FILES["unknown"] = page(lambda i: i.add(line("M26 31.5a6 6 0 1 1 9.3 5c-2.1 1.4-3.3 2.5-3.3 4.9", "#9A9488", 3.6), circle(32, 47.3, 2.3, "#9A9488")))
FILES["audio"] = page(lambda i: i.add(line("M27.5 46V28.5l13-2.7V43", "#BF3A5C", 3.2), circle(24, 46, 4, "#BF3A5C"), circle(37, 43, 4, "#BF3A5C")))
FILES["executable"] = page(lambda i: i.add(rect(17.5, 25, 29, 22, 4, "#322F2B"), line("M22.5 31.5l4.5 4-4.5 4", AMBER, 2.6), rect(30, 39.7, 9, 2.4, 1.2, CREAM)))


def picture(i):
    i.add(rect(17.5, 24, 29, 23, 2.5, i.linear(24, 40, "#8CC7D8", "#F7DDB0")), circle(32, 37, 5, "#FFF1CC"),
          path("M17.5 40.5c5-5.5 9-5 13-2s9 3 16-2.5v8.5a2.5 2.5 0 0 1-2.5 2.5H20a2.5 2.5 0 0 1-2.5-2.5z", "#0C6379"))


def movie(i):
    i.add(rect(17, 25, 30, 22, 3, "#3A3052"))
    for k in range(4):
        i.add(rect(19.7 + 7 * k, 27, 3.6, 2.8, 0.9, "#BDB2E2"), rect(19.7 + 7 * k, 42.2, 3.6, 2.8, 0.9, "#BDB2E2"))
    i.add(path("M29 31.8v8.4l7-4.2z", CREAM, 'stroke="%s" stroke-width="1.4" stroke-linejoin="round"' % CREAM))


def zipped(i):
    for k in range(7):
        i.add(rect(27.5 if k % 2 else 31.5, 7 + 4.3 * k, 5, 2.7, 0.8, "#A9660B"))
    i.add(rect(26.5, 38, 11, 13, 3, "#EB9A1E"), rect(30, 44.5, 4, 3.6, 1.2, "#5E3903"))


FILES["image"], FILES["video"], FILES["archive"] = page(picture), page(movie), page(zipped)


def package_():
    i = Icon()
    i.add(path("M32 5.5L56.5 18v28.5L32 60 7.5 46.5V18z", "#000000", 'fill-opacity="0.12"'),
          path("M32 4L56.5 16.5 32 29.5 7.5 16.5z", "#FFD98A", 'stroke="#FFD98A" stroke-width="1.5" stroke-linejoin="round"'),
          path("M7.5 16.5L32 29.5V58.5L7.5 45z", i.linear(16, 58, "#EDA32F", "#D58712"), 'stroke="#DB8E18" stroke-width="1.5" stroke-linejoin="round"'),
          path("M56.5 16.5L32 29.5V58.5L56.5 45z", i.linear(16, 58, "#D08213", "#AE680A"), 'stroke="#B5700E" stroke-width="1.5" stroke-linejoin="round"'),
          path("M19 10.6L43.8 23.25V33.5l5-2.7V20.6L24.2 8z", "#FFF6DF", 'fill-opacity="0.9"'))
    return i


def drive(kind):
    def build():
        i = Icon()
        i.add(path("M14 13h36a5 5 0 0 1 4.9 4L59.5 40v11a5 5 0 0 1-5 5h-45a5 5 0 0 1-5-5V40L9.1 17A5 5 0 0 1 14 13z", "#000000", 'fill-opacity="0.14"'),
              path("M14 11h36a5 5 0 0 1 4.9 4L59.5 39H4.5L9.1 15A5 5 0 0 1 14 11z", i.linear(11, 39, "#F6F4F0", "#D6D1C8")),
              path("M4.5 38h55v11.5a5 5 0 0 1-5 5h-45a5 5 0 0 1-5-5z", i.linear(38, 55, "#B9B3A8", "#958E82")),
              line("M5 38.5h54", "#FFFFFF", 1, 'stroke-opacity="0.8"'), circle(51, 46.3, 2.3, "#4DAA6A"), rect(11, 45, 20, 2.6, 1.3, "#6B665C"))
        if kind == "system":
            i.add(path(half(32, 30, 8), "#EFA21F"), rect(21, 31.8, 22, 2.2, 1.1, "#0C6379"))
        return i
    return build


def external():
    i = Icon()
    i.add(rect(12, 6, 40, 54, 7, "#000000", 'fill-opacity="0.14"'), rect(12, 4, 40, 54, 7, i.linear(4, 58, "#3FA0B4", "#0C6379")),
          rect(12.5, 4.5, 39, 53, 6.5, "none", 'stroke="#FFFFFF" stroke-opacity="0.3" stroke-width="1"'),
          line("M32 41V17M27 22l5-5 5 5M32 35.5l-8-4.5v-5M32 31l8-4v-4.5", "#E6F5F8", 2.8),
          circle(32, 43, 3.2, "#E6F5F8"), circle(44.5, 51, 2, "#FFB938"))
    return i


def disk_image():
    i = Icon()
    i.add(circle(32, 33, 26, "#000000", 'fill-opacity="0.14"'), circle(32, 31.5, 26, i.linear(6, 58, "#F7F5F1", "#CFC9BF")),
          circle(32, 31.5, 25.5, "none", 'stroke="#A8A195" stroke-width="1"'),
          path("M32 31.5L14 13.5a25.5 25.5 0 0 1 11-6.5z", "#FFB938", 'fill-opacity="0.55"'),
          path("M32 31.5L50 49.5a25.5 25.5 0 0 1-11 6.5z", "#2C93A8", 'fill-opacity="0.45"'),
          circle(32, 31.5, 9.5, "#E6E2DA", 'stroke="#A8A195" stroke-width="1"'), circle(32, 31.5, 3.6, "#8E877B"))
    return i


def network_place():
    i = Icon()
    i.add(circle(32, 31.5, 24, "#000000", 'fill-opacity="0.14"'), circle(32, 30, 24, i.linear(6, 54, "#3FA0B4", "#0C5B70")),
          line("M8.5 30h47M32 6.5c7 6.5 10.3 14.3 10.3 23.5S39 47 32 53.5C25 47 21.7 39.2 21.7 30S25 13 32 6.5zM12 17.5h40M12 42.5h40", "#D5EEF3", 2.2),
          rect(17, 50, 30, 10, 3, "#322F2B"), circle(23, 55, 1.8, AMBER), rect(29, 54, 13, 2, 1, "#8E877B"))
    return i


def symlink():
    """An overlay: drawn over the lower left corner of another icon, same box."""
    i = Icon()
    i.add(rect(4, 37, 23, 23, 7, "#000000", 'fill-opacity="0.2"'), rect(4, 35.5, 23, 23, 7, CREAM),
          rect(4.5, 36, 22, 22, 6.5, "none", 'stroke="#A8A195" stroke-width="1"'),
          line("M10 53.5c0-6 3.5-8.5 10-8.5M16 40.7l4.3 4.3-4.3 4.3", "#0C6379", 2.8))
    return i


FILES.update({"package": package_, "disk": drive("system"), "disk-external": external, "disk-image": disk_image,
              "network-place": network_place, "symlink": symlink})


# --- Logo ------------------------------------------------------------------------
def logo(mono=False):
    """A disc of light above the curve of the horizon."""
    i = Icon()
    sun = "M6.49 37A26 26 0 1 1 57.51 37 56 56 0 0 0 6.49 37z"
    earth = "M7.84 41.6A56 56 0 0 1 56.16 41.6 26 26 0 0 1 7.84 41.6z"
    if mono:
        return i.add(path(sun, "currentColor"), path(earth, "currentColor"))
    return i.add(path(sun, i.linear(6, 38, "#FFCF5C", "#F0921E")), path(earth, i.linear(36, 58, "#2B9CB2", "#0D6176")))


def write(name, icon):
    target = os.path.join(OUT, name + ".svg")
    os.makedirs(os.path.dirname(target), exist_ok=True)
    with open(target, "w", newline="\n") as out:
        out.write(icon.text())


def main():
    for name, build in APPS.items():
        write("apps/" + name, build())
    for name, build in FILES.items():
        write("files/" + name, build())
    write("logo", logo())
    write("logo-mono", logo(mono=True))
    print("%d applications, %d files" % (len(APPS), len(FILES)))


if __name__ == "__main__":
    main()
