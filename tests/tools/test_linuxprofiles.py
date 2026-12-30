"""The opt-in profile switches, separate home volumes and temporary modes."""
from contextlib import ExitStack
from pathlib import Path
import socket
import struct
import sys
from unittest import mock

from common import ToolTest
import codexconsole
import linuxprofiles as profiles


class Profiles(ToolTest):
    def setUp(self):
        super().setUp()
        self.system = Path(self.directory) / "shared"
        self.app = Path(self.directory) / "app"
        self.write("shared/kernel", b"profile kernel")
        self.write("shared/drivers.gz", b"drivers")
        seed = bytearray(104)
        struct.pack_into(">4sI", seed, 0, b"QFI\xfb", 3)
        struct.pack_into(">Q", seed, 24, profiles.SIZE)
        self.write("shared/empty.qcow2", seed)
        self.write("app/initrd.gz", b"base")
        self.write("app/kernel", b"normal kernel")
        self.write("app/tools.img", b"tools")

    def test_choice(self):
        self.assertFalse(profiles.active("telegram", False, self.system))
        profiles.settings({"telegram"}, self.system)
        self.assertTrue(profiles.active("telegram", False, self.system))
        self.assertFalse(profiles.active("telegram", True, self.system))
        self.assertFalse(profiles.active("codex", False, self.system))
        with self.assertRaises(ValueError):
            profiles.settings({"development"}, self.system)
        profiles.settings(set(), self.system)
        self.assertEqual(profiles.selected(self.system), set())
        self.assertFalse((self.app / "profile.qcow2").exists())

    def test_disk(self):
        def attach():
            args = ["-kernel", "kernel", "-initrd", "initrd.gz"]
            with ExitStack() as resources:
                profiles.attach(args, self.app, resources, self.system)
                path = Path(args[3])
                self.assertEqual(path.read_bytes(), b"basedrivers")
                self.assertEqual(args[1], str(self.system / "kernel"))
                self.assertEqual(args[-1], "file=profile.qcow2,if=virtio,format=qcow2")
            self.assertFalse(path.exists())
        attach()
        disk = self.app / "profile.qcow2"
        seed = (self.system / profiles.SEED).read_bytes()
        self.assertEqual(disk.read_bytes(), seed)
        disk.write_bytes(seed + b"keep")
        attach()
        profiles.settings(set(), self.system)
        self.assertEqual(disk.read_bytes(), seed + b"keep")
        self.assertEqual((self.system / profiles.SEED).read_bytes(), seed)
        disk.write_bytes(b"unrecognized")
        with self.assertRaises(OSError):
            attach()
        self.assertEqual(disk.read_bytes(), b"unrecognized")

    def test_modes(self):
        for disposable, persistent in ((False, True), (True, True), (False, False)):
            service = codexconsole.ConsoleDriver(sys.executable, self.app, disposable=disposable, persistent=persistent)
            try:
                for op, mode in enumerate(codexconsole.MODES):
                    with mock.patch.object(profiles, "attach") as attach, \
                         mock.patch.object(codexconsole.subprocess, "Popen", side_effect=OSError("not installed")), \
                         socket.create_connection(service.server_address, 5) as stream:
                        stream.sendall(service.hello + struct.pack("<BHH", op, 25, 80))
                        self.assertEqual(codexconsole.read_exact(stream, 5), b"CXT1\2")
                        expected = persistent and not disposable and mode in ("projects", "interactive")
                        self.assertEqual(attach.called, expected, mode)
            finally:
                service.stop()
