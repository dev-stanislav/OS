"""Exercise the desktop startup protocol in MiniOS without downloading Steam."""
from pathlib import Path
from queue import Queue
import struct
import sys
import time

from tests.test_boot import power_off
from tests.test_gui import login, wait_app, wait_pixel
from tools import linuxvm, steamview

KIND = "gui"


def test_steamvm(context):
    # Explicit protocol fixture. A real first launch would download several
    # hundred megabytes and must never touch the developer's library in CI.
    opened = Queue()

    class Startup(steamview.SteamSession):
        def launch(self):
            self.request.settimeout(10)
            self.request.sendall(b"SVM1\0")
            for used in (125, 765, 2140):
                if linuxvm.read_exact(self.request, 4) != bytes(4):
                    return
                self.request.sendall(struct.pack("<II", 0xffffffff, used))
            if linuxvm.read_exact(self.request, 4) == bytes(4):
                opened.put(True)
            # A disk usage outside the 32 GiB volume must stop the session.
            self.request.sendall(struct.pack("<II", 0xffffffff, 32769))
            if not self.request.recv(4):
                opened.put("closed")

    service = linuxvm.VMDriver(Startup, "steamvm", steamview.MAGIC, sys.executable, Path(context.out), False)
    try:
        with context.vm("steamvm", initrd=context.initrd, memory=768, pointer="usb-tablet",
                        cmdline="console=ttyS0 " + service.option) as vm:
            login(vm)
            assert "Steam: Linux kit installed" in vm.run("steam --status", check=True)
            assert "Usage: steam" in vm.run("steam bad-option")
            assert opened.empty()
            vm.key("meta_l", "r")
            wait_pixel(vm, 478, 400, lambda r, g, b: min(r, g, b) > 235)
            time.sleep(.4)
            vm.type_text("steam\n")
            wait_app(vm, "pcapps")
            for attempt in range(2):
                if attempt:
                    vm.key("f5")
                assert opened.get(timeout=10) is True
                assert opened.get(timeout=10) == "closed"
            vm.key("alt", "f4")
            wait_app(vm, "pcapps", False)
            power_off(vm)
    finally:
        service.stop()
