"""Local project exchange with a temporary FAT32 workspace. No account or VM."""
from pathlib import Path
from unittest import mock
import zipfile

from common import ToolTest
import codexprojects as projects
import fat


class CodexProjects(ToolTest):
    def setUp(self):
        super().setUp()
        self.root = Path(self.directory)
        self.kit = self.root / "kit"
        self.source = self.root / "Small Project"
        self.output = self.root / "Edited.zip"
        self.disk = self.kit / "workspace.img"
        self.write("Small Project/src/Код.py", b"print(1)\n")
        self.write("Small Project/.env", b"ignore")
        self.write("Small Project/.git/HEAD", b"ignore")
        self.write("Small Project/node_modules/test", b"ignore")
        self.write("Small Project/README", b"A")
        (self.source / "Empty").mkdir()

    def test_round_trip(self):
        self.assertEqual(projects.projects(self.kit), [])
        self.assertEqual(projects.import_folder(self.source, self.kit), (5, 3))
        self.assertEqual(projects.projects(self.kit), ["Small Project"])
        with self.disk.open("r+b") as image:
            disk = fat.Fat(image)
            self.assertEqual(disk.read("Small Project/src/Код.py"), b"print(1)\n")
            disk.write("Small Project/src/Код.py", b"print(2)\n")
            disk.write("Other/output", b"separate")
            disk.commit()
        self.assertEqual(projects.export_zip(self.output, "Small Project", self.kit), 5)
        self.assertEqual((self.source / "src/Код.py").read_bytes(), b"print(1)\n")
        with zipfile.ZipFile(self.output) as archive:
            self.assertIsNone(archive.testzip())
            self.assertEqual(archive.read("Small Project/src/Код.py"), b"print(2)\n")
            self.assertIn("Small Project/Empty/", archive.namelist())
            self.assertNotIn("Other/output", archive.namelist())
            self.assertNotIn("Small Project/.env", archive.namelist())
        another = self.root / "Another"
        another.mkdir()
        projects.import_folder(another, self.kit)
        self.assertEqual(projects.projects(self.kit), ["Another", "Other", "Small Project"])
        self.assertEqual(projects.export_zip(self.root / "All.zip", kit=self.kit), 8)
        with zipfile.ZipFile(self.root / "All.zip") as archive:
            self.assertEqual(archive.read("Other/output"), b"separate")

    def test_lock_and_conflicts(self):
        with projects.workspace_lock(self.kit):
            with self.assertRaisesRegex(ValueError, "Close"):
                projects.import_folder(self.source, self.kit)
            with self.assertRaisesRegex(ValueError, "Close"):
                projects.export_zip(self.output, kit=self.kit)
        self.assertFalse(self.disk.exists())
        projects.import_folder(self.source, self.kit)
        with self.assertRaisesRegex(ValueError, "already exists"):
            projects.import_folder(self.source, self.kit)
        self.output.write_bytes(b"keep")
        with self.assertRaises(ValueError):
            projects.export_zip(self.output, kit=self.kit)
        self.assertEqual(self.output.read_bytes(), b"keep")
        self.assertEqual(projects.projects(self.kit), ["Small Project"])

    def test_rollback(self):
        self.write("kit/workspace.img", b"old")
        with self.assertRaises(ValueError):
            projects.import_folder(self.source, self.kit)
        self.assertEqual(self.disk.read_bytes(), b"old")
        self.disk.unlink()
        projects.prepare_workspace(self.kit)
        before = self.disk.stat()
        with mock.patch.object(fat.Fat, "write_stream", side_effect=OSError("full")), self.assertRaises(OSError):
            projects.import_folder(self.source, self.kit)
        self.assertEqual(self.disk.stat().st_mtime_ns, before.st_mtime_ns)
        self.assertEqual(projects.projects(self.kit), [])
        self.assertEqual(sorted(x.name for x in self.kit.iterdir()), ["workspace.img", "workspace.lock"])

    def test_invalid_names(self):
        for name in ("..", "NUL", "COM1.txt", "aux.png", "name.", "stuff ", "a/b", "C:temp", "\\x", "a\nb"):
            with self.assertRaises(ValueError):
                projects.segment(name)
        with self.assertRaises(ValueError):
            projects.import_folder(self.root, self.kit)
        with mock.patch.object(projects, "MAX_ENTRIES", 1), self.assertRaises(ValueError):
            projects.import_folder(self.source, self.kit)
        self.assertFalse(self.disk.exists())
