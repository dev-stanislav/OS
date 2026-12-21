#!/usr/bin/env python3
"""Make and update the persistent MiniOS disk image.

    mkdisk.py create --image DISK --size-mb N --manifest M --kernel K [--force]
    mkdisk.py update --image DISK --size-mb N --manifest M --kernel K

Layout (MBR):
    sector 0, 1...   GRUB for BIOS machines, when grub-mkimage is installed
    partition 1      FAT32 "BOOT", 64 MiB: /minios/kernel, GRUB for UEFI, menu
    partition 2      MNFS "MiniOS": the root filesystem from the manifest

create refuses to replace an existing image without --force.  update makes the
image when it is missing, otherwise it installs the new system files and keeps
everything that belongs to the user (tools/mnfs.py explains the rules).

Only regular files are touched, never a disk or another device.  Set
GRUB_MKIMAGE to use a GRUB tool with another name.
"""
import argparse
import hashlib
import os
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import uuid

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fat  # noqa: E402
import mnfs  # noqa: E402
from mnfs import MnfsError  # noqa: E402

SECTOR = 512
ALIGN = 1 << 20
BOOT_SIZE = 64 << 20
BOOT_TYPE, ROOT_TYPE = 0x0C, mnfs.MBR_TYPE
KERNEL, OLD_KERNEL = "/minios/kernel", "/minios/kernel.old"
STAMP = "/boot/grub/installed.txt"

COMMON = ("part_msdos part_gpt fat normal configfile echo test all_video gfxterm font multiboot "
          "multiboot2 gzio reboot halt sleep search ls minicmd").split()
PLATFORMS = {                           # name: (prefix, more modules, installed as)
    "i386-pc": ("(,msdos1)/boot/grub", ["biosdisk", "chain"], None),
    "x86_64-efi": ("/boot/grub", [], "/EFI/BOOT/BOOTX64.EFI"),
    "i386-efi": ("/boot/grub", [], "/EFI/BOOT/BOOTIA32.EFI"),
}

MENU = """\
# Written by tools/mkdisk.py.
set default=0
set timeout=2
set timeout_style=menu
set gfxmode=1280x800x32,1024x768x32,auto
set gfxpayload=keep
if loadfont $prefix/ascii.pf2; then
  terminal_output gfxterm
fi
set color_normal=light-gray/black
set color_highlight=white/dark-gray

function minios {
  echo "Loading MiniOS ..."
  multiboot2 $image root=auto $*
}

set image=/minios/kernel
menuentry "MiniOS" --id minios {
  minios
}
menuentry "MiniOS  -  safe mode (basic drivers, no extra services)" --id safe {
  minios safe verbose
}
menuentry "MiniOS  -  show the boot log" --id verbose {
  minios verbose
}
menuentry "MiniOS  -  recovery tools" --id recovery {
  minios recovery
}
if [ -f /minios/kernel.old ]; then
  menuentry "MiniOS  -  previous kernel" --id previous {
    set image=/minios/kernel.old
    minios
  }
fi
menuentry "Restart" --id restart {
  reboot
}
menuentry "Power off" --id off {
  halt
}
"""


