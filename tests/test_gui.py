"""Exercise the graphical login, Luma and native apps in an isolated RAM disk."""
import base64
import os
import re
import struct
import time

from tests.test_boot import power_off, shell

KIND = "gui"


def wait_app(vm, name, present=True, timeout=14):
    end = time.monotonic() + timeout
    while True:
        output = vm.run("ps -e")
        if bool(re.search(r"\s" + re.escape(name) + r"$", output, re.M)) == present:
            return
        if time.monotonic() >= end:
            raise AssertionError("unexpected state for %s:\n%s" % (name, output))
        time.sleep(.2)


def wait_pixel(vm, x, y, matches, timeout=18):
    """Wait for a committed surface, not just its process starting."""
    path = os.path.abspath(os.path.join(vm.tmp, "frame.ppm"))
    deadline = time.monotonic() + timeout
    while True:
        vm.command("screendump", filename=path, format="ppm")
        with open(path, "rb") as frame:
            assert frame.readline().strip() == b"P6"
            w, h = map(int, frame.readline().split())
            assert frame.readline().strip() == b"255"
            color = ()
            if 0 <= x < w and 0 <= y < h:
                frame.seek(3 * (w * y + x), os.SEEK_CUR)
                color = tuple(frame.read(3))
                if matches(*color):
                    return
        if time.monotonic() >= deadline:
            raise AssertionError("pixel (%d,%d) still %r" % (x, y, color))
        time.sleep(.25)


def wait_desktop(vm):
    # The warm yellow Documents folder is absent from the lock screen.
    wait_pixel(vm, 1199, 181, lambda r, g, b: r > 226 and 142 < g < 235 and b < 145)


def test_session(context):
    with context.vm("desktop", initrd=context.initrd, memory=768,
                    cmdline="console=ttyS0", pointer="usb-tablet", net=None) as vm:
        def shot(screen):
            time.sleep(.45)
            vm.screenshot(os.path.join(context.out, "%s-%s.png" % (screen, context.arch)))

        shell(vm)
        wait_app(vm, "loginwindow")
        wait_pixel(vm, 586, 523, lambda r, g, b: min(r, g, b) > 227)
        shot("login")
        vm.type_text("wrong\n")
        time.sleep(1)
        wait_app(vm, "luma", False)
        vm.type_text("user\n")
        wait_app(vm, "luma")
        wait_desktop(vm)
        shot("desktop")

        # Resolve names from Start and launch a real command via Run.
        vm.key("meta_l")
        wait_pixel(vm, 435, 194, lambda r, g, b: min(r, g, b) > 206)
        shot("start")
        vm.type_text("notepad\n")
        wait_app(vm, "editor")
        time.sleep(.7)
        vm.key("alt", "f4")
        wait_app(vm, "editor", False)
        vm.key("meta_l", "r")
        wait_pixel(vm, 478, 400, lambda r, g, b: min(r, g, b) > 235)
        vm.type_text("echo launch >Documents/command.txt\n")
        wait_app(vm, "terminal")
        time.sleep(.85)
        assert vm.run("cat /Users/user/Documents/command.txt", check=True) == "launch"
        vm.key("alt", "f4")
        wait_app(vm, "terminal", False)
        vm.key("ctrl", "shift", "esc")
        wait_app(vm, "activity")
        wait_pixel(vm, 492, 221, lambda r, g, b: min(r, g, b) > 233)
        shot("activity")
        vm.key("meta_l", "m")
        wait_pixel(vm, 492, 221, lambda r, g, b: min(r, g, b) < 210)
        time.sleep(.35)
        vm.key("meta_l", "shift", "m")
        wait_pixel(vm, 492, 221, lambda r, g, b: min(r, g, b) > 233)
        time.sleep(.45)
        vm.key("alt", "f4")
        wait_app(vm, "activity", False)
        wait_desktop(vm)

        # Open Documents from the desktop. Save a file using the editor and
        # read it from a separate process so stale in-memory text cannot pass.
        vm.double_click(1216, 173)
        wait_app(vm, "files")
        wait_pixel(vm, 680, 365, lambda r, g, b: min(r, g, b) > 245)
        time.sleep(.35)
        vm.key("ctrl", "n")
        time.sleep(.45)
        vm.key("ctrl", "a")
        vm.type_text("smoke.txt\n")
        wait_app(vm, "editor")
        time.sleep(.65)
        vm.type_text("hello luma")
        vm.key("ctrl", "s")
        shot("editor")
        assert vm.run("cat /Users/user/Documents/smoke.txt", check=True) == "hello luma"
        vm.key("alt", "f4")
        wait_app(vm, "editor", False)
        vm.key("ctrl", "spc")
        time.sleep(.6)
        vm.type_text("browser\n")
        wait_app(vm, "browser")
        time.sleep(.8)
        vm.key("ctrl", "l")
        # Exercise the HTML and CSS renderer without depending on the Internet.
        vm.run("echo '<body style=background:#36ae6b>MiniOS</body>' > /Users/Shared/web.html", check=True)
        vm.type_text("/Users/Shared/web.html\n")
        wait_pixel(vm, 655, 416, lambda r, g, b: abs(r - 54) + abs(g - 174) + abs(b - 107) < 10)
        shot("browser")
        vm.key("alt", "f4")
        wait_app(vm, "browser", False)

        vm.key("ctrl", "spc")
        time.sleep(.65)
        vm.type_text("terminal\n")
        wait_app(vm, "terminal")
        wait_pixel(vm, 598, 334, lambda r, g, b: max(r, g, b) < 50 and b > r)
        time.sleep(.55)
        vm.type_text("cat Documents/smoke.txt >Documents/read.txt\n")
        time.sleep(.65)
        assert vm.run("cat /Users/user/Documents/read.txt", check=True) == "hello luma"
        vm.type_text("exit\n")
        wait_app(vm, "terminal", False)

        # The top left menu must send the *whole* session back to login.
        vm.click(26, 16)
        time.sleep(.4)
        vm.click(65, 143)
        wait_app(vm, "luma", False)
        wait_app(vm, "files", False)
        wait_app(vm, "loginwindow")
        power_off(vm)


