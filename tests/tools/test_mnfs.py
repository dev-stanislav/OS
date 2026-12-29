"""tools/mnfs.py: files, checking and repair, updates, import of 0.1 images."""
import os
import random
import stat
import struct
import unittest

from common import ToolTest
import mnfs


class VolumeTest(ToolTest):
    def make(self, size_mb=8, *options):
        image = self.path("disk.img")
        self.tool("mnfs.py", "mkfs", image, "--size-mb", str(size_mb), "--label", "Test", *options)
        return image

    def volume(self, write=True):
        image = mnfs.open_image(self.path("disk.img"), write=write)
        self.addCleanup(image.close)
        return mnfs.Volume(image, *mnfs.locate(image), write=write)


class MnfsTest(VolumeTest):
    def test_put_get_replace(self):
        image = self.make()
        generator = random.Random(1)
        for size in (0, 1, 160, 161, 4096, 1234567):
            data = generator.randbytes(size)
            self.write("in", data)
            self.tool("mnfs.py", "put", image, self.path("in"), "/a/b/file")
            self.tool("mnfs.py", "get", image, "/a/b/file", self.path("out"))
            self.assertEqual(self.read("out"), data)
            self.assertEqual(self.tool("mnfs.py", "fsck", image), b"clean" + os.linesep.encode())

    def test_devices_are_refused(self):
        if os.path.exists("/dev/null"):
            self.tool("mnfs.py", "mkfs", "/dev/null", "--size-mb", "8", status=1)

    def test_fsck_repairs(self):
        """Damage in many places: after -y the volume is clean and usable."""
        image = self.make(8, "--inodes-per-group", "256")
        volume = self.volume()
        parent, _ = volume.make_parents("/many/x")
        for i in range(200):
            volume.make_node(parent, b"file %d" % i, stat.S_IFREG | 0o644, 0, 0, b"%d" % i * (i * 9))
        volume.close()
        good = self.read("disk.img")
        table, data = volume.sb.bitmap(0) + 2, volume.sb.data_start(0)
        used = [2, volume.sb.orphan_start, table - 2, table - 1] + \
            list(range(table, table + 14)) + list(range(data, data + 30))
        generator = random.Random(2)
        changed = 0
        for round_ in range(40):
            bad = bytearray(good)
            for _ in range(1 + round_ % 5):
                block = generator.choice(used)
                at = block * 4096 + generator.randrange(4096)
                for i in range(generator.choice((1, 4, 300))):
                    bad[at + i] = generator.randrange(256)
            self.write("disk.img", bytes(bad))
            with mnfs.open_image(image, write=True) as handle:
                first = mnfs.fsck(handle, 0, len(bad), True, lambda text: None)
            changed += first == 1
            self.assertIn(first, (0, 1))
            self.assertEqual(self.tool("mnfs.py", "fsck", image), b"clean" + os.linesep.encode())
        self.assertGreater(changed, 10)

    def test_fsck_inode_marked_free(self):
        image = self.make()
        self.write("in", b"precious" * 1000)
        self.tool("mnfs.py", "put", image, self.path("in"), "/precious")
        volume = self.volume()
        ino = volume.resolve("/precious").ino
        mnfs.set_bits(volume.bitmap(0, True), ino - 1, 1, False)
        volume.groups[0][1] += 1
        volume.dirty.add(volume.sb.bitmap(0) + 1)
        volume.dirty_groups.add(0)
        volume.close()
        volume.image.close()
        self.assertIn(b"marked free", self.tool("mnfs.py", "fsck", image, status=4))
        self.tool("mnfs.py", "fsck", "-y", image, status=1)
        self.assertEqual(self.tool("mnfs.py", "fsck", image), b"clean" + os.linesep.encode())
        self.assertEqual(self.tool("mnfs.py", "cat", image, "/precious"), b"precious" * 1000)


