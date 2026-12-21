#!/usr/bin/env python3
"""The gallery under the real window server, headless: every page in both themes,
menus, keyboard, drag and drop, scrolling.  Pictures: tests/out/controls/server-*.png

    make -f tests/host/windowserver/native.mk && make -f tests/host/controls/native.mk
    python3 tests/host/controls/scenario.py
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
sys.path.insert(0, ROOT)
from tests.harness import luma  # noqa: E402

OUT = os.path.join(ROOT, "tests", "out", "controls")
PAGES = ["buttons", "choices", "values", "text", "lists", "table", "tree", "icons", "editor", "layout"]
failures = []


def check(what, ok):
    print("  %-52s %s" % (what, "ok" if ok else "FAILED"))
    if not ok:
        failures.append(what)


def page(server, w, name):
    server.click(w.x + 90, w.y + 38 + 8 + 14 + 28 * PAGES.index(name))
    server.wait(0.05)


def shot(server, name, cursor=True):
    path = os.path.join(OUT, "server-%s.png" % name)
    server.screenshot(path, cursor=cursor)
    return luma.Image(path)


def differs(a, b, x, y, w, h):
    return any(a.pixel(i, j) != b.pixel(i, j) for i in range(int(x), int(x + w), 2) for j in range(int(y), int(y + h), 2))


def run(mode):
    dark = mode == "dark"
    with luma.Server(size=(1000, 700), prefs={"appearance": {"mode": mode}}) as server:
        server.spawn([os.path.join(ROOT, "build", "host", "native", "gallery")])
        w = server.wait_window(title="Controls")
        server.wait_idle()
        for name in PAGES:
            page(server, w, name)
            server.move(w.x + 420, w.y + 15)
            server.wait(0.4)
            shot(server, "%s-%s" % (name, mode))
        if dark:
            return

        # A menu of a pop-up button, chosen with the keyboard.
        page(server, w, "choices")
        before = shot(server, "menu-before")
        server.click(w.x + 250, w.y + 425)
        server.wait(0.4)
        shot(server, "menu-open")
        check("the menu is a window of its own", any(x.kind == "popup" for x in server.windows()))
        server.key("down")
        server.key("down")
        server.key("enter")
        server.wait(0.4)
        server.move(w.x + 420, w.y + 15)
        server.wait(0.3)
        after = shot(server, "menu-after")
        check("the menu is gone", not any(x.kind == "popup" for x in server.windows()))
        check("the button shows the choice", differs(before, after, w.x + 215, w.y + 412, 60, 24))

        # Text: type, select a word, move it with the mouse.
        page(server, w, "text")
        server.click(w.x + 600, w.y + 490)
        server.chord("ctrl", "end")
        server.type("\nmoved word")
        server.wait(0.3)
        typed = shot(server, "text-typed", cursor=False)
        server.click(w.x + 230, w.y + 398, count=2)
        server.wait(0.6)
        server.drag((w.x + 230, w.y + 398), (w.x + 330, w.y + 398), steps=10, pause=0.02)
        server.wait(0.5)
        moved = shot(server, "text-moved", cursor=False)
        check("dragged text arrives", differs(typed, moved, w.x + 215, w.y + 390, 150, 16))
        server.chord("ctrl", "z")
        server.key("up")                        # no selection any more
        server.chord("ctrl", "end")
        server.wait(0.3)
        undone = shot(server, "text-undone", cursor=False)
        check("undo puts it back", not differs(typed, undone, w.x + 215, w.y + 385, 300, 26))

        # Scrolling 100000 rows.
        page(server, w, "table")
        server.click(w.x + 400, w.y + 200)
        server.wait_idle()
        server.stats(reset=True)
        for _ in range(40):
            server.scroll(-3)
            server.wait(0.016)
        server.wait_idle()
        stats = server.stats()
        print("  scrolling the table: %d frames, composed in %.1f ms (95 %%: %.1f ms)"
              % (stats["frames"], stats["median_ms"], stats["p95_ms"]))
        check("every step was shown", stats["frames"] >= 20)
        server.key("end")
        server.wait(1.2)
        shot(server, "table-end")

        # A drag of a file out of the list: the server shows its picture.
        page(server, w, "lists")
        server.drag((w.x + 280, w.y + 120), (w.x + 560, w.y + 300), hold=True, steps=12, pause=0.02)
        server.wait(0.2)
        shot(server, "drag")
        server.up()
        server.wait(0.5)
        server.verify()                         # raises when a full redraw differs


def main():
    os.makedirs(OUT, exist_ok=True)
    for mode in ("light", "dark"):
        print(mode)
        run(mode)
    if failures:
        print("%d checks failed" % len(failures))
        return 1
    print("all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