def wait_file(vm, path, present=True):
    end = time.monotonic() + 10
    while True:
        vm.run("test -f " + path)
        if (vm.status == 0) == present:
            return
        if time.monotonic() >= end:
            raise AssertionError("expected " + path + (" to exist" if present else " to be removed"))
        time.sleep(.2)


def login(vm):
    shell(vm)
    wait_app(vm, "loginwindow")
    wait_pixel(vm, 586, 523, lambda r, g, b: min(r, g, b) > 227)
    vm.type_text("user\n")
    wait_app(vm, "luma")
    wait_desktop(vm)
    time.sleep(.4)


def test_desktop_files(context):
    with context.vm("desktop-files", initrd=context.initrd, memory=768,
                    cmdline="console=ttyS0", pointer="usb-tablet", net=None) as vm:
        login(vm)
        desktop = "/Users/user/Desktop/memo.txt"
        documents = "/Users/user/Documents/memo.txt"
        vm.click(167, 246)
        vm.key("ctrl", "n")
        wait_pixel(vm, 599, 355, lambda r, g, b: min(r, g, b) > 230)
        time.sleep(.45)
        vm.key("ctrl", "a")
        vm.type_text("memo.txt\n")
        wait_app(vm, "editor")
        wait_pixel(vm, 360, 303, lambda r, g, b: min(r, g, b) > 246)
        time.sleep(.45)
        vm.type_text("desktop note")
        vm.key("ctrl", "s")
        time.sleep(.5)
        vm.key("alt", "f4")
        wait_app(vm, "editor", False)
        assert vm.run("cat " + desktop, check=True) == "desktop note"

        # File cuts must cross process boundaries. Undo must restore the data.
        wait_pixel(vm, 1204, 365, lambda r, g, b: min(r, g, b) > 232)
        time.sleep(.32)
        vm.click(1216, 378)
        time.sleep(.18)
        vm.key("ctrl", "x")
        time.sleep(.25)
        vm.double_click(1216, 173)
        wait_app(vm, "files")
        wait_pixel(vm, 680, 365, lambda r, g, b: min(r, g, b) > 245)
        time.sleep(.4)
        vm.key("ctrl", "v")
        wait_file(vm, documents)
        wait_file(vm, desktop, False)
        assert vm.run("cat " + documents, check=True) == "desktop note"
        # Wait for the desktop watcher to consume the move. Otherwise the
        # old icon can look like the restored one on slow virtual CPUs.
        wait_pixel(vm, 1204, 365, lambda r, g, b: r < 190 and g < 170)
        vm.key("ctrl", "z")
        wait_file(vm, desktop)
        wait_file(vm, documents, False)
        wait_pixel(vm, 1204, 365, lambda r, g, b: min(r, g, b) > 232)
        time.sleep(.35)
        vm.key("alt", "f4")
        wait_app(vm, "files", False)
        wait_pixel(vm, 680, 365, lambda r, g, b: min(r, g, b) < 205)
        vm.click(1216, 378)
        wait_pixel(vm, 1178, 420, lambda r, g, b: r < 38 and b > 210)
        vm.key("delete")
        wait_file(vm, desktop, False)
        time.sleep(.45)
        vm.key("ctrl", "z")
        wait_file(vm, desktop)
        assert vm.run("cat " + desktop, check=True) == "desktop note"

        # Round trip through the archive writer, file association and inspector.
        wait_pixel(vm, 1204, 365, lambda r, g, b: min(r, g, b) > 232)
        time.sleep(.3)
        vm.click(1216, 378)
        vm.key("ctrl", "alt", "z")
        archive = "/Users/user/Desktop/memo.zip"
        wait_file(vm, archive)
        wait_pixel(vm, 1216, 468, lambda r, g, b: min(r, g, b) > 190)
        time.sleep(.35)
        vm.double_click(1216, 473)
        wait_app(vm, "files")
        wait_pixel(vm, 780, 535, lambda r, g, b: r < 45 and 90 < g < 140 and b > 218)
        time.sleep(.35)
        vm.click(812, 535)
        extracted = "/Users/user/Desktop/memo/memo.txt"
        wait_file(vm, extracted)
        assert vm.run("cat " + extracted, check=True) == "desktop note"
        time.sleep(.45)
        vm.key("ctrl", "z")
        wait_file(vm, extracted, False)
        wait_file(vm, archive)
        wait_file(vm, desktop)
        power_off(vm)


