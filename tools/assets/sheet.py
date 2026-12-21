#!/usr/bin/env python3
"""Write an HTML contact sheet of SVG icons: sheet.py <symbols|apps|files|cursors> out.html"""
import os
import sys

ICONS = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "assets", "dist"))


def svg(path, size, color=None):
    text = open(path).read().strip().replace("<svg ", '<svg style="width:%dpx;height:%dpx%s" ' % (
        size, size, ";color:" + color if color else ""), 1)
    # Inlined documents share one id space.
    prefix = os.path.basename(path)[:-4] + "-%d-" % size
    return text.replace('id="', 'id="' + prefix).replace("url(#", "url(#" + prefix).replace(
        'href="#', 'href="#' + prefix)


def main():
    kind, output = sys.argv[1:3]
    folder = os.path.join(ICONS, "Cursors" if kind.startswith("cursors") else "Icons/" + kind)
    if kind.startswith("cursors"):
        folder = os.path.join(folder, sys.argv[3])
    names = sorted(n[:-4] for n in os.listdir(folder) if n.endswith(".svg"))
    sizes, cell = {"symbols": ([20, 40], 92), "apps": ([96, 32, 16], 150),
                   "files": ([80, 32, 16], 140), "cursors": ([32, 64], 124)}[kind]
    html = ["<style>@font-face{font-family:Inter;src:url(%s/Fonts/Inter-Regular.ttf)}" % ICONS,
            "body{margin:20px;font:9.5px Inter;background:#f5f4f2;color:#26231f}",
            ".g{display:flex;flex-wrap:wrap}.c{width:%dpx;text-align:center;margin:7px 0}" % cell,
            ".c svg{margin:0 4px;vertical-align:middle}.c div{margin-top:7px;color:#6b665e}",
            ".d{background:#232220;color:#f0eeea;margin:14px -20px -20px;padding:14px 20px 20px}.d .c div{color:#a39d93}</style>"]
    groups = [("g", names)]
    if kind != "symbols":
        groups.append(("g d", names))
    for style, members in groups:
        html.append('<div class="%s">' % style)
        for name in members:
            path = os.path.join(folder, name + ".svg")
            shown = "".join(svg(path, s) for s in sizes)
            html.append('<div class="c">%s<div>%s</div></div>' % (shown, name))
        html.append("</div>")
    with open(output, "w") as out:
        out.write("\n".join(html))


if __name__ == "__main__":
    main()
