"""Exercise a real PE, Wine, X11 and both MiniOS input paths on a fresh drive."""
import os
from pathlib import Path
import shutil
import time

from tests.test_boot import power_off
from tests.test_gui import login, wait_app, wait_pixel
from tests.test_winevm import copy_text
from tests.test_winexe import region
from tools import wineview

KIND = "gui"


def ink(vm):
    # Notes opens centered on the fixed Wine display. Read the dark glyphs
    # inside the first edit line, skipping the border and the Home caret.
    rgb = region(vm, 418, 297, 164, 17)
    return {i for i in range(0, len(rgb), 3) if max(rgb[i:i+3]) < 139}


def wait_line(vm, empty=False):
    deadline = time.monotonic() + 12
    while time.monotonic() < deadline:
        pixels = ink(vm)
        if (len(pixels) < 15 if empty else len(pixels) > 245):
            return pixels
        time.sleep(.2)
    raise AssertionError("Unexpected number of ink pixels in Notes: %d" % len(pixels))


if wineview.ubuntukit.available(wineview.KIT) and shutil.which("qemu-system-x86_64"):
    def test_notes(context):
        # The guest always receives the bundled Notes.exe and the empty
        # snapshot. Neither library.qcow2 nor imported media is attached.
        service = wineview.WineDriver(shutil.which("qemu-system-x86_64"),
                                      accelerated=os.name == "nt", disposable=True)
        try:
            with context.vm("wine-notes", initrd=context.initrd, memory=768, pointer="usb-tablet",
                            cmdline="console=ttyS0 " + service.option) as vm:
                login(vm)
                copy_text(vm, "Привіт MiniOS Україна 2026")
                vm.key("alt", "f4")
                wait_app(vm, "editor", False)
                time.sleep(.4)
                vm.run("wine /Library/Windows/Notes.exe", check=True)
                wait_app(vm, "pcapps")
                wait_pixel(vm, 170, 411, lambda r, g, b: r < 45 and g < 54 and b < 70, timeout=140)
                wait_pixel(vm, 485, 376, lambda r, g, b: min(r, g, b) > 238, timeout=100)
                time.sleep(1.0)
                vm.click(556, 370)
                vm.move(1050, 615)
                vm.key("ctrl", "shift", "v")
                time.sleep(.7)
                vm.key("home")
                time.sleep(.35)
                pasted = wait_line(vm)
                vm.screenshot(str(Path(context.out) / ("wine-pasted-" + context.arch + ".png")))
                # The classic Win32 multiline EDIT uses Shift+End from
                # Home to select the line. Ctrl+A is application-specific.
                vm.key("shift", "end")
                vm.key("backspace")
                wait_line(vm, empty=True)
                vm.key("alt", "shift")
                vm.type_text("Ghbdsn ")
                vm.key("alt", "shift")
                vm.type_text("MiniOS ")
                vm.key("alt", "shift")
                vm.type_text("Erhf]yf")
                vm.key("alt", "shift")
                vm.type_text(" 2026")
                time.sleep(.6)
                vm.key("home")
                time.sleep(.35)
                typed = wait_line(vm)
                vm.screenshot(str(Path(context.out) / ("wine-typed-" + context.arch + ".png")))
                assert len(pasted ^ typed) < len(pasted) // 12, "typed and pasted text differ"
                vm.key("alt", "f4")
                wait_app(vm, "pcapps", False)
                power_off(vm)
        finally:
            service.stop()
