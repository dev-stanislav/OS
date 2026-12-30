"""Build a private Ubuntu + Valve launcher VM from verified packages."""
import argparse
import gzip
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile

if __package__:
    from . import desktopkit, fat, linuxkit
else:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import desktopkit
    import fat
    import linuxkit

ROOT = linuxkit.ROOT
SOURCE = ROOT / 'tools/steamvm'
OUT = ROOT / 'images/steamvm'
FILES = {
    'rootfs.tgz': linuxkit.BASE['rootfs.tgz'],
    'ubuntu.tgz': ('https://cdimage.ubuntu.com/ubuntu-base/releases/24.04/release/ubuntu-base-24.04.5-base-amd64.tar.gz',
                   30028293, 'e77b6f10c2590cef872b33ee9f635a0e3fd1f57fb074c0e52b5c7f56147a0c86'),
    'steam.deb': ('https://repo.steampowered.com/steam/pool/steam/s/steam/steam-launcher_1.0.0.87_amd64.deb',
                  20379390, '765aba9a0ed339a50226ceb614fcc9879a991ba184098bc8de920efb12c714a4'),
}
KERNEL = 'linux-virt-7.3.11-r0.apk'
COMMON = ('virtio_blk', 'e1000', 'crc16', 'mbcache', 'jbd2', 'ext4')
BUILD = COMMON + ('fat', 'vfat', 'nls_cp437', 'nls_iso8859-1', 'nls_utf8')
BOOT = COMMON + ('loop',)
DISKS = {'base.qcow2': '8G', 'empty.qcow2': '32G'}
ARTIFACTS = (*DISKS, 'kernel', 'initrd.gz')
HIDDEN = getattr(subprocess, 'CREATE_NO_WINDOW', 0)


def source(name):
    return (SOURCE / name).read_bytes().replace(b'\r\n', b'\n')


def extract_kernel(cache, stage):
    # The installer needs ext4, which is not in Alpine's netboot initramfs.
    # Extract only this kernel and the corresponding compressed modules.
    needed = {name + '.ko.gz' for name in BUILD + BOOT}
    needed.add('vmlinuz-virt')
    modules = {}
    with tarfile.open(cache / KERNEL, ignore_zeros=True) as archive:
        for item in archive:
            name = item.name.rsplit('/', 1)[-1]
            if name not in needed or not item.isfile():
                continue
            data = archive.extractfile(item).read()
            if name == 'vmlinuz-virt':
                (stage / 'kernel').write_bytes(data)
            else:
                modules[name[:-6]] = gzip.decompress(data)
            needed.remove(name)
    if needed:
        raise ValueError('Incomplete kernel package')
    return modules


def ramdisk(cache, modules, boot):
    selected = BOOT if boot else BUILD
    files = {'modules/' + name + '.ko': modules[name] for name in selected}
    if boot:
        files.update({name: source(name) for name in ('login', 'session', 'openbox.xml')})
        files['window.c'] = source('../desktopvm/window.c')
    else:
        files['configure'] = source('configure')
    return linuxkit.rootfs(cache, source('init' if boot else 'build'), modules=(), files=files)


def inputs(cache, stage, packages):
    size = 120 << 20
    with (stage / 'files.img').open('x+b') as stream:
        stream.truncate(size)
        fat.format_volume(stream, 0, size, 'SOURCES')
        disk = fat.Fat(stream)
        disk.write('fresh', b'1', 1735689600)
        for name in ('ubuntu.tgz', 'steam.deb', *packages):
            if name != KERNEL:
                disk.write(name, (cache / name).read_bytes(), 1735689600)
        disk.commit()


def builder(emulator, accelerated):
    return desktopkit.qemu(emulator, 1280, accelerated) + [
        '-serial', 'stdio', '-kernel', 'kernel', '-initrd', 'install.gz',
        '-append', 'console=ttyS0 quiet panic=-1',
        '-drive', 'file=files.img,if=virtio,format=raw,readonly=on',
        '-drive', 'file=base.qcow2,if=virtio,format=qcow2',
        '-drive', 'file=empty.qcow2,if=virtio,format=qcow2',
        '-netdev', 'user,id=n', '-device', 'e1000,netdev=n']


def assemble(stage, emulator, accelerated):
    utility = emulator.with_name('qemu-img' + emulator.suffix)

    def disk_tool(*args):
        subprocess.run([str(utility), *args], cwd=stage, check=True, timeout=180,
                       stdin=subprocess.DEVNULL, creationflags=HIDDEN)

    for name, size in DISKS.items():
        disk_tool('create', '-q', '-f', 'qcow2', name, size)
    print('Installing Ubuntu and Steam in QEMU. Allow several minutes for the package downloads.', flush=True)
    log = stage / 'installer.log'
    with log.open('xb') as output:
        result = subprocess.run(builder(emulator, accelerated), cwd=stage, stdin=subprocess.DEVNULL,
                                stdout=output, stderr=subprocess.STDOUT, timeout=2400, creationflags=HIDDEN)
    data = log.read_bytes()
    if result.returncode or b'STEAM_SYSTEM_READY' not in data.splitlines():
        raise ValueError('Ubuntu installation failed\n' + data[-1800:].decode('utf8', 'replace'))
    for name in DISKS:
        disk_tool('check', '-q', '-f', 'qcow2', name)


def build(cache, out, emulator, accelerated):
    packages = desktopkit.packages(SOURCE / 'alpine.lock')
    linuxkit.acquire(cache, {**FILES, **packages}, offline=False)
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out) as folder:
        stage = Path(folder)
        modules = extract_kernel(cache, stage)
        (stage / 'install.gz').write_bytes(ramdisk(cache, modules, False))
        (stage / 'initrd.gz').write_bytes(ramdisk(cache, modules, True))
        inputs(cache, stage, packages)
        assemble(stage, emulator, accelerated)
        # Never touch the user's library, even when upgrading the system image.
        for name in ARTIFACTS:
            os.replace(stage / name, out / name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cache', type=Path, default=ROOT / 'build/steam-cache')
    parser.add_argument('--tcg', action='store_true')
    args = parser.parse_args()
    path = shutil.which('qemu-system-x86_64')
    if not path:
        raise SystemExit('QEMU for x86_64 is required')
    try:
        build(args.cache, OUT, Path(path).resolve(), os.name == 'nt' and not args.tcg)
    except (OSError, ValueError, tarfile.TarError, subprocess.SubprocessError) as exc:
        raise SystemExit('Steam kit: ' + str(exc)) from exc
    print('Steam is ready. Restart MiniOS and enter steam in Win+R.')


if __name__ == '__main__':
    main()