# --- GRUB --------------------------------------------------------------------------------
class Grub:
    """What is available of GRUB on this machine; it is an optional tool."""

    def __init__(self):
        names = [os.environ.get("GRUB_MKIMAGE"), "grub-mkimage", "grub2-mkimage",
                 "i686-elf-grub-mkimage", "x86_64-elf-grub-mkimage"]
        self.tool = next((shutil.which(n) for n in names if n and shutil.which(n)), None)
        self.platforms, self.font = {}, None
        if not self.tool:
            return
        prefix = os.path.dirname(os.path.dirname(os.path.realpath(self.tool)))
        for name in PLATFORMS:
            for base in ("lib/grub", "lib64/grub", "lib/grub2", "share/grub"):
                directory = os.path.join(prefix, base, name)
                if os.path.exists(os.path.join(directory, "normal.mod")):
                    self.platforms.setdefault(name, directory)
        for base in ("share/grub", "share/grub2"):
            path = os.path.join(prefix, base, "ascii.pf2")
            if os.path.exists(path):
                self.font = path
                break

    def fingerprint(self):
        """Changes when the installed boot loader has to be replaced."""
        parts = [MENU, repr(COMMON), repr(PLATFORMS)]
        for name in sorted(self.platforms):
            info = os.stat(os.path.join(self.platforms[name], "normal.mod"))
            parts.append("%s %d" % (name, info.st_size))
            parts.append(str(int(info.st_mtime)))
        return hashlib.sha256("\n".join(parts).encode()).hexdigest()

    def image(self, name):
        prefix, extra, _ = PLATFORMS[name]
        directory = self.platforms[name]
        modules = [m for m in COMMON + extra if os.path.exists(os.path.join(directory, m + ".mod"))]
        with tempfile.TemporaryDirectory(prefix="minios-grub-") as work:
            output = os.path.join(work, "core.img")
            result = subprocess.run([self.tool, "-O", name, "-d", directory, "-p", prefix, "-o", output]
                                    + modules, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            if result.returncode:
                raise MnfsError("grub-mkimage failed for %s:\n%s" % (
                    name, result.stdout.decode(errors="replace")))
            with open(output, "rb") as core:
                return core.read()


def install_grub(image, volume, grub):
    """The boot loader for every platform that this machine has GRUB files for."""
    stamp = grub.fingerprint().encode()
    if volume.exists(STAMP) and volume.read(STAMP) == stamp:
        return
    bios = False
    for name in grub.platforms:
        core, target = grub.image(name), PLATFORMS[name][2]
        if target:
            volume.write(target, core)
            continue
        # The BIOS starts boot.img in sector 0, which loads core.img behind it.
        with open(os.path.join(grub.platforms[name], "boot.img"), "rb") as source:
            boot = bytearray(source.read())
        if len(boot) != SECTOR or len(core) > ALIGN - SECTOR:
            raise MnfsError("the GRUB images have an unexpected size")
        boot[0x66:0x68] = b"\x90\x90"           # trust no BIOS about the drive number
        image.seek(0)
        old = image.read(SECTOR)
        boot[0x1B8:0x200] = old[0x1B8:0x200]    # disk signature and partitions
        image.seek(SECTOR)
        image.write(core.ljust(ALIGN - SECTOR, b"\0"))
        image.seek(0)
        image.write(boot)
        bios = True
    volume.write("/boot/grub/grub.cfg", MENU.encode())
    if grub.font:
        with open(grub.font, "rb") as font:
            volume.write("/boot/grub/ascii.pf2", font.read())
    volume.write(STAMP, stamp)
    print("mkdisk: GRUB installed for %s%s" % (
        ", ".join(sorted(grub.platforms)) or "no platform",
        "" if bios else " (the image does not start by itself on BIOS machines)"))


# --- Image ----------------------------------------------------------------------------------
def partition_table(size):
    """Sector 0 and the partitions as (type, start, size) in bytes."""
    if size < BOOT_SIZE + 18 * ALIGN:
        raise MnfsError("the image needs at least %d MiB" % ((BOOT_SIZE + 18 * ALIGN) >> 20))
    if size > 2 << 40:
        raise MnfsError("an MBR disk cannot be larger than 2 TiB")
    parts = [(BOOT_TYPE, ALIGN, BOOT_SIZE),
             (ROOT_TYPE, ALIGN + BOOT_SIZE, size // ALIGN * ALIGN - ALIGN - BOOT_SIZE)]

    def chs(lba):
        cylinder, rest = divmod(lba, 255 * 63)
        if cylinder > 1023:
            return b"\xfe\xff\xff"
        return bytes([rest // 63, rest % 63 + 1 | cylinder >> 8 << 6, cylinder & 255])
    sector = bytearray(SECTOR)
    # Without a boot loader: tell the BIOS to try the next device.
    sector[:4] = b"\xcd\x18\xeb\xfe"
    sector[0x1B8:0x1BC] = uuid.uuid4().bytes[:4]
    for i, (kind, start, length) in enumerate(parts):
        first, count = start // SECTOR, length // SECTOR
        sector[446 + 16 * i:462 + 16 * i] = \
            bytes([0 if i else 0x80]) + chs(first) + bytes([kind]) + chs(first + count - 1) + \
            struct.pack("<II", first, count)
    sector[510:] = b"\x55\xaa"
    return bytes(sector), parts


def fill_boot(image, start, kernel, grub):
    with open(kernel, "rb") as source:
        data = source.read()
    volume = fat.Fat(image, start)
    if volume.exists(KERNEL):
        old = volume.read(KERNEL)
        if old != data:
            volume.write(OLD_KERNEL, old)
            volume.write(KERNEL, data)
            print("mkdisk: kernel replaced, the previous one is %s" % OLD_KERNEL)
    else:
        volume.write(KERNEL, data)
    if grub.tool:
        install_grub(image, volume, grub)
    else:
        print("mkdisk: grub-mkimage not found: the image starts only with qemu -kernel")
    volume.commit()


def check_target(path):
    """Never write to anything but a regular file."""
    if os.path.lexists(path) and not stat.S_ISREG(os.stat(path).st_mode):
        raise MnfsError("%s is not a regular file (devices are refused)" % path)


def create(args, grub):
    check_target(args.image)
    if os.path.lexists(args.image):
        if not args.force:
            raise MnfsError("%s exists; use --force to replace it and lose its contents" % args.image)
        mnfs.open_image(args.image, write=True).close()         # not in use?
    size = args.size_mb << 20
    sector, parts = partition_table(size)
    os.makedirs(os.path.dirname(os.path.abspath(args.image)), exist_ok=True)
    temporary = args.image + ".new"
    check_target(temporary)
    if os.path.lexists(temporary):
        os.unlink(temporary)
    try:
        with mnfs.open_image(temporary, write=True, create_size=size) as image:
            image.write(sector)
            fat.format_volume(image, parts[0][1], parts[0][2], "BOOT", parts[0][1] // SECTOR)
            fill_boot(image, parts[0][1], args.kernel, grub)
            volume = mnfs.mkfs(image, parts[1][1], parts[1][2], "MiniOS")
            mnfs.sync(volume, args.manifest, lambda text: print("mkdisk: " + text))
            volume.close()
        os.replace(temporary, args.image)
    except BaseException:
        if os.path.lexists(temporary):
            os.unlink(temporary)
        raise
    print("mkdisk: %s, %d MiB" % (args.image, args.size_mb))


def update(args, grub):
    if not os.path.lexists(args.image):
        return create(args, grub)
    check_target(args.image)
    with mnfs.open_image(args.image, write=True) as image:
        parts = mnfs.read_partitions(image)
        if [p.type for p in parts[:2]] != [BOOT_TYPE, ROOT_TYPE]:
            raise MnfsError("%s does not have the partitions of a MiniOS disk; "
                            "`make reset-disk` replaces it" % args.image)
        if os.fstat(image.fileno()).st_size != args.size_mb << 20:
            print("mkdisk: %s keeps its size of %d MiB" % (
                args.image, os.fstat(image.fileno()).st_size >> 20))
        volume = mnfs.Volume(image, parts[1].start, parts[1].size, write=True)
        mnfs.sync(volume, args.manifest, lambda text: print("mkdisk: " + text))
        volume.close()
        fill_boot(image, parts[0].start, args.kernel, grub)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    for name in ("create", "update"):
        p = commands.add_parser(name)
        p.add_argument("--image", required=True)
        p.add_argument("--size-mb", type=int, default=512)
        p.add_argument("--manifest", required=True)
        p.add_argument("--kernel", required=True)
        if name == "create":
            p.add_argument("--force", action="store_true", help="replace an existing image")
        else:
            p.set_defaults(force=False)
    args = parser.parse_args(argv)
    try:
        for path in (args.manifest, args.kernel):
            if not os.path.isfile(path):
                raise MnfsError("%s not found" % path)
        (create if args.command == "create" else update)(args, Grub())
    except (MnfsError, OSError) as error:
        print("mkdisk: %s" % error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
