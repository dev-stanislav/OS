"""Build a standalone Linux desktop or a dual-boot MiniOS ISO.

The release medium runs directly on a PC. On build hosts without Linux we
use an isolated package builder, with no host directory or profile attached.
"""
import argparse
import hashlib
import io
import json
import os
import re
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile

if __package__:
    from . import linuxkit, ubuntukit
else:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import linuxkit
    import ubuntukit

ROOT = linuxkit.ROOT
LIVE = ROOT / "tools/live"
TELEGRAM = {
    "telegram.tar.xz": ("https://td.telegram.org/linux-x64/td-setup-linux-x64-7.6.0.tar.xz",
                        97387800, "87530c37e04a4957a3483f50c4ab35f44926a69ff46c14a4c9491ac06990c205"),
}
BUILDER = {
    "rootfs.tgz": linuxkit.BASE["rootfs.tgz"],
    ubuntukit.KERNEL: linuxkit.packages(ubuntukit.SOURCE / "alpine.lock", 128 << 20)[ubuntukit.KERNEL],
}


def source(name):
    return (LIVE / name).read_bytes().replace(b"\r\n", b"\n")


class Builder:
    """Only tool-created qcow2 overlays are writable by package installation."""

    def __init__(self, stage, cache, qemu, accelerated, ram=1280):
        self.stage = stage.resolve()
        self.emulator = qemu.resolve()
        self.accelerated = accelerated
        self.ram = ram
        if not self.emulator.with_name("qemu-img" + self.emulator.suffix).is_file():
            raise ValueError("qemu-img must be installed alongside qemu-system-x86_64")
        self.cache = cache
        self.modules = ubuntukit.extract_kernel(cache, self.stage)

    def overlay(self, base, name, expand=False):
        result = self.stage / name
        if result.exists() or result.parent != self.stage:
            raise ValueError("Expected a fresh build overlay: " + name)
        qemu_img = self.emulator.with_name("qemu-img" + self.emulator.suffix)
        subprocess.run([str(qemu_img), "create", "-q", "-f", "qcow2", "-F", "qcow2",
                        "-b", str(base.resolve()), name, *(["24G"] if expand else [])],
                       check=True, cwd=self.stage,
                       stdin=subprocess.DEVNULL, timeout=90, creationflags=ubuntukit.HIDDEN)
        return result

    def emulator_args(self, ram):
        cmd = [str(self.emulator)]
        if self.accelerated:
            cmd.extend(["-accel", "whpx" if os.name == "nt" else "kvm"])
        cmd += ["-accel", "tcg,tb-size=32", "-m", str(ram), "-smp", "1" if ram < 768 else "2",
                "-display", "none", "-audiodev", "none,id=silent", "-monitor", "none", "-serial", "stdio",
                "-no-reboot", "-netdev", "user,id=n", "-device", "e1000,netdev=n"]
        if not self.accelerated:
            cmd += ["-cpu", "max"]
        return cmd

    def execute(self, name, cmd, timeout):
        log = self.stage / (name + ".log")
        print("Building", name, "in", self.stage, flush=True)
        if not self.accelerated:
            timeout *= 3
        with log.open("wb") as stream:
            result = subprocess.run(cmd, cwd=self.stage, stdin=subprocess.DEVNULL, stdout=stream,
                                    stderr=subprocess.STDOUT, timeout=timeout,
                                    creationflags=ubuntukit.HIDDEN | getattr(subprocess, "BELOW_NORMAL_PRIORITY_CLASS", 0))
        data = log.read_bytes().replace(b"\r", b"")
        if result.returncode:
            raise ValueError(name + " failed\n" + data[-1800:].decode("utf-8", "replace"))
        return data

    def run(self, name, overlay, action, archive=None, output=None, timeout=3600, client=None):
        if overlay.parent != self.stage:
            raise ValueError("Refusing to write outside the temporary build directory")
        files = {"modules/" + mod + ".ko": self.modules[mod] for mod in ubuntukit.COMMON}
        files["action"] = action
        (self.stage / "build.gz").write_bytes(
            linuxkit.rootfs(self.cache, source("build-init"), modules=(), files=files))
        cmd = self.emulator_args(self.ram)
        cmd += ["-kernel", "kernel", "-initrd", "build.gz", "-append", "console=ttyS0 quiet panic=-1",
                "-drive", f"file={overlay.name},format=qcow2,if=virtio"]
        if archive:
            if archive.parent != self.stage:
                raise ValueError("Input archive must be local to the build directory")
            cmd += ["-drive", f"file={archive.name},format=raw,if=virtio,readonly=on"]
        if output:
            if not archive or output.parent != self.stage:
                raise ValueError("Output disk requires the build directory and an input archive")
            with output.open("xb") as out:
                small = name.startswith("compile") or name == "prepare-client"
                out.truncate((192 << 20) if small else (4 << 30))
            cmd += ["-drive", f"file={output.name},format=raw,if=virtio"]
        if client:
            if not output or client.parent != self.stage or client.name != "installer.qcow2":
                raise ValueError("Only the temporary Steam installer disk can supply client files")
            cmd += ["-drive", f"file={client.name},format=qcow2,if=virtio,readonly=on"]
        data = self.execute(name, cmd, timeout)
        if b"MINIOS_LIVE_OK" not in data.splitlines():
            raise ValueError(name + " failed\n" + data[-1500:].decode("utf-8", "replace"))
        return data

    def install_client(self, desktop):
        """Let the official updater run in a fresh account, on a separate overlay."""
        disk = self.overlay(desktop, "installer.qcow2")
        boot = self.stage / "boot.tar"
        archive = self.stage / "installer.tar"
        with tarfile.open(archive, "w", format=tarfile.GNU_FORMAT) as tar:
            put(tar, "client-session", source("client-session"))
        self.run("prepare-client", disk, source("prepare-client"), archive, boot)
        with tarfile.open(boot, "r:") as tar:
            for name in ("vmlinuz", "initrd"):
                member = tar.getmember(name)
                if not member.isfile() or not (1 << 20) < member.size < (160 << 20):
                    raise ValueError("Bad installer boot file: " + name)
                with tar.extractfile(member) as src, (self.stage / name).open("xb") as dest:
                    shutil.copyfileobj(src, dest, 1 << 20)
        cmd = self.emulator_args(max(1536, self.ram))
        cmd += ["-kernel", "vmlinuz", "-initrd", "initrd", "-vga", "std",
                "-append", "root=/dev/vda rw noresume systemd.gpt_auto=0 console=tty0 console=ttyS0,115200",
                "-drive", f"file={disk.name},format=qcow2,if=virtio"]
        self.execute("install-client", cmd, 3300)
        return disk


