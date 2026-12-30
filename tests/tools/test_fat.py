"""tools/fat.py against mtools and fsck.fat."""
import io
import os
import random
import unittest

from common import ToolTest, needs
import fat


class FatTest(ToolTest):
    def make(self, size_mb=34):
        image = self.path("fat.img")
        self.tool("fat.py", "mkfs", image, "--size-mb", str(size_mb), "--label", "BOOT")
        return image

    def put(self, image, path, data):
        self.tool("fat.py", "put", image, self.write("in", data), path)

    def test_stream(self):
        class Source(io.BytesIO):
            def read(self, size=-1):
                if not 0 <= size <= 1 << 20:
                    raise AssertionError("unbounded read")
                return super().read(size)

        image = self.make()
        with fat.open_image(image, write=True) as handle:
            volume = fat.Fat(handle)
            volume.write("a", b"old")
            before = volume.table.copy()
            with self.assertRaises(fat.FatError):
                volume.write_stream("a", Source(b"tiny"), 2000)
            self.assertEqual(volume.table, before)
            self.assertEqual(volume.read("a"), b"old")
            # Make a hole and force allocation to span two separate runs.
            volume.write("b", b"1")
            volume.write("c", b"2")
            hole = volume.find("b").cluster
            volume.remove("b")
            volume.next = hole
            data = bytes(range(255)) * 9545
            volume.write_stream("a", Source(data), len(data))
            volume.commit()
            reopened = fat.Fat(handle)
            self.assertEqual(reopened.read("a"), data)
            self.assertEqual(reopened.read("c"), b"2")
            self.assertFalse(reopened.exists("b"))

    @needs("fsck.fat", "mcopy", "mdir")
    def test_mtools_agree(self):
        image, generator = self.make(), random.Random(3)
        files = {"/KERNEL": generator.randbytes(700000), "/dir/Long file name.config": b"text",
                 "/dir/Українська назва.txt": generator.randbytes(5000), "/dir/sub/empty": b"",
                 "/dir/long file name 2.config": b"2"}
        for path, data in files.items():
            self.put(image, path, data)
        self.put(image, "/KERNEL", files["/KERNEL"][:1000])     # replaced by a shorter one
        files["/KERNEL"] = files["/KERNEL"][:1000]
        self.command("fsck.fat", "-n", image)
        environment = dict(os.environ, LC_ALL="C.UTF-8", MTOOLS_SKIP_CHECK="1")
        for path, data in files.items():
            self.command("mcopy", "-n", "-o", "-i", image, "::" + path, self.path("out"), env=environment)
            self.assertEqual(self.read("out"), data)
            self.assertEqual(self.tool("fat.py", "cat", image, path), data)
        self.assertIn(b"BOOT", self.command("mdir", "-i", image, "::/"))
        # And the other way round.
        self.command("mmd", "-i", image, "::From mtools", env=environment)
        self.command("mcopy", "-i", image, self.path("in"), "::From mtools/Файл", env=environment)
        self.assertEqual(self.tool("fat.py", "cat", image, "/from MTOOLS/файл"), self.read("in"))
        self.tool("fat.py", "rm", image, "/dir/sub/empty")
        self.tool("fat.py", "rm", image, "/dir/sub")
        self.tool("fat.py", "rm", image, "/dir", status=1)
        self.command("fsck.fat", "-n", image)

    @needs("fsck.fat")
    def test_many_and_full(self):
        image = self.make()
        with fat.open_image(image, write=True) as handle:
            volume = fat.Fat(handle)
            for i in range(120):
                volume.write("/some directory/a long name number %d.txt" % i, b"%d" % i * i)
            volume.commit()
            free = sum(1 for v in volume.table[2:volume.end] if not v & fat.END)
            with self.assertRaises(fat.FatError):
                volume.write("/huge", bytes((free + 1) * volume.cluster_size))
        self.command("fsck.fat", "-n", image)
        self.assertEqual(len(self.tool("fat.py", "ls", image, "/some directory").splitlines()), 120)

    def test_refusals(self):
        image = self.make()
        for path in ("/a?b", "/trailing."):
            self.put_fails(image, path)
        self.tool("fat.py", "cat", image, "/missing", status=1)
        self.write("zero.img", bytes(1 << 20))
        self.tool("fat.py", "ls", self.path("zero.img"), status=1)
        self.tool("fat.py", "mkfs", self.path("small.img"), "--size-mb", "10", status=1)
        if os.path.exists("/dev/null"):
            self.tool("fat.py", "mkfs", "/dev/null", status=1)

    def put_fails(self, image, path):
        self.tool("fat.py", "put", image, self.write("in", b"x"), path, status=1)

    def test_damage(self):
        """Random damage gives errors, never an endless loop or another crash."""
        image, generator = self.make(), random.Random(4)
        for i in range(20):
            self.put(image, "/directory/file number %d" % i, bytes(3000))
        good = self.read("fat.img")
        start = 32 * 512
        for _ in range(150):
            bad = bytearray(good)
            for _ in range(5):
                place = generator.choice((0, start, start + 2 * fat.SECTOR * 600))
                bad[place + generator.randrange(600)] = generator.randrange(256)
            self.write("fat.img", bytes(bad))
            with fat.open_image(image, write=True) as handle:
                try:
                    volume = fat.Fat(handle)
                    for entry in volume.entries(volume.root):
                        if entry.is_dir:
                            volume.entries(entry.cluster)
                    volume.write("/directory/new", bytes(5000))
                    volume.commit()
                except fat.FatError:
                    pass


if __name__ == "__main__":
    unittest.main()
