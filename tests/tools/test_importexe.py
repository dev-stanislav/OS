"""The offline importer must only modify the requested guest directory."""
import os
from pathlib import Path
import shutil
import stat
import struct
import sys
import unittest
import zipfile
from unittest import mock

from common import ROOT, ToolTest
import importexe
import gamepacks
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

    def test_batch_checks_disk_once_and_reserves_names(self):
        other = Path(self.write('App & Notes!.exe', self.data + b'gui'))
        with mock.patch.object(mnfs, 'fsck', wraps=mnfs.fsck) as verify:
            names = importexe.import_exes(self.disk, [self.exe, other, self.exe])
        self.assertEqual(verify.call_count, 1)
        self.assertEqual([Path(n).name for n in names], ['Проба one.EXE', 'App & Notes!.exe', 'Проба one (2).exe'])
        with mnfs.open_image(self.disk) as image:
            v = mnfs.Volume(image)
            self.assertEqual([v.read_file(v.resolve(n)) for n in names], [self.data, self.data + b'gui', self.data])

    def test_game_directory_and_zip(self):
        self.write('Old Game/Game.exe', self.data)
        self.write('Old Game/levels/map.txt', b'level 1')
        folder = Path(self.path('Old Game'))
        archive = Path(self.write('Old Game.zip', gamepacks.pack_directory(folder)))
        names = importexe.import_exes(self.disk, [folder, archive])
        self.assertEqual([Path(n).name for n in names], ['Old Game.zip', 'Old Game (2).zip'])
        with mnfs.open_image(self.disk) as image:
            v = mnfs.Volume(image)
            self.assertEqual(v.read_file(v.resolve(names[1])), archive.read_bytes())
        with zipfile.ZipFile(archive) as package:
            self.assertEqual(package.read('levels/map.txt'), b'level 1')

    def test_untrusted_package_paths(self):
        for key in ('../file', 'd:/folder/dev', '/Users/foo', 'folder/.data', 'reserved:', 'path//x'):
            with self.assertRaises(ValueError):
                gamepacks.clean_name(key)
        with self.assertRaises(ValueError):
            list(gamepacks.listing(b'Path = ..\\unsafe.exe\nSize = 9\n'))
        entries = b'Path = $INSTDIR\\data\\test.bin\nSize = 5\n\nPath = $PLUGINSDIR\\temp.dll\nSize = 1\n'
        self.assertEqual(list(gamepacks.listing(entries)), [('$INSTDIR\\data\\test.bin', 'data/test.bin', '5')])

    def test_malformed_zip_cannot_partially_install(self):
        archive = Path(self.path('Game.zip'))
        with zipfile.ZipFile(archive, 'w') as z:
            z.writestr('Run.exe', self.data)
            z.writestr('../another.file', b'not imported')
        before = self.disk.read_bytes()
        with self.assertRaises(ValueError):
            importexe.import_exes(self.disk, [self.exe, archive])
        self.assertEqual(self.disk.read_bytes(), before)

    def test_bad_file_rolls_back_entire_selection(self):
        other = Path(self.write('bad.exe', b'not Windows'))
        before = self.disk.read_bytes()
        with self.assertRaises(ValueError):
            importexe.import_exes(self.disk, [self.exe, other])
        self.assertEqual(self.disk.read_bytes(), before)
        self.assertFalse(any(p.name.startswith('.minios-import-') for p in self.disk.parent.iterdir()))

    def test_dropped_files_with_spaces_and_unicode(self):
        other = Path(self.write('Next App.exe', self.data + b'2'))
        with mock.patch.dict(os.environ, {'MINIOS_DROP_1': str(self.exe), 'MINIOS_DROP_2': str(other)}), \
                mock.patch.object(importexe.sys, 'argv', ['importexe.py', '--image', str(self.disk), '--from-drop', '2']), \
                mock.patch('builtins.print'):
            importexe.main()
        with mnfs.open_image(self.disk) as image:
            v = mnfs.Volume(image)
            for source in [self.exe, other]:
                node = v.resolve('/Users/user/Downloads/Windows/' + source.name)
                self.assertEqual(v.read_file(node), source.read_bytes())

    def test_failed_verification_keeps_original(self):
        before = self.disk.read_bytes()
        with mock.patch.object(mnfs, 'fsck', return_value=4):
            with self.assertRaises(ValueError):
                importexe.import_exe(self.disk, self.exe)
        self.assertEqual(self.disk.read_bytes(), before)
        self.assertFalse(any(p.name.startswith('.minios-import-') for p in self.disk.parent.iterdir()))

    @unittest.skipUnless(os.name == 'nt', 'Windows drag-and-drop launcher')
    def test_windows_batch_from_another_directory(self):
        package = Path(self.path('MiniOS Plus'))
        disk = package / 'images' / 'luma.img'
        disk.parent.mkdir(parents=True)
        shutil.copyfile(self.disk, disk)
        (package / 'tools').mkdir()
        for file in ['Import EXE.cmd', 'tools/importexe.py', 'tools/mnfs.py', 'tools/gamepacks.py']:
            shutil.copyfile(Path(ROOT) / file, package / file)
        other = Path(self.write('Box 64!.exe', self.data + b'64'))
        env = dict(os.environ)
        env['PATH'] = str(Path(sys.executable).parent) + os.pathsep + env['PATH']
        self.command('cmd.exe', '/d', '/c', 'call', str(package / 'Import EXE.cmd'), self.exe.name, other.name,
                     cwd=self.directory, env=env, input=b'\r\n')
        with mnfs.open_image(disk) as image:
            volume = mnfs.Volume(image)
            for source in (self.exe, other):
                node = volume.resolve('/Users/user/Downloads/Windows/' + source.name)
                self.assertEqual(volume.read_file(node), source.read_bytes())

    def test_in_use_on_windows(self):
        if os.name == 'nt':
            with self.disk.open('rb'), self.assertRaises(OSError):
                importexe.import_exe(self.disk, self.exe)

    def test_unknown_user(self):
        with self.assertRaises(ValueError):
            importexe.import_exe(self.disk, self.exe, 'missing')
        with self.assertRaises(ValueError):
            importexe.import_exe(self.disk, self.exe, '../Shared')