PROGRAMS = ("luma", "files", "terminal", "codexvm", "editor", "calculator",
            "activity", "settings", "paint", "gallery")


def source_archive(target):
    """Only the Linux build inputs, with POSIX paths. No home or build outputs."""
    folders = ["include", "services/windowserver", "lib", "tests/native", "tests/host/platform",
               "kernel/drivers/video"] + ["apps/" + app for app in PROGRAMS]
    ignore = {"c", "quickjs", "web"}
    with tarfile.open(target, "w", format=tarfile.GNU_FORMAT) as tar:
        put(tar, "programs.list", (" ".join(PROGRAMS) + "\n").encode("ascii"))
        for folder in folders:
            for path in sorted((ROOT / folder).rglob("*")):
                name = path.relative_to(ROOT)
                if (name.parts[0] == "lib" and name.parts[1] in ignore) or ".git" in name.parts:
                    continue
                if not path.is_file() or path.is_symlink() or "__pycache__" in path.parts:
                    continue
                if path.suffix in (".key", ".pem", ".o", ".a", ".exe", ".pyc") or path.name.startswith("."):
                    continue
                tar.add(path, "source/" + name.as_posix(), recursive=False)


def put(tar, name, data):
    item = tarfile.TarInfo(name)
    item.size = len(data)
    item.mode = 0o644
    tar.addfile(item, io.BytesIO(data))


def linux_inputs(tar):
    """Use the very same Valve package pin as the Ubuntu installer."""
    url, size, digest = ubuntukit.STEAM["steam.deb"]
    put(tar, "steam.json", json.dumps({"url": url, "size": size, "sha256": digest}).encode())
    put(tar, "linux-only", source("linux-only"))


def desktop_archive(target, build, cache, programs, linux_only=False):
    """Copy fixed inputs to the package builder. Never copy a user's home."""
    with tarfile.open(target, "w", format=tarfile.GNU_FORMAT) as tar:
        for script in ("session", "profile", "openbox.xml", "telegram", "steam", "codex",
                       "minios", "initramfs-hook", "install", "export"):
            put(tar, script, source(script))
        for app in ("telegram", "steam"):
            metadata = ROOT / "apps" / (app + "vm") / "app.json"
            manifest = json.loads(metadata.read_text(encoding="utf-8"))
            # Another click should activate an existing X window.
            manifest["singleInstance"] = False
            put(tar, app + ".json", json.dumps(manifest, ensure_ascii=False).encode("utf-8"))
        for name in ("tools/mkiso.py", "boot/grub/live.cfg", "boot/grub/desktop.cfg"):
            put(tar, name, (ROOT / name).read_bytes().replace(b"\r\n", b"\n"))
        if linux_only:
            linux_inputs(tar)
            put(tar, "boot/grub/linux.cfg", (ROOT / "boot/grub/linux.cfg").read_bytes().replace(b"\r\n", b"\n"))
        else:
            tar.add(build / "kernel", "kernel", recursive=False)
        for path in (build / "native.tar", cache / "telegram.tar.xz"):
            tar.add(path, path.name, recursive=False)
        with tarfile.open(programs, "r:") as compiled:
            names = {member.name for member in compiled}
            required = {"System/Services/windowserver"}
            required.update(f"Applications/{app}.miniapp/{app}" for app in PROGRAMS)
            if not required.issubset(names):
                raise ValueError("Incomplete Luma bundle: " + ", ".join(sorted(required - names)))
            # The temporary export disk is larger than the tar written to it.
            info = tarfile.TarInfo("programs.tar")
            info.size = min(programs.stat().st_size, compiled.offset + 1024)
        with programs.open("rb") as src:
            tar.addfile(info, src)


