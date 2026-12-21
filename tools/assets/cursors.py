#!/usr/bin/env python3
"""Generate the pointer themes in assets/dist/Cursors.

`Luma` is ink with a light outline, `Luma Light` the reverse; both have a faint
drop so they stay visible on any background.  Everything is drawn in a 32x32 box
at 100% scale; hot spots are in cursors.json in the same coordinates.
"""
import json
import math
import os

from symbols import fmt, polar

OUT = os.path.join(os.path.dirname(__file__), "..", "..", "assets", "dist", "Cursors")
THEMES = {"Luma": ("luma", "#26231F", "#FFFFFF"), "Luma Light": ("luma-light", "#FFFFFF", "#26231F")}
AMBER, WAIT_FRAMES, RED = "#F5A524", 12, "#D8433B"


class Cursor:
    """Shapes are ("fill", d) or ("line", d, width); the outline surrounds all."""

    def __init__(self, hotspot, *shapes, detail=(), extra=""):
        self.hotspot, self.shapes, self.detail, self.extra = hotspot, shapes, detail, extra

    def layer(self, color, grow):
        out = []
        for shape in self.shapes:
            width = (shape[2] if shape[0] == "line" else 0) + 2 * grow
            fill = color if shape[0] == "fill" else "none"
            stroke = ' stroke="%s" stroke-width="%s"' % (color, fmt(width)) if width else ""
            out.append('<path d="%s" fill="%s"%s/>' % (shape[1], fill, stroke))
        return "".join(out)

    def text(self, body, outline):
        group = '<g stroke-linecap="round" stroke-linejoin="round"%s>%s</g>'
        parts = [group % (' transform="translate(0 1)" opacity="0.22"', self.layer("#000000", 1.6)),
                 group % ("", self.layer(outline, 1.3)), group % ("", self.layer(body, 0))]
        if self.detail:
            parts.append(group % ("", "".join(
                '<path d="%s" fill="none" stroke="%s" stroke-width="%s"/>' % (d, outline, fmt(w)) for d, w in self.detail)))
        return ('<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32">\n  %s\n</svg>\n'
                % "\n  ".join(parts + ([self.extra.replace("BODY", body).replace("OUTLINE", outline)] if self.extra else [])))


def arrow_pair(angle, length=9.5):
    """A line with a head at both ends through the centre."""
    a = math.radians(angle)
    c, s = math.cos(a), math.sin(a)

    def at(u, v):
        return "%s %s" % (fmt(16 + u * c - v * s), fmt(16 + u * s + v * c))
    heads = "".join("M%sL%sL%sz" % (at(k * length, 0), at(k * (length - 5), 4.3), at(k * (length - 5), -4.3)) for k in (1, -1))
    return [("fill", heads), ("line", "M%sL%s" % (at(length - 5, 0), at(5 - length, 0)), 2.2)]


def hand(fingers, thumb, palm, creases):
    shapes = [("line", d, w) for d, w in fingers] + [("line", thumb, 4)] + [("fill", palm)]
    return shapes, [(d, 1.1) for d in creases]


POINT = hand([("M13.6 17V6.4", 4.3), ("M18 17V13.2", 4), ("M21.9 18V14.2", 3.8), ("M25.4 19V15.8", 3.4)],
             "M12.6 20.8L8.2 16.6", "M11.45 17h15.65v3.4c0 4.8-2.6 7.9-7 7.9h-1.6c-3 0-4.9-1.3-6.4-3.8l-3.6-5.6z",
             ["M15.9 15.6v3.6M19.95 15.8v3.4M23.75 16.6v2.8"])
OPEN = hand([("M12.4 17V8.6", 3.9), ("M16.4 17V6.6", 3.9), ("M20.4 17V7.8", 3.9), ("M24.2 18V11.2", 3.6)],
            "M11.6 20.6L7.2 16.4", "M10.45 17h15.55v3.4c0 4.8-2.6 7.9-7 7.9h-1.6c-3 0-4.9-1.3-6.4-3.8l-3.4-5.4z",
            ["M14.4 9.6v6.8M18.4 9v7.4M22.3 11.2v5.2"])
FIST = hand([("M12.4 17V13.8", 3.9), ("M16.4 17V12.8", 3.9), ("M20.4 17V13.2", 3.9), ("M24.2 18V14.6", 3.6)],
            "M11.6 21L9 19", "M10.45 17h15.55v3.4c0 4.8-2.6 7.9-7 7.9h-1.6c-3 0-4.9-1.3-6.4-3.8l-3-4.6z",
            ["M14.4 14.2v3M18.4 14v3.2M22.3 14.8v2.6"])


