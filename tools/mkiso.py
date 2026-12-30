#!/usr/bin/env python3
"""Make a bootable MiniOS image for CD/DVD and USB sticks (BIOS and UEFI).

    tools/mkiso.py --kernel K --initrd I --output minios.iso [--cmdline "..."]
    tools/mkiso.py --linux-only --desktop DIR --output minios-linux.iso

Uses grub-mkrescue and xorriso (packages grub-pc-bin, grub-efi-amd64-bin,
grub-efi-ia32-bin, xorriso, mtools on Debian and Ubuntu).  Set GRUB_MKRESCUE to
use a tool with another name.  The system runs from the init ramdisk; nothing is
written to any disk unless the user starts the installer.
"""
import argparse
import gzip
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# Everything boot/grub/live.cfg needs (drivers come in as dependencies of
# all_video); the rest of GRUB stays off the image.
MODULES = ("part_msdos part_gpt part_acorn part_amiga part_bsd part_dfly part_dvh "
           "part_plan part_sun part_sunpc iso9660 fat normal configfile echo test all_video gfxterm "
           "font multiboot multiboot2 gzio reboot halt chain sleep search ls minicmd").split()


def find_tool():
    names = [os.environ.get("GRUB_MKRESCUE"), "grub-mkrescue", "grub2-mkrescue",
             "i686-elf-grub-mkrescue", "x86_64-elf-grub-mkrescue"]
    for name in names:
        if name and shutil.which(name):
            return shutil.which(name)
    sys.exit("mkiso: grub-mkrescue not found; install the GRUB tools and xorriso, "
             "or set GRUB_MKRESCUE")


def modules_for_all_platforms(tool):
    """grub-mkrescue refuses a module that is missing for one of the installed
    GRUB platforms (BIOS, 32-bit and 64-bit UEFI)."""
    prefix = os.path.dirname(os.path.dirname(os.path.realpath(tool)))
    platforms = [os.path.join(prefix, base, platform)
                 for base in ("lib/grub", "lib64/grub", "share/grub")
                 for platform in ("i386-pc", "i386-efi", "x86_64-efi")]
    platforms = [p for p in platforms if os.path.exists(os.path.join(p, "normal.mod"))]
    return [m for m in MODULES
            if all(os.path.exists(os.path.join(p, m + ".mod")) for p in platforms)]


def add_desktop(config, directory, stage):
    """Install the Linux live files and GRUB entries on single or dual media."""
    if not directory:
        return config.replace("# @DESKTOP@\n", "")
    live = os.path.join(stage, "live")
    os.mkdir(live)
    for name in ("vmlinuz", "initrd", "system.squashfs"):
        src = os.path.join(directory, name)
        dest = os.path.join(live, name)
        if not os.path.isfile(src) or not os.path.getsize(src):
            raise ValueError("Missing desktop file: " + src)
        try:
            os.link(src, dest)
        except OSError:
            shutil.copyfile(src, dest)
    with open(os.path.join(live, "minios-live-v1"), "wb") as marker:
        marker.write(b"MiniOS Luma live desktop\n")
    with open(os.path.join(ROOT, "boot/grub/desktop.cfg"), encoding="utf-8") as template:
        entries = template.read().rstrip()
    config = config.replace("set timeout=3", "set timeout=8")
    config = config.replace("MiniOS  -  try it or install it", "MiniOS  -  native kernel and Codex CLI")
    return config.replace("# @DESKTOP@", entries)


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--kernel")
    parser.add_argument("--initrd")
    parser.add_argument("--linux-only", action="store_true",
                        help="use only the Linux desktop, without a MiniOS kernel or initrd")
    parser.add_argument("--output", required=True)
    parser.add_argument("--desktop", help="directory with vmlinuz, initrd and system.squashfs")
    parser.add_argument("--cmdline", default="", help="extra kernel options for every entry")
    args = parser.parse_args()
    if args.linux_only:
        if not args.desktop or args.kernel or args.initrd or args.cmdline:
            parser.error("--linux-only requires --desktop and excludes --kernel, --initrd and --cmdline")
    elif not args.kernel or not args.initrd:
        parser.error("MiniOS requires --kernel and --initrd")
    tool = find_tool()
    if not shutil.which("xorriso"):
        sys.exit("mkiso: xorriso not found")

    with tempfile.TemporaryDirectory(prefix="minios-iso-") as stage:
        os.makedirs(os.path.join(stage, "boot/grub"))
        menu = "linux.cfg" if args.linux_only else "live.cfg"
        with open(os.path.join(ROOT, "boot/grub", menu), encoding="utf-8") as template:
            config = template.read().replace("@CMDLINE@", args.cmdline)
        config = add_desktop(config, args.desktop, stage)
        with open(os.path.join(stage, "boot/grub/grub.cfg"), "w", encoding="utf-8",
                  newline="\n") as out:
            out.write(config)
        if not args.linux_only:
            os.makedirs(os.path.join(stage, "minios"))
            shutil.copyfile(args.kernel, os.path.join(stage, "minios/kernel"))
            with open(args.initrd, "rb") as source, \
                    open(os.path.join(stage, "minios/initrd.tar.gz"), "wb") as raw, \
                    gzip.GzipFile(filename="", fileobj=raw, mode="wb", compresslevel=6, mtime=0) as out:
                shutil.copyfileobj(source, out, 1 << 20)

        temporary = args.output + ".tmp"
        # GRUB warns about missing optional parts even with --fonts etc.; show
        # its output only when it fails.
        modules = modules_for_all_platforms(tool)
        if args.desktop:
            modules.append('linux')
        command = [tool, "-o", temporary, "--locales=", "--themes=", "--fonts=ascii",
                   "--install-modules=" + " ".join(modules), stage,
                   "--", "-volid", "MINIOS"]
        result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if result.returncode or not os.path.exists(temporary):
            sys.stderr.write(result.stdout.decode(errors="replace"))
            sys.exit("mkiso: %s failed" % os.path.basename(tool))
        os.replace(temporary, args.output)
    print("%s: %.1f MiB" % (args.output, os.path.getsize(args.output) / (1 << 20)))


if __name__ == "__main__":
    main()
