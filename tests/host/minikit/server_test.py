"""The example application against the real window server, headless.

    python3 tests/host/minikit/server_test.py [-v] [Test.name]      (from the root)

Pictures go to tests/out/minikit/server-*.png.
"""

import os
import subprocess
import sys
import time
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
sys.path.insert(0, ROOT)
from tests.harness import luma  # noqa: E402

NATIVE = os.path.join(ROOT, "build", "host", "native")
OUT = os.path.join(ROOT, "tests", "out", "minikit")


def build():
    subprocess.run(["make", "-s", "-j2", "-f", "tests/host/minikit/native.mk"], cwd=ROOT, check=True)
    luma.build()


def cpu_seconds(pid):
    with open("/proc/%d/stat" % pid) as f:
        fields = f.read().rsplit(")", 1)[1].split()
    return (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK")


class Scenario(unittest.TestCase):
    prefs = {}

    def setUp(self):
        self.server = luma.Server(size=(1280, 800), prefs=self.prefs).start()
        self.addCleanup(self.stop)

    def stop(self):
        if self.server.process.poll() is not None:
            self.server._socket.close()
            self.server._file = None        # test_server_dies: nobody to say goodbye to
        self.server.close()

    def hello(self, *args):
        documents = os.path.join(self.server.home, "Documents")
        os.makedirs(documents, exist_ok=True)
        app = self.server.spawn([os.path.join(NATIVE, "hello"), *args], stderr=subprocess.PIPE)
        self.addCleanup(app.stderr.close)
        window = self.server.wait_window(title="Guest book" if not args else os.path.basename(args[0]))
        self.settle()
        return app, window

    def settle(self, seconds=0.25):
        self.server.wait(seconds)
        self.server.wait_idle()

    def pull(self, start, end):
        """Like a hand: the button is down for a moment before the pointer moves.
        The program needs that time to ask the server for a move or a resize."""
        self.server.move(*start)
        self.server.down()
        self.server.wait(0.1)
        for i in range(1, 11):
            self.server.move(*(a + (b - a) * i // 10 for a, b in zip(start, end)))
            self.server.wait(0.05)
        self.server.up()

    def shot(self, name):
        return self.server.screenshot(os.path.join(OUT, "server-%s.png" % name), cursor=False)

    def current(self, window):
        return next(w for w in self.server.windows() if w.id == window.id)


class Hello(Scenario):
    def test_document(self):
        server = self.server
        server.demo("desktop", token="shell")
        server.wait(0.3)
        app, window = self.hello()
        self.assertEqual((window.w, window.h), (420, 440))
        self.assertIn("focused", window.state)
        server.type("Ada\nGrace\nBarbara\n")
        self.settle()
        picture = luma.Image(self.shot("window"))
        # Three rows and the status line were drawn, not only the first frame.
        rows = [picture.average(window.x + 40, window.y + 98 + 28 * i, 60, 14) for i in range(3)]
        for row in rows:
            self.assertLess(sum(row), 740)
        # A context menu on the second row, with the keyboard.
        server.click(window.x + 60, window.y + 38 + 52 + 4 + 28 + 14, button=2)
        self.settle()
        menu = server.find(kind="popup")
        self.assertIsNotNone(menu)
        self.shot("menu")
        server.key("down")
        server.key("enter")
        self.settle(0.4)
        self.assertIsNone(server.find(kind="popup"))
        # Closing asks; Escape stays, "Save" opens the panel.
        server.chord("ctrl", "w")
        self.settle(0.4)
        alert = server.wait_window(kind="dialog")
        self.shot("alert")
        self.assertIn("blocked", self.current(window).state)
        # Centred over its parent.
        self.assertAlmostEqual(alert.center[0], window.center[0], delta=2)
        server.key("esc")
        server.wait_gone(alert.id)
        server.chord("ctrl", "s")
        server.wait_window(title="Save as")
        self.settle(0.4)
        self.shot("save-panel")
        server.type("party\n")
        server.wait_window(title="party.guests")
        with open(os.path.join(server.home, "Documents", "party.guests")) as f:
            self.assertEqual(f.read(), "Ada\nBarbara\n")
        server.verify()
        server.chord("ctrl", "w")
        self.assertEqual(app.wait(timeout=5), 0)
        self.assertEqual(app.stderr.read(), b"")

    def test_window_management(self):
        server = self.server
        app, window = self.hello()
        # The title bar moves the window; a corner resizes it; text stays sharp.
        self.pull((window.x + 210, window.y + 15), (window.x + 310, window.y + 65))
        self.settle()
        moved = self.current(window)
        self.assertEqual((moved.x - window.x, moved.y - window.y), (100, 50))
        self.pull((moved.x + moved.w - 1, moved.y + moved.h - 1), (moved.x + moved.w + 79, moved.y + moved.h + 39))
        self.settle()
        bigger = self.current(window)
        self.assertEqual((bigger.w - moved.w, bigger.h - moved.h), (80, 40))
        # Not below the minimum.
        self.pull((bigger.x + bigger.w - 1, bigger.y + bigger.h - 1), (bigger.x + 20, bigger.y + 20))
        self.settle()
        small = self.current(window)
        self.assertEqual((small.w, small.h), (320, 280))
        server.verify()
        # A double click zooms, another one restores.
        server.click(small.x + 160, small.y + 15, count=2)
        self.settle(0.6)
        self.assertIn("zoomed", self.current(window).state)
        self.shot("zoomed")
        server.click(640, self.current(window).y + 15, count=2)
        self.settle(0.6)
        self.assertEqual(self.current(window).rect, small.rect)
        # The lamps: minimise.
        server.click(small.x + 14 + 22 + 6, small.y + 19)
        self.settle(0.6)
        self.assertIn("minimized", self.current(window).state)

    def test_idle_uses_no_processor(self):
        app, window = self.hello()
        # The caret of the name field blinks for a while, then stays.
        self.server.click(window.x + 200, window.y + 300)
        self.settle(1.0)
        before = cpu_seconds(app.pid)
        time.sleep(3)
        self.assertLessEqual(cpu_seconds(app.pid) - before, 0.05)

    def test_theme_and_scale_follow(self):
        server = self.server
        app, window = self.hello()
        server.type("Ada\n")
        server.pref("appearance", "mode", "dark")
        self.settle(0.5)
        picture = luma.Image(self.shot("dark"))
        self.assertLess(sum(picture.pixel(window.x + 200, window.y + 300)), 150)
        server.pref("display", "scale", 1.5)
        self.settle(0.6)
        now = self.current(window)
        self.assertEqual((now.w, now.h), (630, 660))
        self.shot("dark-150")
        server.verify()

    def test_server_dies(self):
        app, window = self.hello()
        self.server.process.kill()
        self.assertEqual(app.wait(timeout=5), 1)
        self.assertIn(b"window server", app.stderr.read())

    def test_no_server(self):
        env = self.server.environment()
        env["LUMA_DISPLAY"] = os.path.join(self.server.dir, "nobody")
        result = subprocess.run([os.path.join(NATIVE, "hello")], env=env, capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 1)
        self.assertIn(b"cannot connect to the window server", result.stderr)

    def test_opens_files(self):
        path = os.path.join(self.server.dir, "friends.guests")
        with open(path, "w") as f:
            f.write("Olena\nMax\n")
        app, window = self.hello(path)
        self.settle()
        self.shot("opened")
        self.server.chord("ctrl", "q")
        self.assertEqual(app.wait(timeout=5), 0)


class Gallery(Scenario):
    def test_starts(self):
        self.server.spawn([os.path.join(NATIVE, "gallery")])
        window = self.server.wait_window(app="gallery")
        self.settle(0.6)
        self.shot("gallery")
        # Resizing redraws at a decent rate and leaves nothing behind.
        self.server.drag((window.x + window.w - 1, window.y + window.h - 1),
                         (window.x + window.w - 160, window.y + window.h - 100), steps=30, pause=0.01)
        self.settle()
        self.server.verify()
        self.shot("gallery-small")


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    build()
    unittest.main()
