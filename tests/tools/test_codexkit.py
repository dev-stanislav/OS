"""Offline integrity, process boundaries and framing of the optional Linux kit."""
import gzip
import hashlib
from pathlib import Path
import socket
import stat
import struct
import sys
import threading
from unittest import mock

from common import ToolTest
import codexconsole as console
import codexkit as kit
import linuxkit


class CodexKit(ToolTest):
    def setUp(self):
        super().setUp()
        self.kit = Path(self.directory)

    def test_offline_cache(self):
        digest = hashlib.sha256(b"linux").hexdigest()
        with mock.patch.dict(kit.FILES, {"kernel": ("https://example.invalid", 5, digest)}, clear=True), \
                mock.patch.object(linuxkit.urllib.request, "urlopen") as download:
            with self.assertRaises(ValueError):
                kit.acquire(self.kit, True)
            self.write("kernel", b"Linux")
            with self.assertRaises(ValueError):
                kit.acquire(self.kit, True)
            self.write("kernel", b"linux")
            kit.acquire(self.kit, True)
            download.assert_not_called()
        for url, size, checksum in kit.FILES.values():
            self.assertTrue(url.startswith("https://"))
            self.assertGreater(size, 0)
            self.assertEqual(len(bytes.fromhex(checksum)), 32)

    def test_ramdisk(self):
        image = linuxkit.Ramdisk()
        for i, module in enumerate(linuxkit.MODULES):
            image.add(f"lib/modules/net/{module}.ko", stat.S_IFREG | 0o644, bytes(i + 1))
        image.add("lib/modules/unrelated.ko", stat.S_IFREG | 0o644, b"omitted")
        path = self.write("modules.gz", image.finish())
        modules = linuxkit.unpack_modules(path)
        self.assertEqual(modules, {m + ".ko": bytes(i + 1) for i, m in enumerate(linuxkit.MODULES)})
        with self.assertRaises(ValueError):
            linuxkit.unpack_modules(self.write("broken.gz", gzip.compress(b"invalid")))

    def test_workspace(self):
        path = self.kit / "workspace.img"
        self.write("workspace.img", b"other data")
        with self.assertRaises(ValueError):
            console.prepare_workspace(self.kit)
        self.assertEqual(path.read_bytes(), b"other data")
        path.unlink()
        console.prepare_workspace(self.kit)
        with path.open("r+b") as disk:
            disk.seek(71)
            self.assertEqual(disk.read(9), b"WORKSPACE")
            disk.seek(-4, 2)
            disk.write(b"keep")
        console.prepare_workspace(self.kit)
        with path.open("rb") as disk:
            disk.seek(-4, 2)
            self.assertEqual(disk.read(), b"keep")

    def test_command(self):
        def build(mode="interactive", rows=24, cols=92, **params):
            return console.command("qemu", self.kit, mode, rows, cols, 4000, "a" * 32, **params)

        for options in ({"mode": "shell"}, {"cols": 301}, {"rows": 0}):
            with self.assertRaises(ValueError):
                build(**options)
        args = build(workspace=True, resize_port=4001)
        self.assertIn("none,id=silent", args)
        self.assertEqual(args[args.index("-display") + 1], "none")
        self.assertIn("file=tools.img,format=raw,if=virtio,readonly=on", args)
        self.assertEqual(args.count("-drive"), 2)
        self.assertEqual(build(mode="help", accelerated=False).count("-drive"), 1)
        self.assertNotIn("whpx", build(accelerated=False))
        self.assertNotIn("stdio", " ".join(args))
        for arg in args:
            if arg.startswith("socket,"):
                self.assertIn("host=127.0.0.1,", arg)
                self.assertIn("server=off", arg)

    def test_handshake(self):
        for part in ("kernel", "initrd.gz", "tools.img"):
            self.write(part, b"image")
        service = console.ConsoleDriver(sys.executable, kit=self.kit, disposable=True)
        self.addCleanup(service.stop)

        def request(op=0, rows=21, cols=90, header=service.hello):
            with socket.create_connection(service.server_address, timeout=4) as s:
                s.sendall(header + struct.pack("<BHH", op, rows, cols))
                s.shutdown(socket.SHUT_WR)
                return s.recv(5)

        with mock.patch.object(console.Session, "run_console", autospec=True) as call:
            self.assertEqual(request(header=b"x" * 36), b"")
            self.assertEqual(request(op=5), b"")
            self.assertEqual(request(rows=121), b"")
            self.assertEqual(request(cols=7), b"")
            with service.slot:
                self.assertEqual(request(), b"CXT1\x01")
            call.assert_not_called()
            self.assertEqual(request(op=2), b"")
            self.assertEqual(call.call_args.args[1:], ("help", 21, 90))
            self.assertEqual(request(op=3), b"")
            self.assertEqual(call.call_args.args[1:], ("projects", 21, 90))
            self.assertEqual(request(op=4), b"")
            self.assertEqual(call.call_args.args[1:], ("development", 21, 90))
        with mock.patch.object(console.subprocess, "Popen", side_effect=OSError("no emulator")):
            self.assertEqual(request(), b"CXT1\x02")
        self.assertFalse((self.kit / "workspace.img").exists())

    def test_framing(self):
        # Exercise split headers, byte-transparent CR, resize, a nonzero exit
        # and an abrupt disconnect without starting an executable.
        service = mock.Mock()
        service.stopping = threading.Event()
        for status in (0, 17, None):
            client, guest = socket.socketpair()
            host, machine = socket.socketpair()
            control = mock.Mock()
            process = mock.Mock()
            process.wait.return_value = process.poll.return_value = 0
            with client, guest, host, machine:
                for sock in (client, guest, host, machine):
                    sock.settimeout(3)
                session = console.Session.__new__(console.Session)
                session.server, session.request = service, guest
                worker = threading.Thread(target=session.bridge, args=(host, control, "tag", process), daemon=True)
                worker.start()
                machine.sendall(b"boot\x1eCXT")
                machine.sendall(b"1:tag\x1fHello")
                data = b""
                while len(data) < 5:
                    n, = struct.unpack("<H", console.read_exact(client, 2))
                    self.assertGreater(n, 0)
                    data += console.read_exact(client, n)
                self.assertEqual(data, b"Hello")
                client.sendall(struct.pack("<HHH", 0, 33, 104) + b"\x04")
                client.sendall(b"\0abc\r")
                self.assertEqual(console.read_exact(machine, 4), b"abc\r")
                control.sendall.assert_called_once_with(b"33 104\n")
                if status is not None:
                    machine.sendall(b"\x1eEXIT:")
                    machine.sendall(b"%03d\x1f" % status)
                machine.shutdown(socket.SHUT_WR)
                self.assertEqual(console.read_exact(client, 3), bytes([0, 0, 1 if status is None else status]))
                worker.join(timeout=3)
                self.assertFalse(worker.is_alive())
