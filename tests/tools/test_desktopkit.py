"""Bounded package manifest and Linux framebuffer transport. No downloads."""
import hashlib
from pathlib import Path
import socket
import struct
import sys
import threading
from unittest import mock

from common import ToolTest
import desktopkit
import desktopview as view


class DesktopKit(ToolTest):
    def test_manifest(self):
        rows = desktopkit.packages()
        self.assertTrue(any(name.startswith("telegram-desktop-") for name in rows))
        self.assertTrue(any(name.startswith("xvfb-") for name in rows))
        self.assertTrue(all(url.startswith(desktopkit.REPO) for url, _, _ in rows.values()))
        one = "%s 100 main input.apk\n" % hashlib.sha256(b"test").hexdigest()
        for wrong in (one + one, one.replace("input", "../input"), one.replace("main", "other"),
                      one.replace("100", "0"), one[2:], ""):
            with self.assertRaises(ValueError):
                desktopkit.packages(Path(self.write("bad.lock", wrong.encode())))

    def test_image(self):
        path = Path(self.write("apps.img", bytes(96)))
        with self.assertRaises(ValueError):
            desktopkit.finish(path)
        header = b"hsqs" + bytes(36) + struct.pack("<Q", 180 << 20) + bytes(48)
        path.write_bytes(header)
        with self.assertRaises(ValueError):
            desktopkit.finish(path)

    def test_qemu(self):
        args = view.command("qemu", 1234, "a" * 32, True)
        self.assertEqual(args[args.index("-display") + 1], "none")
        self.assertIn("none,id=silent", args)
        self.assertEqual(args.count("-drive"), 1)
        self.assertIn("readonly=on", args[args.index("-drive") + 1])
        self.assertIn("host=127.0.0.1,port=1234,server=off", args[args.index("-chardev") + 1])
        self.assertFalse(any(word in " ".join(args) for word in ("hostfwd", "-virtfs", "-fsdev", "-vnc")))
        self.assertNotIn("whpx", view.command("qemu", 1234, "b" * 32, False))

    def test_fixed_client(self):
        for name in ("apps.img", "kernel", "initrd.gz"):
            self.write(name, b"image")
        driver = view.DesktopDriver(sys.executable, Path(self.directory))
        self.addCleanup(driver.stop)

        def send(data):
            with socket.create_connection(driver.server_address, timeout=3) as sock:
                sock.sendall(data)
                sock.shutdown(socket.SHUT_WR)
                return sock.recv(5)

        with mock.patch.object(view.subprocess, "Popen", side_effect=OSError("no emulator")) as run:
            self.assertEqual(send(b"X" * 37), b"")
            self.assertEqual(send(driver.hello + b"\x01"), b"")
            with driver.slot:
                self.assertEqual(send(driver.hello + b"\0"), b"LXA1\x01")
            run.assert_not_called()
            self.assertEqual(send(driver.hello + b"\0"), b"LXA1\x02")

    def test_frames(self):
        for fault in ("events", "frame", "stop"):
            requester, client = socket.socketpair()
            channel, machine = socket.socketpair()
            with requester, client, channel, machine:
                for sock in (requester, client, channel, machine):
                    sock.settimeout(3)
                session = view.DesktopSession.__new__(view.DesktopSession)
                session.request, session.server = client, mock.Mock()
                session.server.stopping = threading.Event()
                worker = threading.Thread(target=session.frames, args=(channel,), daemon=True)
                worker.start()
                for reply in (b"jpeg", b""):
                    event = struct.pack("<IBBHHHI", 1, 0, 0, 123, 238, 0, 0)
                    requester.sendall(event)
                    self.assertEqual(view.read_exact(machine, len(event)), event)
                    message = struct.pack("<I", len(reply)) + reply
                    machine.sendall(message)
                    self.assertEqual(view.read_exact(requester, len(message)), message)
                if fault == "events":
                    requester.sendall(struct.pack("<I", view.MAX_EVENTS + 1))
                elif fault == "frame":
                    requester.sendall(bytes(4))
                    self.assertEqual(view.read_exact(machine, 4), bytes(4))
                    machine.sendall(struct.pack("<I", view.MAX_FRAME + 1))
                else:
                    session.server.stopping.set()
                worker.join(timeout=2)
                self.assertFalse(worker.is_alive())