def image_size(vm, path):
    encoded = vm.run("head -c 24 " + path + " | base64", check=True)
    header = base64.b64decode(encoded.strip(), validate=True)
    assert header[:8] == b"\x89PNG\r\n\x1a\n" and header[12:16] == b"IHDR", header
    return struct.unpack(">II", header[16:24])


def test_capture(context):
    with context.vm("capture", initrd=context.initrd, memory=768,
                    cmdline="console=ttyS0", pointer="usb-tablet", net=None) as vm:
        login(vm)
        vm.key("meta_l", "shift", "s")
        wait_pixel(vm, 1015, 94, lambda r, g, b: max(r, g, b) < 150)
        vm.key("esc")
        wait_pixel(vm, 1015, 94, lambda r, g, b: b > 166)
        vm.key("meta_l", "shift", "s")
        wait_pixel(vm, 1015, 94, lambda r, g, b: max(r, g, b) < 150)
        vm.drag(250, 150, 960, 580)
        wait_pixel(vm, 1015, 94, lambda r, g, b: min(r, g, b) > 170)
        pictures = "/Users/user/Pictures/"
        shots = [f for f in vm.run("ls -1 " + pictures, check=True).splitlines() if f.startswith("Screenshot-")]
        assert len(shots) == 1, shots
        w, h = image_size(vm, pictures + shots[0])
        assert abs(w - 710) <= 2 and abs(h - 430) <= 2, (w, h)
        vm.click(200, 355)
        vm.key("ctrl", "v")
        pasted = "/Users/user/Desktop/" + shots[0]
        wait_file(vm, pasted)
        vm.run("cmp " + pictures + shots[0] + " " + pasted, check=True)
        power_off(vm)


