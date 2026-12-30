"""Installation media, program upload and Wine disk isolation. No downloads."""
from contextlib import ExitStack
from pathlib import Path
import socket
import struct
import sys
import zipfile
from unittest import mock

from common import ToolTest
import desktopview
import fat
import wineimport
import wineview


def pe(machine, kind):
    data = bytearray(512)
    data[:2] = b"MZ"
    struct.pack_into("<I4sH", data, 60, 64, b"PE\0\0", machine)
    struct.pack_into("<H", data, 88, kind)
    return bytes(data)


def iso(boot):
    data = bytearray(24 * 2048)
    for index, number in enumerate(([0] if boot else []) + [1, 255], start=16):
        start = 2048 * index
        data[start:start + 7] = bytes([number]) + b"CD001\1"
        if number == 1:
            struct.pack_into("<I", data, start + 80, 24)
            struct.pack_into("<H", data, start + 128, 2048)
    return bytes(data)


class WineKit(ToolTest):
    def setUp(self):
        super().setUp()
        self.root = Path(self.directory)
        self.kit = self.root / "winevm"
        self.media = self.kit / "media.img"
        self.write("winevm/library.qcow2", b"existing programs")

    def check_library(self):
        self.assertEqual((self.kit / "library.qcow2").read_bytes(), b"existing programs")

    def test_installer_folder(self):
        data = bytes(range(256)) * 8277 + b"tail"
        self.write("Game 97/setup.exe", pe(0x14c, 0x10b))
        self.write("Game 97/data/Дані.bin", data)
        self.write("Game 97/empty.txt", b"")
        (self.root / "Game 97/saves").mkdir()
        wineimport.prepare(self.root / "Game 97", self.kit)
        with self.media.open("rb") as image:
            disk = fat.Fat(image)
            self.assertEqual(disk.read("game 97/SETUP.EXE"), pe(0x14c, 0x10b))
            self.assertEqual(disk.read("Game 97/data/Дані.bin"), data)
            self.assertEqual(disk.read("Game 97/empty.txt"), b"")
            self.assertTrue(disk.find("Game 97/saves").is_dir)
        self.check_library()
        self.assertEqual((self.root / "Game 97/data/Дані.bin").read_bytes(), data)
        wineimport.prepare(self.root / "Game 97/setup.exe", self.kit)
        with self.media.open("rb") as image:
            disk = fat.Fat(image)
            self.assertEqual(disk.read("Setup.exe"), pe(0x14c, 0x10b))
            self.assertFalse(disk.exists("Game 97"))

    def test_cancelled_import(self):
        self.write("winevm/media.img", b"previous")
        self.write("game/setup.bin", b"abcd")
        for path in (self.kit, self.media, self.root):
            with self.assertRaises(ValueError):
                wineimport.prepare(path, self.kit)
        with mock.patch.object(wineimport, "MAX_DATA", 3), self.assertRaises(ValueError):
            wineimport.prepare(self.root / "game", self.kit)
        with mock.patch.object(wineimport, "MAX_ENTRIES", 1), self.assertRaises(ValueError):
            wineimport.prepare(self.root / "game", self.kit)
        with mock.patch.object(fat.Fat, "write_stream", side_effect=OSError("full")), self.assertRaises(OSError):
            wineimport.prepare(self.root / "game", self.kit)
        self.assertEqual(self.media.read_bytes(), b"previous")
        self.check_library()
        self.assertEqual(sorted(p.name for p in self.kit.iterdir()), ["library.qcow2", "media.img"])

    def test_game_zip(self):
        source = self.root / "Games.zip"
        payload = b"tiles" * 300000
        with zipfile.ZipFile(source, "w", compression=zipfile.ZIP_DEFLATED) as package:
            package.writestr("Games/tiles.bin", payload)
            package.writestr("Games/Ігри/Setup.exe", pe(0x14c, 0x10b))
            package.writestr("Games/Saves/", b"")
        wineimport.prepare(source, self.kit)
        with self.media.open("rb") as image:
            disk = fat.Fat(image)
            self.assertEqual(disk.read("Games/tiles.bin"), payload)
            self.assertEqual(disk.read("Games/Ігри/Setup.exe"), pe(0x14c, 0x10b))
            self.assertTrue(disk.find("Games/Saves").is_dir)
        self.assertFalse((self.root / "Games").exists())
        self.check_library()

    def test_bad_zip(self):
        source = self.root / "Games.zip"
        self.write("winevm/media.img", b"old")
        for path in ("../setup.exe", r"folder\..\item", "GAMES", "games/a", "C:/test", "/abs", "item:n"):
            with zipfile.ZipFile(source, "w") as package:
                package.writestr("games/A", b"x")
                package.writestr(path, b"y")
            with self.assertRaises(ValueError):
                wineimport.prepare(source, self.kit)
        source.write_bytes(b"not a ZIP")
        with self.assertRaises(ValueError):
            wineimport.prepare(source, self.kit)
        self.assertEqual(self.media.read_bytes(), b"old")
        self.check_library()

    def test_image(self):
        source = self.root / "Disc.ISO"
        for boot in (False, True):
            source.write_bytes(iso(boot))
            wineimport.prepare(source, self.kit)
            self.assertEqual(self.media.read_bytes(), iso(boot))
        for damaged in (b"other", bytes(24 * 2048), iso(False)[:-2048], iso(True).replace(b"\xffCD001", b"\2CD001")):
            source.write_bytes(damaged)
            with self.assertRaises(ValueError):
                wineimport.prepare(source, self.kit)
            self.assertEqual(self.media.read_bytes(), iso(True))
        self.check_library()

    def test_upload(self):
        msi = b"\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1" + bytes(504)
        for mode, program in ((1, pe(0x14c, 0x10b)), (1, pe(0x8664, 0x20b)), (2, msi)):
            caller, guest = socket.socketpair()
            with caller, guest:
                caller.settimeout(3)
                caller.sendall(struct.pack("<I", len(program)) + program)
                wineview.receive(guest, self.media, mode)
                self.assertEqual(desktopview.read_exact(caller, 5), b"WVM1\3")
            with self.media.open("rb") as image:
                disk = fat.Fat(image)
                self.assertEqual(disk.read("Setup." + wineview.MEDIA[mode]), program)
            self.media.unlink()
        self.check_library()

    def test_reject_upload(self):
        for mode, program in ((1, b"MZ"), (1, pe(0x14c, 0x20b)), (1, pe(0xaa64, 0x20b)), (2, pe(0x14c, 0x10b)),
                              (2, bytes(512)), (1, b""), (1, None)):
            caller, guest = socket.socketpair()
            with caller, guest, self.assertRaises(OSError):
                length = len(program) if program is not None else wineview.LIMIT + 1
                caller.sendall(struct.pack("<I", length) + (program or b""))
                wineview.receive(guest, self.media, mode)
            self.assertFalse(self.media.exists())
        self.check_library()

    def test_launch(self):
        self.write("winevm/media.img", b"previous")
        session = wineview.WineSession.__new__(wineview.WineSession)
        session.mode = 0
        session.server = mock.Mock(kit=self.kit, emulator=sys.executable, accelerated=False, disposable=True)
        with ExitStack() as resources:
            trial = session.command(1234, "d" * 32, resources)
        self.assertEqual(trial.count("-drive"), 2)
        self.assertNotIn("library.qcow2", " ".join(trial))
        self.assertNotIn("media.img", " ".join(trial))
        self.assertEqual(sum("snapshot=on" in x for x in trial), 2)
        args = ("qemu", 1234, "c" * 32, False, False)
        for media, drive in (("desktop", "media.img"), ("bad", None), ("exe", "../media.img"),
                             ("files", "file,media.img"), ("msi", None)):
            with self.assertRaises(ValueError):
                wineview.command(*args, media, drive)
        run = wineview.command(*args, "files", "media.img")
        self.assertIn("file=library.qcow2,if=virtio,format=qcow2", run)
        self.assertIn("file=media.img,if=virtio,format=raw,readonly=on", run)
        for command in (trial, run):
            self.assertEqual(command[command.index("-nic") + 1], "none")
            self.assertNotIn("-netdev", command)
            self.assertNotIn("-virtfs", command)
            self.assertIn("none,id=silent", command)
            self.assertEqual(command[command.index("-display") + 1], "none")
        self.check_library()
