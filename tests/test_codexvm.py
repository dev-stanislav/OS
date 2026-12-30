"""MiniOS graphical PTY and optional genuine Codex CLI boot. No account required."""
import os
from pathlib import Path
from queue import Queue
import shutil
import socket
import struct
import sys
import tempfile
import time
from unittest import mock
import zipfile

from tests.test_boot import power_off
from tests.test_gui import login, wait_app, wait_pixel
from tools import codexconsole as console
from tools import codexprojects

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
        if mode == "projects":
            sock.sendall(b"\0\0\0")
            return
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

                # The last two entries above Task Manager in Start's Dock
                # menu are the project picker and the development shell.
                time.sleep(.5)
                vm.move(438, 743)
                time.sleep(.4)
                vm.click(button="right")
                wait_pixel(vm, 535, 649, lambda r, g, b: min(r, g, b) > 185)
                vm.click(543, 661)
                mode, rows, cols = events.get(timeout=14)
                assert mode == "projects", mode
                wait_app(vm, "codex", False)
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

    def test_dev_workspace(context):
        # Test the Linux half against a disposable project image. The system
        # tools are read-only. No developer workspace or login is attached.
        with tempfile.TemporaryDirectory(dir=context.out) as folder:
            scratch = Path(folder).resolve()
            kit = scratch / "dev"
            kit.mkdir()
            for part in ("kernel", "initrd.gz", "tools.img"):
                try:
                    os.link(console.KIT / part, kit / part)
                except OSError:
                    shutil.copyfile(console.KIT / part, kit / part)
            source = scratch / "Sample Project"
            source.mkdir()
            (source / "answer.c").write_bytes(b'#include <stdio.h>\nint main(void) { printf("%d\\n", 7 * 9); return 0; }\n')
            (source / "Makefile").write_bytes(
                b'check:\n\t$(CC) -o answer answer.c\n\t./answer > computed\n\tpython3 verify.py\n')
            (source / "verify.py").write_bytes(
                b'from pathlib import Path\nassert Path("computed").read_text() == "63\\n"\n'
                b'Path("verified").write_text("passed")\n')
            codexprojects.import_folder(source, kit)
            service = console.ConsoleDriver(shutil.which("qemu-system-x86_64"), kit, accelerated=os.name == "nt")
            try:
                with socket.create_connection(service.server_address, 10) as client:
                    client.sendall(service.hello + struct.pack("<BHH", console.MODES.index("development"), 24, 80))
                    assert console.read_exact(client, 5, 10) == b"CXT1\0"
                    client.settimeout(100)
                    sent = False
                    display = bytearray()
                    until = time.monotonic() + 120
                    while time.monotonic() < until:
                        length, = struct.unpack("<H", console.read_exact(client, 2, 100))
                        if not length:
                            assert console.read_exact(client, 1) == b"\0", display[-800:]
                            break
                        display.extend(console.read_exact(client, length))
                        if not sent and b"Folder number" in display:
                            assert b"Sample Project/" in display, display[-800:]
                            keys = b"1\rmake check\rexit\r"
                            client.sendall(struct.pack("<H", len(keys)) + keys)
                            sent = True
                    else:
                        raise AssertionError("The development terminal did not exit")
                    assert sent and b"/workspace/Sample Project" in display, display[-800:]
            finally:
                service.stop()
            exported = scratch / "Result.zip"
            codexprojects.export_zip(exported, source.name, kit)
            with zipfile.ZipFile(exported) as files:
                assert files.read("Sample Project/verified") == b"passed"
                assert files.read("Sample Project/computed") == b"63\n"
            assert not (source / "computed").exists()
