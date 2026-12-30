"""Send a real MiniOS program over the Wine installation media protocol."""
import base64
from pathlib import Path
from queue import Queue
import struct
import sys
from threading import Event
import time

from tests.test_boot import power_off
from tests.test_gui import login, wait_app, wait_pixel
from tools import linuxvm, wineview

KIND = "gui"


def test_winevm(context):
    opened = Queue()

    class Media(wineview.WineSession):
        def launch(self):
            self.request.settimeout(8)
            if self.mode:
                self.request.sendall(b"WVM1\3")
                size, = struct.unpack("<I", linuxvm.read_exact(self.request, 4))
                if not 0 < size <= wineview.LIMIT:
                    return
                data = linuxvm.read_exact(self.request, size)
            else:
                data = b""
            self.request.sendall(b"WVM1\0")
            if linuxvm.read_exact(self.request, 4) == bytes(4):
                self.request.sendall(struct.pack("<II", 0xffffffff, 1400))
                if linuxvm.read_exact(self.request, 4) == bytes(4):
                    opened.put((self.mode, data))

    service = linuxvm.VMDriver(Media, "winevm", wineview.MAGIC, sys.executable, Path(context.out), False)
    try:
        with context.vm("winevm", initrd=context.initrd, memory=768, pointer="usb-tablet",
                        cmdline="console=ttyS0 " + service.option) as vm:
            login(vm)
            assert "Wine: Linux kit installed (offline)" in vm.run("wine --status", check=True)
            assert "select a readable EXE or MSI" in vm.run("wine /Library/Windows/missing.exe")
            assert "select a readable EXE or MSI" in vm.run("wine /System/Commands/wine")
            assert opened.empty()
            counter = Path(context.build) / "rootfs/Library/Windows/Counter.exe"
            for cmd, mode, data in (("wine /Library/Windows/Counter.exe", 1, counter.read_bytes()), ("wine", 0, b"")):
                vm.run(cmd, check=True)
                wait_app(vm, "pcapps")
                assert opened.get(timeout=15) == (mode, data)
                vm.key("alt", "f4")
                wait_app(vm, "pcapps", False)
            power_off(vm)
    finally:
        service.stop()


def copy_text(vm, source):
    """Populate the isolated system clipboard through the real UTF-8 editor."""
    name = "/Users/user/Desktop/clipboard.txt"
    value = base64.b64encode(source.encode()).decode()
    vm.run("echo " + value + " | base64 -d > " + name + " && chown user " + name, check=True)
    wait_pixel(vm, 1204, 365, lambda r, g, b: min(r, g, b) > 232)
    time.sleep(.35)
    vm.double_click(1216, 378)
    wait_app(vm, "editor")
    wait_pixel(vm, 365, 305, lambda r, g, b: min(r, g, b) > 246)
    time.sleep(.4)
    vm.key("ctrl", "a")
    vm.key("ctrl", "c")
    time.sleep(.35)


def test_paste(context):
    # Only use the MiniOS editor's clipboard. No Windows app or clipboard.
    source = "Папка\tзі зразками\n" + "Вікно 12. " * 18 + "done!"
    expected = source.replace("\t", " ").replace("\n", " ")
    frame = (Path(__file__).resolve().parents[1] / "assets/dist/Wallpapers/thumbnails/swell.jpg").read_bytes()
    ready = Event()
    messages = Queue()

    class Display(wineview.WineSession):
        def launch(self):
            self.request.settimeout(12)
            self.request.sendall(b"WVM1\0")
            for step in range(500):
                count, = struct.unpack("<I", linuxvm.read_exact(self.request, 4))
                assert count <= 128
                if count:
                    for event in struct.iter_unpack("<BBHHHI", linuxvm.read_exact(self.request, 12 * count)):
                        messages.put(event)
                payload = b"" if step else frame
                self.request.sendall(struct.pack("<I", len(payload)) + payload)
                if step:
                    ready.set()

    service = linuxvm.VMDriver(Display, "winevm", wineview.MAGIC, sys.executable, Path(context.out), False)
    try:
        with context.vm("wine-paste", initrd=context.initrd, memory=768, pointer="usb-tablet",
                        cmdline="console=ttyS0 " + service.option) as vm:
            login(vm)
            copy_text(vm, source)
            vm.run("wine", check=True)
            assert ready.wait(12)
            time.sleep(.4)
            assert messages.empty()
            vm.key("ctrl", "shift", "v")
            for index, char in enumerate(expected):
                # Text only, with no modifiers or implicit Submit key.
                detail = 1 | (2 if index == 0 else 0) | (4 if index == len(expected) - 1 else 0)
                assert messages.get(timeout=6) == (5, detail, 0, 0, 0, ord(char))
            time.sleep(.35)
            assert messages.empty()
            vm.key("alt", "f4")
            wait_app(vm, "pcapps", False)
            power_off(vm)
    finally:
        service.stop()
