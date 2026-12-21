"""Uses the desktop the way a person does: finds things by what they say.

    ui = UI(vm)                     # in QEMU
    ui = NativeUI(server)           # natively, see tests/harness/luma.py
    ui.click("Files", role="item")
    ui.wait("New Folder", role="button")
    ui.click("New Folder")

In QEMU the descriptions come from `uitree`, run by the root shell on the serial
line, and the input goes through the emulated mouse and keyboard: a scenario
passes only if the real path from the device to the application works.
"""
import glob
import json
import os
import socket
import time


class Element:
    def __init__(self, data, window, app):
        self.role = data.get("role", "")
        self.text = data.get("text", "")
        self.name = data.get("name", "")
        self.value = data.get("value", "")
        self.rect = tuple(data["rect"])
        self.shown = tuple(data.get("shown", data["rect"]))
        self.hidden = data.get("hidden", False)
        self.enabled = data.get("enabled", True)
        self.selected = data.get("selected", False)
        self.focused = data.get("focused", False)
        self.window, self.app = window, app

    @property
    def center(self):
        x, y, w, h = self.shown
        return x + w // 2, y + h // 2

    def __repr__(self):
        flags = "".join(" " + f for f in ("hidden", "selected", "focused") if getattr(self, f))
        value = " = %r" % self.value if self.value else ""
        return "%s:%s %s%s%s %s%s" % (self.app, self.role, repr(self.text), " (%s)" % self.name if self.name else "",
                                      value, self.rect, flags + ("" if self.enabled else " disabled"))


class Window:
    def __init__(self, data, app):
        self.app, self.title = app, data["title"]
        self.active, self.minimized = data["active"], data.get("minimized", False)
        self.rect = tuple(data["rect"])
        self.elements = []
        stack = list(reversed(data["views"]))
        while stack:
            view = stack.pop()
            self.elements.append(Element(view, self, app))
            stack.extend(reversed(view.get("views", [])))

    def __repr__(self):
        return "%s: window %r %s%s%s" % (self.app, self.title, self.rect, " active" if self.active else "",
                                         " minimized" if self.minimized else "")


class Desktop:
    """What UI and NativeUI share."""

    def __init__(self, timeout=20):
        self.timeout = timeout

    # -- looking ---------------------------------------------------------------------
    def windows(self, app=""):
        """Every window of the running applications (or of one of them)."""
        return [Window(w, data["app"]) for data in self._describe(app) for w in data["windows"]]

    def find(self, text=None, role=None, app="", window=None, name=None, value=None, contains=False,
             hidden=False):
        """All matching elements, those of active windows first."""
        found = []
        for w in sorted(self.windows(app), key=lambda w: not w.active):
            if w.minimized or (window is not None and window not in w.title):
                continue
            for e in w.elements:
                # The first column of a list is what a person calls the item.
                first = e.text.split("\t")[0]
                if text is not None and not (text in (e.text, first) or (contains and text in e.text)):
                    continue
                if (role is None or e.role == role) and (name is None or e.name == name) and \
                        (value is None or e.value == value) and (hidden or not e.hidden):
                    found.append(e)
        return found

    def wait(self, text=None, timeout=None, gone=False, enabled=True, **what):
        """Waits for an element (or until there is none) and returns it."""
        deadline = time.monotonic() + (timeout or self.timeout)
        while True:
            found = [e for e in self.find(text, **what) if e.enabled or not enabled]
            if bool(found) != gone:
                return found[0] if found else None
            if time.monotonic() > deadline:
                raise AssertionError("%s %r %s\n%s" % ("still there:" if gone else "not found:", text, what, self.dump()))
            time.sleep(0.2)

    def wait_window(self, title=None, app="", timeout=None, gone=False, active=None):
        deadline = time.monotonic() + (timeout or self.timeout)
        while True:
            found = [w for w in self.windows(app) if (title is None or title in w.title) and
                     (active is None or w.active == active)]
            if bool(found) != gone:
                return found[0] if found else None
            if time.monotonic() > deadline:
                raise AssertionError("%s window %r of %r\n%s" % ("still there:" if gone else "no", title, app, self.dump()))
            time.sleep(0.2)

    def until(self, condition, what="", timeout=None):
        """Waits until condition() is true; returns its value."""
        deadline = time.monotonic() + (timeout or self.timeout)
        while True:
            value = condition()
            if value:
                return value
            if time.monotonic() > deadline:
                raise AssertionError("never happened: %s\n%s" % (what, self.dump()))
            time.sleep(0.1)

    def dump(self):
        """What is on the screen, for error messages."""
        lines = []
        for w in self.windows():
            lines.append(repr(w))
            lines.extend("    " + repr(e) for e in w.elements if not e.hidden)
        return "\n".join(lines[:150])

    # -- acting ----------------------------------------------------------------------
    def settle(self, element, **what):
        """Animations move things: waits until the element stays where it is."""
        for _ in range(20):
            time.sleep(0.1)
            again = [e for e in self.find(element.text or None, role=element.role, app=element.app, **what)
                     if e.name == element.name]
            if not again:
                return element
            if again[0].rect == element.rect:
                return again[0]
            element = again[0]
        return element

    def click(self, text=None, button="left", count=1, **what):
        element = self.settle(self.wait(text, **what))
        self._click(*element.center, button, count)
        return element

    def double_click(self, text=None, **what):
        return self.click(text, count=2, **what)

    def right_click(self, text=None, **what):
        return self.click(text, button="right", **what)

    def menu(self, *titles):
        """Chooses from an open menu, step by step through submenus."""
        for title in titles:
            self.click(title, role="menuitem")

    def field(self, text, name=None, **what):
        """Replaces the content of a text field."""
        element = self.click(role="textfield", name=name, **what)
        self._chord("ctrl", "a")
        self._type(text)
        return element


class UI(Desktop):
    """The desktop in a virtual machine (tests.harness.qemu.VM)."""

    def __init__(self, vm, timeout=20):
        super().__init__(timeout)
        self.vm = vm

    def _describe(self, app):
        for attempt in range(4):
            try:
                return [json.loads(line) for line in self.vm.run("uitree -j " + app, timeout=30).split("\n")
                        if line.startswith("{")]
            except ValueError:          # a kernel message in the middle of the line
                if attempt == 3:
                    raise

    def _click(self, x, y, button, count):
        self.vm.click(x, y, button=button, count=count)

    def _chord(self, *keys):
        self.vm.key(*keys)

    def _type(self, text):
        self.vm.type_text(text)


class NativeUI(Desktop):
    """The desktop as ordinary processes (tests.harness.luma.Server)."""

    BUTTONS = {"left": 1, "right": 2, "middle": 3}      # numbers of the window server

    def __init__(self, server, timeout=10):
        super().__init__(timeout)
        self.server = server

    def _describe(self, app):
        out = []
        for path in glob.glob(os.path.join(self.server.root, "Temporary", "run", "ui-*.sock")):
            with socket.socket(socket.AF_UNIX) as sock:
                sock.settimeout(10)
                try:
                    sock.connect(path)
                    data = b"".join(iter(lambda: sock.recv(65536), b""))
                except OSError:         # the application ended
                    continue
            if data:
                data = json.loads(data.decode())
                if not app or data["app"] == app:
                    out.append(data)
        return out

    def _click(self, x, y, button, count):
        self.server.click(x, y, button=self.BUTTONS[button], count=count)

    def _chord(self, *keys):
        self.server.chord(*keys)

    def _type(self, text):
        self.server.type(text)
