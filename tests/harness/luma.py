"""Drive the Luma window server natively, without QEMU.

    from tests.harness import luma

    with luma.Server(size=(1280, 800)) as server:
        app = server.spawn([my_native_app])            # LUMA_DISPLAY, MINIOS_ROOT, HOME set
        window = server.wait_window(title="Editor")
        server.click(window.x + 100, window.y + 100)
        server.type("hello")
        server.wait_idle()
        server.screenshot("editor.png")

The server runs headless in a private directory that plays the MiniOS root
(MINIOS_ROOT); /System/Library points at assets/dist, so fonts, icons and cursors
are the real ones.  Everything goes through the control socket described in
docs/WINDOWSERVER.md.  Only the Python standard library is used.
"""

import json
import os
import shutil
import socket
import struct
import subprocess
import tempfile
import time
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
NATIVE = os.path.join(ROOT, "build", "host", "native")
RIGHT_SHELL, RIGHT_LOCK, RIGHT_CAPTURE = 1, 2, 4


class LumaError(Exception):
    pass


def build(targets=()):
    """Builds the native window server (and the demo client).  Returns its path."""
    command = ["make", "-s", "-j2", "-f", os.path.join("tests", "host", "windowserver", "native.mk")]
    result = subprocess.run(command + list(targets), cwd=ROOT, capture_output=True, text=True)
    if result.returncode != 0:
        raise LumaError("building the window server failed:\n" + result.stdout + result.stderr)
    return os.path.join(NATIVE, "windowserver")


