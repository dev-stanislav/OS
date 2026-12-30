"""Send a real MiniOS program over the Wine installation media protocol."""
from pathlib import Path
from queue import Queue
import struct
import sys

from tests.test_boot import power_off
from tests.test_gui import login, wait_app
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