def test_paint(context):
    def blue(r, g, b):
        return abs(r - 22) + abs(g - 119) + abs(b - 237) < 10

    def paper(r, g, b):
        return min(r, g, b) > 246

    with context.vm("paint", initrd=context.initrd, memory=768,
                    cmdline="console=ttyS0", pointer="usb-tablet", net=None) as vm:
        login(vm)
        vm.key("meta_l", "r")
        wait_pixel(vm, 478, 400, lambda r, g, b: min(r, g, b) > 235)
        vm.type_text("mspaint\n")
        wait_app(vm, "paint")
        wait_pixel(vm, 584, 359, paper)
        time.sleep(.35)
        vm.key("r")
        vm.drag(420, 280, 810, 480)
        vm.key("f")
        vm.click(590, 375)
        wait_pixel(vm, 584, 359, blue)
        wait_pixel(vm, 367, 359, paper)
        vm.key("ctrl", "z")
        wait_pixel(vm, 584, 359, paper)
        vm.key("ctrl", "y")
        wait_pixel(vm, 584, 359, blue)
        vm.key("ctrl", "s")
        wait_pixel(vm, 584, 359, lambda r, g, b: min(r, g, b) > 226)
        time.sleep(.45)
        vm.key("ctrl", "a")
        vm.type_text("board.png\n")
        path = "/Users/user/Pictures/board.png"
        wait_file(vm, path)
        assert image_size(vm, path) == (800, 448)
        time.sleep(.55)
        vm.key("alt", "f4")
        wait_app(vm, "paint", False)
        vm.key("meta_l", "r")
        wait_pixel(vm, 478, 400, lambda r, g, b: min(r, g, b) > 235)
        vm.type_text("pictures\n")
        wait_app(vm, "files")
        wait_pixel(vm, 680, 365, paper)
        time.sleep(.5)
        vm.double_click(431, 207)
        wait_pixel(vm, 584, 359, blue)
        wait_pixel(vm, 354, 359, paper)
        power_off(vm)


def test_editor(context):
    with context.vm("editor", initrd=context.initrd, memory=768,
                    cmdline="console=ttyS0", pointer="usb-tablet", net=None) as vm:
        login(vm)
        name = "/Users/user/Desktop/readme.txt"
        before = b"\xef\xbb\xbfRed red\r\nblue red\r\n"
        encoded = base64.b64encode(before).decode()
        vm.run("echo " + encoded + " | base64 -d > " + name + " && chown user " + name, check=True)
        wait_pixel(vm, 1204, 365, lambda r, g, b: min(r, g, b) > 232)
        time.sleep(.35)
        vm.double_click(1216, 378)
        wait_app(vm, "editor")
        wait_pixel(vm, 365, 305, lambda r, g, b: min(r, g, b) > 246)
        vm.key("ctrl", "h")
        wait_pixel(vm, 899, 214, lambda r, g, b: r < 35 and 90 < g < 145 and b > 220)
        time.sleep(.25)
        vm.type_text("red")
        vm.key("tab")
        vm.type_text("ocean")
        vm.key("ctrl", "ret")
        time.sleep(.4)
        vm.key("esc")
        vm.key("ctrl", "s")
        time.sleep(.6)
        saved = base64.b64decode(vm.run("base64 " + name, check=True))
        assert saved == b"\xef\xbb\xbfocean ocean\r\nblue ocean\r\n", saved
        vm.key("ctrl", "z")
        vm.key("ctrl", "s")
        time.sleep(.55)
        assert base64.b64decode(vm.run("base64 " + name, check=True)) == before
        power_off(vm)