class SyncTest(ToolTest):
    """The build's new files against what the user did inside MiniOS."""

    def setUp(self):
        super().setUp()
        self.image = self.path("disk.img")
        self.tool("mnfs.py", "mkfs", self.image, "--size-mb", "8")
        self.files = {"/System/Programs/ls": b"ls 1", "/System/Config/network.conf": b"dhcp",
                      "/System/Programs/old": b"obsolete", "/Applications/Notes.miniapp/app.json": b"{1}",
                      "/Applications/Clock.miniapp/app.json": b"{clock}", "/Users/Shared/Welcome.txt": b"hi"}
        self.sync()

    def sync(self):
        lines = ["dir\t/%s\t0755\t0\t0" % d for d in
                 ("System", "System/Programs", "System/Config", "Applications", "Users", "Users/Shared")]
        for path, data in self.files.items():
            source = self.write("stage" + path, data)
            lines.append("file\t%s\t0644\t0\t0\t%s" % (path, source))
        lines.append("link\t/bin\t0777\t0\t0\t/System/Programs")
        self.write("manifest", ("\n".join(lines) + "\n").encode())
        text = self.tool("mnfs.py", "sync", self.image, "--manifest", self.path("manifest")).decode()
        self.assertEqual(self.tool("mnfs.py", "fsck", self.image), b"clean" + os.linesep.encode())
        return text

    def put(self, path, data):
        self.tool("mnfs.py", "put", self.image, self.write("in", data), path)

    def cat(self, path):
        return self.tool("mnfs.py", "cat", self.image, path)

    def remove(self, path):
        with mnfs.open_image(self.image, write=True) as image:
            volume = mnfs.Volume(image, *mnfs.locate(image), write=True)
            parent, name = volume.make_parents(path)
            volume.remove(parent, name)
            volume.close()

    def missing(self, path):
        self.tool("mnfs.py", "cat", self.image, path, status=1)

    def test_nothing_to_do(self):
        before = self.read("disk.img")
        self.assertIn("0 new, 0 updated, 0 removed, 0 kept", self.sync())
        after = self.read("disk.img")
        self.assertEqual(before[mnfs.BLOCK * 3:-mnfs.BLOCK], after[mnfs.BLOCK * 3:-mnfs.BLOCK])

    def test_updates(self):
        self.files["/System/Programs/ls"] = b"ls 2"
        self.files["/System/Programs/new"] = b"new"
        self.files["/System/Config/network.conf"] = b"dhcp 2"
        del self.files["/System/Programs/old"]
        text = self.sync()
        self.assertIn("1 new, 2 updated, 1 removed, 0 kept", text)
        self.assertEqual(self.cat("/System/Programs/ls"), b"ls 2")
        self.assertEqual(self.cat("/System/Config/network.conf"), b"dhcp 2")
        self.missing("/System/Programs/old")

    def test_user_changes_survive(self):
        self.put("/System/Config/network.conf", b"static 10.0.0.2")
        self.put("/Users/Shared/Welcome.txt", b"my notes")
        self.put("/Users/Shared/Own.txt", b"own")
        self.put("/System/Programs/ls", b"patched")
        self.remove("/Applications/Clock.miniapp/app.json")
        self.files["/System/Config/network.conf"] = b"dhcp 2"
        self.sync()
        self.assertEqual(self.cat("/System/Config/network.conf"), b"static 10.0.0.2")
        self.assertEqual(self.cat("/Users/Shared/Welcome.txt"), b"my notes")
        self.assertEqual(self.cat("/Users/Shared/Own.txt"), b"own")
        self.assertEqual(self.cat("/System/Programs/ls"), b"ls 1")      # belongs to the system
        self.missing("/Applications/Clock.miniapp/app.json")
        # Still remembered as changed at the next update, and when it goes away.
        self.files["/System/Config/network.conf"] = b"dhcp 3"
        self.sync()
        del self.files["/System/Config/network.conf"]
        del self.files["/Users/Shared/Welcome.txt"]
        self.sync()
        self.assertEqual(self.cat("/System/Config/network.conf"), b"static 10.0.0.2")
        self.assertEqual(self.cat("/Users/Shared/Welcome.txt"), b"my notes")

    def test_system_repairs_itself(self):
        self.remove("/System/Programs/ls")
        self.assertIn("1 new", self.sync())
        self.assertEqual(self.cat("/System/Programs/ls"), b"ls 1")

    def test_bad_manifest(self):
        for line in ("file\t/a/../b\t0644\t0\t0\tx", "nonsense", "dir\trelative\t0755\t0\t0"):
            self.write("manifest", line.encode())
            self.tool("mnfs.py", "sync", self.image, "--manifest", self.path("manifest"), status=1)


def old_image(nodes):
    """A disk of MiniOS 0.1: nodes are (used, directory, owner, mode, parent, name, data)."""
    record = struct.Struct("<B3xIBxHb25sH1025s3x")
    raw = b"".join(record.pack(used, kind, owner, mode, parent, name, len(data), data)
                   for used, kind, owner, mode, parent, name, data in nodes)
    raw += bytes(record.size * (32 - len(nodes)))
    head = struct.pack("<4I", 0x53464E4D, 1, record.size, 32)
    return bytes(512) + head.ljust(512, b"\0") + raw + bytes(65536)


class ImportTest(VolumeTest):
    def test_import(self):
        self.make()
        self.write("old.img", old_image([
            (1, 1, 0, 0o755, -1, b"/", b""),
            (1, 0, 0, 0o644, 0, b"readme.txt", b"MiniOS disk filesystem. Files survive reboot."),
            (1, 1, 1, 0o700, 0, b"docs", b""),
            (1, 0, 1, 0o600, 2, b"note.txt", b"a note"),
            (0, 0, 0, 0o644, 0, b"deleted", b"gone"),
            (1, 0, 0, 0o644, 9, b"lost parent", b"still here"),
            (1, 1, 0, 0o755, 7, b"loop", b""),
            (1, 1, 0, 0o755, 6, b"loop2", b""),
            (1, 0, 0, 0o644, 7, b"../evil", b"x" * 1024),
        ]))
        image, old = self.path("disk.img"), self.path("old.img")
        self.assertIn(b"imported 3 files", self.tool("mnfs.py", "import-v1", image, old))
        base = "/Users/Shared/Imported"
        self.assertEqual(self.tool("mnfs.py", "cat", image, base + "/docs/note.txt"), b"a note")
        self.assertEqual(self.tool("mnfs.py", "cat", image, base + "/lost parent"), b"still here")
        dump = self.tool("mnfs.py", "dump", image).decode()
        self.assertIn("- 0600 1000 100 1 6", dump)
        self.assertIn(".._evil", dump)
        self.assertNotIn("deleted", dump)
        self.assertNotIn("readme.txt", dump)
        self.tool("mnfs.py", "fsck", image)
        # A second import adds nothing.
        self.assertIn(b"imported 0 files", self.tool("mnfs.py", "import-v1", image, old))

    def test_not_an_old_image(self):
        self.make()
        self.write("old.img", bytes(4096))
        self.tool("mnfs.py", "import-v1", self.path("disk.img"), self.path("old.img"), status=1)


if __name__ == "__main__":
    unittest.main()
