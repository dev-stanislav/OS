"""tools/mkdisk.py: the disk image, updates, refusals, and starting from it."""
import os
import shutil
import subprocess
import time
import unittest

from common import ToolTest, needs
import mkdisk
import mnfs

# A kernel that prints its command line on the serial port and leaves QEMU.
TEST_KERNEL = """
bits 32
section .text
header: dd 0xe85250d6, 0, end - header, -(0xe85250d6 + end - header)
        dw 0, 0
        dd 8
end:
global start
start:  mov esi, ebx
        add esi, 8
.tag:   cmp dword [esi], 1
        je .found
        mov ecx, [esi + 4]
        add ecx, 7
        and ecx, ~7
        add esi, ecx
        jmp .tag
.found: add esi, 8
        mov edi, prefix
        call print
        mov edi, esi
        call print
        mov edi, suffix
        call print
        mov dx, 0xf4
        mov al, 0x10
        out dx, al
.halt:  hlt
        jmp .halt
print:  mov al, [edi]
        test al, al
        jz .done
        mov ah, al
        mov dx, 0x3fd
.wait:  in al, dx
        test al, 0x20
        jz .wait
        mov dx, 0x3f8
        mov al, ah
        out dx, al
        inc edi
        jmp print
.done:  ret
prefix: db "STARTED [", 0
suffix: db "]", 10, 0
"""


class DiskTest(ToolTest):
    def setUp(self):
        super().setUp()
        self.image = self.path("disk.img")
        self.kernel = self.write("kernel", b"kernel 1")
        source = self.write("hello.txt", b"hello")
        self.write("manifest", ("dir\t/System\t0755\t0\t0\nfile\t/System/hello.txt\t0644\t0\t0\t%s\n"
                                % source).encode())

    def mkdisk(self, command, *options, status=0, size=128):
        return self.tool("mkdisk.py", command, "--image", self.image, "--size-mb", str(size),
                         "--manifest", self.path("manifest"), "--kernel", self.kernel, *options,
                         status=status).decode()

    def test_create_and_update(self):
        begin = time.monotonic()
        self.mkdisk("update", size=512)         # missing: creates it
        self.assertLess(time.monotonic() - begin, 30)
        self.assertEqual(os.path.getsize(self.image), 512 << 20)
        if hasattr(os.stat(self.image), "st_blocks"):
            self.assertLess(os.stat(self.image).st_blocks * 512, 32 << 20)      # sparse
        with mnfs.open_image(self.image) as image:
            first, second = mnfs.read_partitions(image)
        self.assertEqual((first.type, first.start, first.size, first.active), (0x0C, 1 << 20, 64 << 20, True))
        self.assertEqual((second.type, second.start), (0x7F, 65 << 20))
        self.assertEqual(self.tool("fat.py", "cat", self.image, "/minios/kernel"), b"kernel 1")
        self.assertEqual(self.tool("mnfs.py", "cat", self.image, "/System/hello.txt"), b"hello")
        self.assertIn(b"MiniOS", self.tool("mnfs.py", "info", self.image))

        # The user's file and the previous kernel survive an update.
        self.tool("mnfs.py", "put", self.image, self.write("in", b"mine"), "/Users/note")
        self.write("kernel", b"kernel 2")
        self.write("hello.txt", b"hello again")
        text = self.mkdisk("update", size=512)
        self.assertNotIn("GRUB installed", text)
        self.assertEqual(self.tool("fat.py", "cat", self.image, "/minios/kernel"), b"kernel 2")
        self.assertEqual(self.tool("fat.py", "cat", self.image, "/minios/kernel.old"), b"kernel 1")
        self.assertEqual(self.tool("mnfs.py", "cat", self.image, "/System/hello.txt"), b"hello again")
        self.assertEqual(self.tool("mnfs.py", "cat", self.image, "/Users/note"), b"mine")
        self.assertEqual(self.tool("mnfs.py", "fsck", self.image), b"clean" + os.linesep.encode())
        if shutil.which("fsck.fat"):
            with open(self.image, "rb") as image:
                image.seek(first.start)
                self.write("boot.img", image.read(first.size))
            self.command("fsck.fat", "-n", self.path("boot.img"))

    def test_refusals(self):
        self.mkdisk("create")
        before = self.read("disk.img")
        self.assertIn("--force", self.mkdisk("create", status=1))
        self.assertEqual(self.read("disk.img"), before)
        self.mkdisk("create", "--force")
        self.write("disk.img", bytes(1 << 20))
        self.mkdisk("update", status=1)                 # not a MiniOS disk
        self.assertEqual(self.read("disk.img"), bytes(1 << 20))
        self.mkdisk("create", "--force", size=16, status=1)
        self.assertEqual(self.read("disk.img"), bytes(1 << 20))
        os.unlink(self.image)
        self.image = self.directory
        self.mkdisk("create", "--force", status=1)
        self.mkdisk("update", status=1)
        if os.path.exists("/dev/null"):
            os.symlink("/dev/null", self.path("link"))
            for target in ("/dev/null", self.path("link")):
                self.image = target
                self.assertIn("not a regular file", self.mkdisk("create", "--force", status=1))
                self.assertIn("not a regular file", self.mkdisk("update", status=1))

    def test_failure_leaves_nothing(self):
        self.write("manifest", b"file\t/System/x\t0644\t0\t0\t/does/not/exist\n")
        self.mkdisk("create", status=1)
        self.assertFalse(os.path.exists(self.image) or os.path.exists(self.image + ".new"))

    @needs("grub-mkimage", "nasm", "ld.lld", "qemu-system-x86_64")
    def test_starts(self):
        """BIOS -> boot.img -> core.img -> menu -> default entry -> kernel."""
        self.write("kernel.asm", TEST_KERNEL.encode())
        self.command("nasm", "-f", "elf32", "-o", self.path("kernel.o"), self.path("kernel.asm"))
        # Load the entire test image above conventional memory. With LLD 23
        # setting .text alone below the default image base is an error.
        self.command("ld.lld", "-m", "elf_i386", "-e", "start", "--image-base=0x100000",
                     "-z", "max-page-size=4096", "-o", self.kernel, self.path("kernel.o"))
        self.assertIn("i386-pc", self.mkdisk("create"))
        firmware = {"bios": []}
        for name in ("OVMF_CODE_4M.fd", "OVMF_CODE.fd"):
            path = "/usr/share/OVMF/" + name
            if "x86_64-efi" in mkdisk.Grub().platforms and os.path.exists(path):
                variables = shutil.copy(path.replace("CODE", "VARS"), self.path("vars.fd"))
                firmware["uefi"] = ["-drive", "if=pflash,format=raw,readonly=on,file=" + path,
                                    "-drive", "if=pflash,format=raw,file=" + variables]
                break
        for name, options in firmware.items():
            with self.subTest(name):
                result = subprocess.run(
                    ["qemu-system-x86_64", "-display", "none", "-m", "256", "-no-reboot", "-serial", "stdio",
                     "-monitor", "none", "-net", "none", "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04",
                     "-drive", "file=%s,format=raw,if=ide,snapshot=on" % self.image] + options,
                    stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=100)
                self.assertIn(b"STARTED [root=auto]", result.stdout.replace(b" ]", b"]"))


if __name__ == "__main__":
    unittest.main()