def finish(disk, log, output):
    marker = re.search(rb"MINIOS_ISO ([0-9]+) ([0-9a-f]{64})", log)
    if not marker:
        raise ValueError("Missing boot image result")
    length = int(marker[1])
    if not 0 < length <= disk.stat().st_size or length % 2048:
        raise ValueError("Invalid ISO length")
    digest = hashlib.sha256()
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as folder:
        temp = Path(folder) / "desktop.iso"
        with disk.open("rb") as src, temp.open("xb") as out:
            while length:
                block = src.read(min(length, 1 << 20))
                if not block:
                    raise ValueError("Truncated ISO")
                digest.update(block)
                out.write(block)
                length -= len(block)
        with temp.open("rb") as test:
            test.seek(32769)
            if test.read(5) != b"CD001" or digest.hexdigest() != marker[2].decode():
                raise ValueError("ISO readback failed")
        os.replace(temp, output)
    print(output, digest.hexdigest(), flush=True)


def build(args, stage):
    for item in (("native.tar",) if args.linux_only else ("native.tar", "kernel")):
        if not (args.build / item).is_file():
            raise ValueError("Missing build input: " + str(args.build / item))
    linuxkit.acquire(args.cache, {**BUILDER, **TELEGRAM}, offline=False)
    base = ROOT / "images/steamvm/base.qcow2"
    if not base.exists():
        # Only the clean Ubuntu system produced by the existing installer.
        kit = stage / "ubuntu"
        ubuntukit.build(args.cache, kit, args.qemu, os.name == "nt" and not args.tcg, "steam")
        base = kit / "base.qcow2"
    if not ubuntukit.valid_disk(base, 8 << 30):
        raise ValueError("A clean Ubuntu Steam system image is required")
    accelerated = os.name == "nt" or os.access("/dev/kvm", os.R_OK | os.W_OK)
    builder = Builder(stage, args.cache, args.qemu, accelerated and not args.tcg, args.ram)
    system = builder.overlay(base, "os.qcow2")
    builder.run("packages", system, source("packages"))
    compiler = builder.overlay(system, "compiler.qcow2")
    builder.run("compiler", compiler, source("compiler"))
    source_archive(stage / "source.tar")
    programs = stage / "programs.tar"
    builder.run("compile", compiler, source("compile"), stage / "source.tar", programs)
    desktop = builder.overlay(system, "desktop.qcow2", expand=True)
    archive = stage / "input.tar"
    desktop_archive(archive, args.build, args.cache, programs, args.linux_only)
    raw = stage / "result.raw"
    setup = b"resize2fs /dev/vda\nbash /opt/build/install\n"
    if args.linux_only:
        setup += b"export MINIOS_LINUX_ONLY=1\nbash /opt/build/linux-only\n"
    if args.with_steam_client:
        builder.run("install", desktop, setup, archive, timeout=5400)
        client = builder.install_client(desktop)
        result = builder.overlay(desktop, "distribution.qcow2")
        patch = stage / "distribution.tar"
        with tarfile.open(patch, "w", format=tarfile.GNU_FORMAT) as tar:
            put(tar, "copy-client", source("copy-client"))
        script = b"bash /opt/build/copy-client\nbash /opt/build/export\n"
        log = builder.run("package", result, script, patch, raw, timeout=7200, client=client)
    else:
        log = builder.run("package", desktop, setup + b"bash /opt/build/export\n", archive, raw, timeout=7200)
    finish(raw, log, args.output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cache", type=Path, default=ROOT / "build/ubuntu-cache")
    parser.add_argument("--build", type=Path, default=ROOT / "build/x86_64-release")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--qemu", type=Path, default=shutil.which("qemu-system-x86_64"))
    parser.add_argument("--ram", type=int, default=1280, help="package builder memory in MiB")
    edition = parser.add_mutually_exclusive_group()
    edition.add_argument("--linux-only", action="store_true",
                         help="boot Linux directly, download Steam on demand")
    edition.add_argument("--with-steam-client", action="store_true",
                         help="run Valve's updater in a disposable session and include the installed client")
    parser.add_argument("--tcg", action="store_true", help="build without hardware acceleration")
    args = parser.parse_args()
    if args.qemu is None or not args.qemu.is_file():
        parser.error("The package builder needs qemu-system-x86_64 and qemu-img")
    if args.ram < 512:
        parser.error("Choose at least 512 MiB for the package builder")
    if args.output is None:
        args.output = args.build / ("minios-linux.iso" if args.linux_only else "minios-desktop.iso")
    if args.output.suffix.lower() != ".iso":
        parser.error("Use an .iso output path")
    try:
        args.build.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="minios-live-", dir=args.build) as folder:
            build(args, Path(folder).resolve())
    except (OSError, ValueError, tarfile.TarError, subprocess.SubprocessError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
