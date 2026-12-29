"""MiniOS graphical PTY and optional genuine Codex CLI boot. No account required."""
import os
from pathlib import Path
from queue import Queue
import shutil
import struct
import sys
import tempfile
import time
from unittest import mock

from tests.test_boot import power_off
from tests.test_gui import login, wait_app, wait_pixel
from tools import codexconsole as console

KIND = "gui"


def test_terminal(context):
    events = Queue()

    def response(session, mode, rows, cols):
        sock = session.request
        sock.settimeout(12)
        sock.sendall(b"CXT1\x00")
        if mode == "version":
            sock.sendall(b"\x03\x00ok\n\0\0\x11")
            return
        events.put((mode, rows, cols))
        sock.sendall(b"\x05\x00Ready")
        keys = b""
        while len(keys) < 4:
            count, = struct.unpack("<H", console.read_exact(sock, 2))
            if not count:
                console.read_exact(sock, 4)
                continue
            keys += console.read_exact(sock, count)
        events.put(keys)
        sock.sendall(b"\0\0\0")

    with tempfile.TemporaryDirectory() as folder, mock.patch.object(console.Session, "run_console", response):
        for part in ("kernel", "initrd.gz", "tools.img"):
            (Path(folder) / part).touch()
        service = console.ConsoleDriver(sys.executable, kit=folder, disposable=True)
        try:
            with context.vm("codex-terminal", initrd=context.initrd, memory=768, pointer="usb-tablet",
                            cmdline="console=ttyS0 " + service.option) as vm:
                login(vm)
                assert "Linux kit installed" in vm.run("codex --status", check=True)
                assert "ok" in vm.run("codex --version") and vm.status == 17
                assert "does not forward" in vm.run("codex bad-option") and vm.status == 1
                vm.key("meta_l", "r")
                wait_pixel(vm, 478, 400, lambda r, g, b: min(r, g, b) > 235)
                time.sleep(.4)
                vm.type_text("codex\n")
                mode, rows, cols = events.get(timeout=14)
                assert mode == "interactive" and rows >= 16 and cols >= 70, (mode, rows, cols)
                wait_app(vm, "terminal")
                time.sleep(.5)
                vm.key("down")
                vm.key("ret")
                assert events.get(timeout=8) == b"\x1b[B\r"
                wait_app(vm, "codex", False)
                time.sleep(.5)
                vm.key("ret")
                wait_app(vm, "terminal", False)
                power_off(vm)
        finally:
            service.stop()


# A source checkout has no downloaded payload. When the kit is installed, boot
# the real binary with a temporary home, without attaching a workspace disk.
if console.available(console.KIT) and shutil.which("qemu-system-x86_64"):
    def test_linux_kit(context):
        service = console.ConsoleDriver(shutil.which("qemu-system-x86_64"), accelerated=os.name == "nt",
                                        disposable=True)
        try:
            with context.vm("codex-linux", initrd=context.initrd, memory=768,
                            cmdline="console=ttyS0 " + service.option) as vm:
                login(vm)
                output = vm.run("codex --version", timeout=100, check=True)
                assert "codex-cli 0.162.1" in output, output
                output = vm.run("codex --help", timeout=110, check=True)
                assert "Codex CLI" in output and "Usage: codex" in output, output[:400]
                power_off(vm)
        finally:
            service.stop()
