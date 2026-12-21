"""Uses the desktop the way a person does: finds things by what they say.

The descriptions come from `uitree`, run by the root shell on the serial line;
the input goes through the emulated mouse and keyboard, so a scenario passes only
if the real path from the device to the application works.

    ui = UI(vm)
    ui.click("Files", role="item")
    ui.wait("New Folder", role="button")
    ui.click("New Folder")
"""
import json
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


class UI:
    def __init__(self, vm, timeout=20):
        self.vm, self.timeout = vm, timeout

    # -- looking ---------------------------------------------------------------------
    def windows(self, app=""):
        """Every window of the running applications (or of one of them)."""
        for attempt in range(4):
            out = []
            try:
                for line in self.vm.run("uitree -j " + app, timeout=30).split("\n"):
                    if line.startswith("{"):
                        data = json.loads(line)
                        out.extend(Window(w, data["app"]) for w in data["windows"])
                return out
            except ValueError:          # a kernel message in the middle of the line
                if attempt == 3:
                    raise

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
        self.vm.click(*element.center, button=button, count=count)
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
        self.vm.key("ctrl", "a")
        self.vm.type_text(text)
        return element
