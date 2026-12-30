"""Steam system images, persistence, and the display protocol. No downloads."""
from pathlib import Path
import socket
import struct
import sys
import threading
from unittest import mock

from common import ToolTest
import desktopkit
import desktopview
import ubuntukit
import steamview


def disk(size):
    header = bytearray(104)
    struct.pack_into(">4sI", header, 0, b"QFI\xfb", 3)
    struct.pack_into(">Q", header, 24, size << 30)
    return header


class SteamKit(ToolTest):
    def test_inputs(self):
        packages = desktopkit.packages(ubuntukit.SOURCE / "alpine.lock")
        self.assertIn(ubuntukit.KERNEL, packages)
        self.assertIn("e2fsprogs", " ".join(packages))
        for url, size, digest in {**ubuntukit.FILES, **ubuntukit.STEAM, **packages}.values():
            self.assertTrue(url.startswith("https://"))
            self.assertLess(size, 50 << 20)
            self.assertRegex(digest, "^[0-9a-f]{64}$")
        self.assertNotIn("library.qcow2", ubuntukit.ARTIFACTS)
        self.assertNotIn(b"mkfs", ubuntukit.source("init"))

    def test_disks(self):
        folder = Path(self.directory)
        for name in ("kernel", "initrd.gz"):
            self.write(name, b"kit")
        self.write("base.qcow2", disk(8))
        self.write("empty.qcow2", disk(32))
        self.assertTrue(steamview.available(folder))
        driver = steamview.SteamDriver(sys.executable, folder)
        self.addCleanup(driver.stop)
        self.assertTrue(driver.option.startswith("steamvm="))
        target = folder / "library.qcow2"
        self.assertFalse(target.exists())
        with mock.patch.object(desktopview.subprocess, "Popen", side_effect=OSError("no emulator")) as start:
            for req, expected in ((b"x" * 37, b""), (driver.hello + b"\1", b""), (driver.hello + b"\0", b"SVM1\1")):
                with driver.slot, socket.create_connection(driver.server_address, 3) as stream:
                    stream.sendall(req)
                    self.assertEqual(stream.recv(5), expected)
            self.assertFalse(target.exists())
            start.assert_not_called()
            with socket.create_connection(driver.server_address, 3) as stream:
                stream.sendall(driver.hello + b"\0")
                self.assertEqual(stream.recv(5), b"SVM1\2")
        self.assertEqual(target.read_bytes(), disk(32))
        data = disk(32) + b"persistent data"
        target.write_bytes(data)
        ubuntukit.library(folder)
        self.assertEqual(target.read_bytes(), data)
        for offset, value in ((8, 104), (16, 8), (72, 4)):
            bad = disk(32)
            struct.pack_into(">I" if offset == 16 else ">Q", bad, offset, value)
            target.write_bytes(bad)
            with self.assertRaises(OSError):
                ubuntukit.library(folder)
            self.assertEqual(target.read_bytes(), bad)
        target.write_bytes(b"do not overwrite")
        with self.assertRaises(OSError):
            ubuntukit.library(folder)
        self.assertEqual(target.read_bytes(), b"do not overwrite")

    def test_launch(self):
        build = ubuntukit.builder("qemu", False)
        run = steamview.command("qemu", 1248, "a" * 32, True, False)
        trial = steamview.command("qemu", 1248, "a" * 32, False, True)
        for args in (build, run, trial):
            self.assertIn("none,id=silent", args)
            self.assertEqual(args[args.index("-display") + 1], "none")
            self.assertNotIn("hostfwd", " ".join(args))
            self.assertNotIn("-virtfs", args)
            self.assertNotIn("-fsdev", args)
        self.assertEqual(build.count("-drive"), 3)
        self.assertIn("readonly=on", build[build.index("-drive") + 1])
        self.assertNotIn("library.qcow2", " ".join(build + trial))
        self.assertEqual(run.count("-drive"), 2)
        self.assertIn("whpx", run)
        self.assertNotIn("whpx", trial)
        self.assertIn("file=base.qcow2,if=virtio,format=qcow2,snapshot=on", run)
        self.assertIn("file=library.qcow2,if=virtio,format=qcow2", run)
        self.assertEqual(sum("snapshot=on" in x for x in trial), 2)

    def test_progress(self):
        requester, client = socket.socketpair()
        channel, machine = socket.socketpair()
        with requester, client, channel, machine:
            for sock in (requester, client, channel, machine):
                sock.settimeout(3)
            session = steamview.SteamSession.__new__(steamview.SteamSession)
            session.request, session.server = client, mock.Mock()
            session.server.stopping = threading.Event()
            worker = threading.Thread(target=session.frames, args=(channel,), daemon=True)
            worker.start()
            for data in (struct.pack("<II", 0xffffffff, 3125), b"\3\0\0\0jpg", bytes(4)):
                requester.sendall(bytes(4))
                self.assertEqual(desktopview.read_exact(machine, 4), bytes(4))
                machine.sendall(data)
                self.assertEqual(desktopview.read_exact(requester, len(data)), data)
            session.server.stopping.set()
            worker.join(2)
            self.assertFalse(worker.is_alive())