def wait(frame):
    """The light goes round: a half disc of amber turning in a dark disc."""
    angle = 360 * frame / WAIT_FRAMES - 180
    x0, y0 = polar(16, 16, 6.6, angle)
    x1, y1 = polar(16, 16, 6.6, angle + 180)
    lit = '<path d="M%s %sA6.6 6.6 0 0 1 %s %sz" fill="%s"/>' % (fmt(x0), fmt(y0), fmt(x1), fmt(y1), AMBER)
    ring = '<circle cx="16" cy="16" r="6.6" fill="none" stroke="OUTLINE" stroke-width="1" stroke-opacity="0.35"/>'
    return Cursor((16, 16), ("fill", "M6.5 16a9.5 9.5 0 1 1 19 0 9.5 9.5 0 1 1-19 0z"), extra=ring + lit)


CURSORS = {
    "arrow": Cursor((7, 4), ("fill", "M7.6 4.9L23.4 15.2a.8.8 0 0 1-.25 1.45L16.4 18a1.6 1.6 0 0 0-1 .7l-3.7 5.9a.8.8 0 0 1-1.45-.25L6.4 5.7A.8.8 0 0 1 7.6 4.9z")),
    "text": Cursor((16, 16), ("line", "M16 8.5v15", 1.9), ("line", "M12.6 6.4c1.8 0 3.4.7 3.4 2.1 0-1.4 1.6-2.1 3.4-2.1M12.6 25.6c1.8 0 3.4-.7 3.4-2.1 0 1.4 1.6 2.1 3.4 2.1", 1.9)),
    "hand": Cursor((13, 5), *POINT[0], detail=POINT[1]),
    "grab": Cursor((16, 16), *OPEN[0], detail=OPEN[1]),
    "grabbing": Cursor((16, 16), *FIST[0], detail=FIST[1]),
    "move": Cursor((16, 16), *arrow_pair(0, 11), *arrow_pair(90, 11)),
    "resize-ns": Cursor((16, 16), *arrow_pair(90)),
    "resize-ew": Cursor((16, 16), *arrow_pair(0)),
    "resize-nesw": Cursor((16, 16), *arrow_pair(-45)),
    "resize-nwse": Cursor((16, 16), *arrow_pair(45)),
    "crosshair": Cursor((16, 16), ("line", "M16 5.5v7M16 19.5v7M5.5 16h7M19.5 16h7", 1.8), ("line", "M16 16h.01", 2)),
    "not-allowed": Cursor((16, 16), ("fill", "M6.5 16a9.5 9.5 0 1 1 19 0 9.5 9.5 0 1 1-19 0z"),
                          extra='<circle cx="16" cy="16" r="6.1" fill="none" stroke="%s" stroke-width="2.8"/>'
                                '<path d="M11.7 11.7l8.6 8.6" fill="none" stroke="%s" stroke-width="2.8"/>' % (RED, RED)),
}


def main():
    names = {}
    for frame in range(WAIT_FRAMES):
        CURSORS["wait-%02d" % frame] = wait(frame)
    for title, (folder, body, outline) in THEMES.items():
        target = os.path.join(OUT, folder)
        os.makedirs(target, exist_ok=True)
        for name, cursor in CURSORS.items():
            with open(os.path.join(target, name + ".svg"), "w", newline="\n") as out:
                out.write(cursor.text(body, outline))
    for name, cursor in CURSORS.items():
        if name.startswith("wait-"):
            entry = names.setdefault("wait", {"hotspot": list(cursor.hotspot), "interval_ms": 70, "frames": []})
            entry["frames"].append(name + ".svg")
        else:
            names[name] = {"hotspot": list(cursor.hotspot), "frames": [name + ".svg"]}
    index = {"size": 32, "default": "Luma", "themes": {t: {"directory": v[0]} for t, v in THEMES.items()}, "cursors": names}
    with open(os.path.join(OUT, "cursors.json"), "w", newline="\n") as out:
        json.dump(index, out, indent=2)
        out.write("\n")
    print("%d cursor images in %d themes" % (len(CURSORS), len(THEMES)))


if __name__ == "__main__":
    main()
