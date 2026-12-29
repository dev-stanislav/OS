"""The offline importer must only modify the requested guest directory."""
import os
from pathlib import Path
import stat
import struct
from unittest import mock

from common import ToolTest
import importexe
import mnfs


class ImportExeTest(ToolTest):
    def setUp(self):
        super().setUp()
        self.disk = Path(self.path('disk.img'))
        self.tool('mnfs.py', 'mkfs', str(self.disk), '--size-mb', '8')
        with mnfs.open_image(self.disk, True) as image:
            v = mnfs.Volume(image, *mnfs.locate(image), write=True)
            parent, name = v.make_parents('/System/Config/passwd')
            v.make_node(parent, name, stat.S_IFREG | 0o644, 0, 0, b'user:x:1000:100:MiniOS:/Users/user:/bin/sh\n')
            v.make_dir(v.inode(mnfs.ROOT), b'Users')
            v.close()
        # Header-only fixture for file transfer, never executed.
        self.data = bytearray(1024)
        self.data[:2] = b'MZ'
        struct.pack_into('<I', self.data, 60, 128)
        struct.pack_into('<4sHH12xHH', self.data, 128, b'PE\0\0', 0x14c, 1, 224, 2)
        struct.pack_into('<H', self.data, 152, 0x10b)
        struct.pack_into('<H', self.data, 152 + 68, 3)
        struct.pack_into('<I', self.data, 152 + 92, 16)
        self.exe = Path(self.write('Проба one.EXE', self.data))

    def test_import_and_preserve_existing(self):
        first = importexe.import_exe(self.disk, self.exe)
        self.assertEqual(first, '/Users/user/Downloads/Windows/Проба one.EXE')
        self.exe.write_bytes(self.data + b'new version')
        second = importexe.import_exe(self.disk, self.exe)
        self.assertEqual(second, '/Users/user/Downloads/Windows/Проба one (2).exe')
        with mnfs.open_image(self.disk) as image:
            v = mnfs.Volume(image)
            old = v.resolve(first)
            self.assertEqual((old.uid, old.gid, stat.S_IMODE(old.mode)), (1000, 100, 0o600))
            self.assertEqual(v.read_file(old), self.data)
            self.assertEqual(v.read_file(v.resolve(second)), self.exe.read_bytes())
            self.assertEqual(v.resolve('/Users/user/Downloads').uid, 1000)
            self.assertEqual(mnfs.fsck(image, *mnfs.locate(image), repair=False), 0)

    def test_reject_invalid_and_managed(self):
        before = self.disk.read_bytes()
        for bad in (b'not Windows', self.data[:200], self.data[:360] + b'\1' + self.data[361:]):
            self.exe.write_bytes(bad)
            with self.assertRaises(ValueError):
                importexe.import_exe(self.disk, self.exe)
            self.assertEqual(self.disk.read_bytes(), before)

    def test_failed_verification_keeps_original(self):
        before = self.disk.read_bytes()
        with mock.patch.object(mnfs, 'fsck', return_value=4):
            with self.assertRaises(ValueError):
                importexe.import_exe(self.disk, self.exe)
        self.assertEqual(self.disk.read_bytes(), before)
        self.assertFalse(any(p.name.startswith('.minios-import-') for p in self.disk.parent.iterdir()))

    def test_in_use_on_windows(self):
        if os.name == 'nt':
            with self.disk.open('rb'), self.assertRaises(OSError):
                importexe.import_exe(self.disk, self.exe)

    def test_unknown_user(self):
        with self.assertRaises(ValueError):
            importexe.import_exe(self.disk, self.exe, 'missing')
        with self.assertRaises(ValueError):
            importexe.import_exe(self.disk, self.exe, '../Shared')