class Window:
    """One entry of Server.windows(): what the server knows about a window."""

    def __init__(self, data):
        self.id = data["id"]                # global id
        self.client = data["client"]
        self.pid = data["pid"]
        self.app = data["app"]
        self.title = data["title"]
        self.kind = data["kind"]
        self.state = set(data["state"])     # focused minimized zoomed fullscreen snapped
        self.x, self.y, self.w, self.h = data["rect"]   # resizing visible blocked shown unmapped
        self.order = data["order"]          # 0 = top
        self.workspace = data["workspace"]

    @property
    def rect(self):
        return (self.x, self.y, self.w, self.h)

    @property
    def center(self):
        return (self.x + self.w // 2, self.y + self.h // 2)

    def __repr__(self):
        return "<Window %d %s %r %s %s>" % (self.id, self.app, self.title, self.rect, sorted(self.state))


class Server:
    def __init__(self, size=(1280, 800), directory=None, manual_clock=False, keep=False, prefs=None,
                 binary=None, log=None):
        """size: of the screen.  directory: where the private root goes (default: a
        new temporary directory, removed at the end unless keep).  manual_clock: time
        only moves with advance() and wait_idle(), which makes animations
        deterministic.  prefs: {"appearance": {"mode": "dark"}, ...} written before
        the start."""
        self.size = size
        self.manual_clock = manual_clock
        self.keep = keep or directory is not None
        self.prefs = prefs or {}
        self.binary = binary
        self.dir = directory
        self.log_path = log
        self.process = None
        self.children = []
        self._file = None
        self._socket = None

    # --- life cycle ----------------------------------------------------------
    def start(self):
        binary = self.binary or build()
        if self.dir is None:
            # Unix socket paths are short: stay near the top of the tree.
            base = os.environ.get("LUMA_TEST_TMP") or tempfile.gettempdir()
            self.dir = tempfile.mkdtemp(prefix="luma-", dir=base)
        os.makedirs(self.dir, exist_ok=True)
        self.root = os.path.join(self.dir, "root")
        self.home = os.path.join(self.dir, "home")
        for sub in ("Temporary/run", "System", "Library/Preferences"):
            os.makedirs(os.path.join(self.root, sub), exist_ok=True)
        os.makedirs(os.path.join(self.home, "Library", "Preferences"), exist_ok=True)
        library = os.path.join(self.root, "System", "Library")
        if not os.path.lexists(library):
            os.symlink(os.path.join(ROOT, "assets", "dist"), library)
        for domain, values in self.prefs.items():
            with open(os.path.join(self.home, "Library", "Preferences", domain + ".conf"), "w") as f:
                for key, value in values.items():
                    f.write("%s = %s\n" % (key, _pref_text(value)))
        self.socket_path = os.path.join(self.dir, "ws.sock")
        self.control_path = os.path.join(self.dir, "ctl.sock")
        self.tokens_path = os.path.join(self.dir, "tokens")
        if len(self.socket_path) > 100:
            raise LumaError("directory too deep for a socket: " + self.dir)
        command = [binary, "--headless", "%dx%d" % self.size, "--socket", self.socket_path,
                   "--tokens", self.tokens_path, "--control", self.control_path]
        if self.manual_clock:
            command.append("--manual-clock")
        self.log_path = self.log_path or os.path.join(self.dir, "windowserver.log")
        self._log = open(self.log_path, "w")
        self.process = subprocess.Popen(command, env=self.environment(), stdout=self._log,
                                        stderr=subprocess.STDOUT)
        deadline = time.time() + 10
        while True:
            if self.process.poll() is not None:
                raise LumaError("the window server exited: " + self.log())
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(self.control_path)
                break
            except OSError:
                s.close()
                if time.time() > deadline:
                    self.close()
                    raise LumaError("the window server did not start: " + self.log())
                time.sleep(0.02)
        self._socket = s
        self._file = s.makefile("rwb")
        return self

    def close(self):
        for child in self.children:
            _stop(child)
        self.children = []
        if self._file is not None:
            try:
                self.command("quit")
            except (LumaError, OSError):
                pass
            self._file.close()
            self._socket.close()
            self._file = self._socket = None
        if self.process is not None:
            _stop(self.process)
            self.process = None
            self._log.close()
        if self.dir and not self.keep:
            shutil.rmtree(self.dir, ignore_errors=True)

    def __enter__(self):
        return self.start()

    def __exit__(self, *exc):
        self.close()

    def log(self):
        try:
            with open(self.log_path) as f:
                return f.read()
        except OSError:
            return ""

    # --- clients ---------------------------------------------------------------
    def tokens(self):
        """{rights: 32 hex digits} as written by the server."""
        with open(self.tokens_path) as f:
            return {int(line.split()[0]): line.split()[1] for line in f if line.strip()}

    def environment(self, token=None, extra=None):
        """Environment for a client.  token: None, "shell" (luma: SHELL|CAPTURE),
        "login" (loginwindow: SHELL|LOCK), "capture", or the rights as a number."""
        env = dict(os.environ)
        env.update({"MINIOS_ROOT": self.root, "HOME": self.home,
                    "LUMA_DISPLAY": getattr(self, "socket_path", "")})
        env.pop("LUMA_TOKEN", None)
        if token is not None:
            rights = {"shell": RIGHT_SHELL | RIGHT_CAPTURE, "login": RIGHT_SHELL | RIGHT_LOCK,
                      "capture": RIGHT_CAPTURE}.get(token, token)
            env["LUMA_TOKEN"] = self.tokens()[rights]
        if extra:
            env.update(extra)
        return env

    def spawn(self, argv, token=None, env=None, **popen):
        """Starts a client program; it is stopped when the server is closed."""
        child = subprocess.Popen(argv, env=self.environment(token, env), **popen)
        self.children.append(child)
        return child

    def demo(self, *args, token=None):
        """Starts the demo client (tests/host/windowserver/demo): demo("window",
        "--title", "Notes") or demo("desktop", token="shell")."""
        return self.spawn([os.path.join(NATIVE, "luma-demo")] + [str(a) for a in args], token=token)

    # --- control socket ----------------------------------------------------------
    def command(self, line):
        """Sends one command; returns what follows "ok", raises LumaError otherwise."""
        if self._file is None:
            raise LumaError("the server is not running")
        self._file.write(line.encode("utf-8") + b"\n")
        self._file.flush()
        answer = self._file.readline().decode("utf-8").rstrip("\n")
        if answer == "ok":
            return ""
        if answer.startswith("ok "):
            return answer[3:]
        if not answer:
            raise LumaError("the window server went away during %r: %s" % (line, self.log()[-2000:]))
        raise LumaError("%s: %s" % (line.split(" ")[0], answer))

    # Pointer.
    def move(self, x, y):
        self.command("move %d %d" % (x, y))

    def down(self, button=1):
        self.command("down %d" % button)

    def up(self, button=1):
        self.command("up %d" % button)

    def click(self, x=None, y=None, button=1, count=1):
        if x is not None:
            self.move(x, y)
        self.command("click %d %d" % (button, count))

    def drag(self, start, end, steps=12, button=1, hold=False, pause=0.0):
        """Presses at start, moves to end in steps, releases (unless hold)."""
        self.move(*start)
        self.down(button)
        for i in range(1, steps + 1):
            self.move(start[0] + (end[0] - start[0]) * i // steps, start[1] + (end[1] - start[1]) * i // steps)
            if pause:
                self.wait(pause)
        if not hold:
            self.up(button)

    def scroll(self, vertical, horizontal=0):
        """Wheel clicks; positive vertical = away from the user (scroll up)."""
        self.command("scroll %g %g" % (vertical, horizontal))

    # Keyboard.
    def key(self, name, down=None):
        """key("a"), key("enter"), key("shift", True) ... key("shift", False)."""
        self.command("key %s%s" % (name, "" if down is None else (" down" if down else " up")))

    def chord(self, *names):
        """chord("ctrl", "alt", "right"): hold all but the last, tap the last."""
        for name in names[:-1]:
            self.key(name, True)
        self.key(names[-1])
        for name in reversed(names[:-1]):
            self.key(name, False)

    def type(self, text):
        """Types text in the active keyboard layout (\\n = Enter)."""
        self.command("type " + text.replace("\n", "\\n").replace("\t", "\\t"))

    # Results.
    def screenshot(self, path, cursor=True):
        os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
        self.command("screenshot %s%s" % (os.path.abspath(path), "" if cursor else " nocursor"))
        return path

    def windows(self):
        """All windows, top first."""
        return [Window(w) for w in json.loads(self.command("windows"))]

    def find(self, title=None, app=None, kind=None):
        for w in self.windows():
            if (title is None or w.title == title) and (app is None or w.app == app) and \
               (kind is None or w.kind == kind) and "unmapped" not in w.state:
                return w
        return None

    def wait_window(self, title=None, app=None, kind=None, timeout=10.0):
        """Waits until such a window is mapped and returns it."""
        deadline = time.time() + timeout
        while True:
            w = self.find(title, app, kind)
            if w is not None:
                return w
            if time.time() > deadline:
                raise LumaError("no window title=%r app=%r kind=%r; have %r" % (title, app, kind, self.windows()))
            self.wait(0.02)

    def wait_gone(self, window_id, timeout=10.0):
        deadline = time.time() + timeout
        while any(w.id == window_id and "unmapped" not in w.state for w in self.windows()):
            if time.time() > deadline:
                raise LumaError("window %d is still there" % window_id)
            self.wait(0.02)

    def wait(self, seconds):
        """Lets real time pass (and, with a manual clock, the same virtual time)."""
        if self.manual_clock:
            self.advance(int(seconds * 1000))
        time.sleep(seconds if not self.manual_clock else min(seconds, 0.01))

    def wait_idle(self, timeout_ms=5000):
        """Until nothing is pending: no damage, animation or unanswered resize."""
        self.command("wait-idle %d" % timeout_ms)

    def advance(self, ms):
        self.command("advance %d" % ms)

    def state(self):
        return json.loads(self.command("state"))

    def screen(self):
        """(width, height, work area rectangle)."""
        v = [int(n) for n in self.command("screen").split()]
        return v[0], v[1], tuple(v[2:6])

    def pointer(self):
        v = [int(n) for n in self.command("pointer").split()]
        return v[0], v[1]

    def stats(self, reset=False):
        """Composition times of the frames since the last reset, in milliseconds."""
        if reset:
            self.command("stats reset")
            return None
        return json.loads(self.command("stats"))

    def verify(self):
        """Raises unless a full recomposition equals what is on screen."""
        self.command("verify")

    def pref(self, domain, key, value):
        """Changes a preference as Settings would; the server follows at once."""
        self.command("pref %s %s %s" % (domain, key, _pref_text(value)))

    def mode(self, width, height):
        self.command("mode %d %d" % (width, height))
        self.size = (width, height)


def _pref_text(value):
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, (list, tuple)):
        return ",".join(str(v) for v in value)
    return str(value)


def _stop(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=3)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


class Image:
    """A PNG (8-bit RGB or RGBA, as the server writes them) for pixel checks."""

    def __init__(self, path):
        with open(path, "rb") as f:
            data = f.read()
        if data[:8] != b"\x89PNG\r\n\x1a\n":
            raise LumaError(path + " is not a PNG file")
        pos, idat = 8, b""
        while pos < len(data):
            length, kind = struct.unpack(">I4s", data[pos:pos + 8])
            body = data[pos + 8:pos + 8 + length]
            if kind == b"IHDR":
                self.width, self.height, depth, color = struct.unpack(">IIBB", body[:10])
                if depth != 8 or color not in (2, 6):
                    raise LumaError("unsupported PNG format in " + path)
                self.channels = 3 if color == 2 else 4
            elif kind == b"IDAT":
                idat += body
            pos += 12 + length
        raw = zlib.decompress(idat)
        n, stride = self.channels, self.width * self.channels
        self.rows, prev = [], bytearray(stride)
        for y in range(self.height):
            f = raw[y * (stride + 1)]
            line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
            if f == 1:
                for i in range(n, stride):
                    line[i] = (line[i] + line[i - n]) & 255
            elif f == 2:
                for i in range(stride):
                    line[i] = (line[i] + prev[i]) & 255
            elif f == 3:
                for i in range(stride):
                    line[i] = (line[i] + ((line[i - n] if i >= n else 0) + prev[i]) // 2) & 255
            elif f == 4:
                for i in range(stride):
                    a = line[i - n] if i >= n else 0
                    b, c = prev[i], prev[i - n] if i >= n else 0
                    p = a + b - c
                    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                    line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
            self.rows.append(line)
            prev = line

    def pixel(self, x, y):
        """(r, g, b)"""
        o = x * self.channels
        return tuple(self.rows[y][o:o + 3])

    def average(self, x, y, w, h):
        total = [0, 0, 0]
        for yy in range(y, y + h):
            for xx in range(x, x + w):
                p = self.pixel(xx, yy)
                total = [total[i] + p[i] for i in range(3)]
        return tuple(t / (w * h) for t in total)
