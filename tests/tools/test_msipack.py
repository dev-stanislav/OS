"""Only MSI data is imported. No setup actions or host extraction paths."""
import io
from pathlib import Path
import unittest
from unittest import mock
import zipfile

from common import ToolTest
import gamepacks
import importexe
import msipack


class MsiTest(ToolTest):
    def setUp(self):
        super().setUp()
        self.dirs = [('TARGETDIR', '', 'SourceDir'), ('ProgramFilesFolder', 'TARGETDIR', 'PFiles'),
                     ('app', 'ProgramFilesFolder', 'ARCADE~1|Arcade Suite:source'), ('here', 'app', '.'),
                     ('level', 'here', 'Levels')]
        self.components = [('program', 'here'), ('assets', 'level')]
        self.files = [('map_key', 'assets', 'map.dat', '3', '2'),
                      ('exe_key', 'program', 'GAME~1.EXE|Test game.exe', '2', '1')]
        self.media = [('2', '#games.cab')]

    def plan(self):
        return msipack.plan(self.dirs, self.components, self.files, self.media)

    def test_order_and_long_names(self):
        self.assertEqual(self.plan(), {'games.cab': [('exe_key', 'Arcade Suite/Test game.exe', 2),
                                                     ('map_key', 'Arcade Suite/Levels/map.dat', 3)]})
        self.media = [('2', '#end.cab'), ('1', '#first.cab')]
        self.assertEqual(list(self.plan()), ['first.cab', 'end.cab'])

    def test_reject_incomplete_or_external_media(self):
        for media in ([('1', '#x')], [('2', 'files.cab')], [('2', '')], [('1', '#a'), ('2', '#a')]):
            self.media = media
            with self.assertRaises(ValueError):
                self.plan()

    def test_reject_invalid_layout(self):
        for row in (('level', 'here', '..'), ('level', 'level', 'loop'), ('level', 'none', 'missing'),
                    ('level', 'here', 'X|bad/name'), ('level', 'here', 'bad\\name')):
            self.dirs[-1] = row
            with self.assertRaises(ValueError):
                self.plan()

    def test_reject_duplicates_and_oversized_entries(self):
        for row in (('exe_key', 'program', 'a', '0', '2'), ('x', 'program', 'b', '-1', '2'),
                    ('x', 'program', 'c', '1', '1'), ('x', 'assets', 'd', str(gamepacks.LIMIT), '2')):
            self.files[0] = row
            with self.assertRaises(ValueError):
                self.plan()

    def test_conversion_and_size_checks(self):
        src = Path(self.path('Arcade.MSI'))
        src.write_bytes(bytes.fromhex('d0cf11e0a1b11ae1') + bytes(128))
        listing = b'Path = exe_key\nSize = 2\n\nPath = map_key\nSize = 3\n'
        with mock.patch.object(msipack, 'Database') as db, \
                mock.patch.object(gamepacks, 'seven_zip', return_value='7z'), \
                mock.patch.object(gamepacks, 'output') as output:
            db.return_value.tables.return_value = self.dirs, self.components, self.files, self.media
            db.return_value.cabinets.return_value = {'games.cab': b'archive'}
            output.side_effect = [listing, b'MZabc']
            name, data, sidecar = importexe.prepare(src)
            self.assertEqual(name, 'Arcade.zip')
            self.assertIsNone(sidecar)
            with zipfile.ZipFile(io.BytesIO(data)) as z:
                self.assertEqual(z.read('Arcade Suite/Test game.exe'), b'MZ')
                self.assertEqual(z.read('Arcade Suite/Levels/map.dat'), b'abc')
            output.side_effect = [listing.replace(b'map_key', b'other')]
            with self.assertRaisesRegex(ValueError, 'file keys'):
                importexe.prepare(src)
            output.side_effect = [listing, b'MZ']
            with self.assertRaisesRegex(ValueError, 'Incomplete'):
                importexe.prepare(src)


if __name__ == '__main__':
    unittest.main()
