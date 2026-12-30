"""Build the Ubuntu system disks for Steam or Wine."""
import argparse
import gzip
import os
from pathlib import Path
import shutil
import struct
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
SOURCE = ROOT / 'tools/ubuntuvm'
FILES = {
    'rootfs.tgz': linuxkit.BASE['rootfs.tgz'],
    'ubuntu.tgz': ('https://cdimage.ubuntu.com/ubuntu-base/releases/24.04/release/ubuntu-base-24.04.5-base-amd64.tar.gz',
                   30028293, 'e77b6f10c2590cef872b33ee9f635a0e3fd1f57fb074c0e52b5c7f56147a0c86'),
}
STEAM = {
    'steam.deb': ('https://repo.steampowered.com/steam/pool/steam/s/steam/steam-launcher_1.0.0.87_amd64.deb',
                  20379390, '765aba9a0ed339a50226ceb614fcc9879a991ba184098bc8de920efb12c714a4'),
}
KERNEL = 'linux-virt-7.3.11-r0.apk'
COMMON = ('virtio_blk', 'e1000', 'crc16', 'mbcache', 'jbd2', 'ext4')
BUILD = COMMON + ('fat', 'vfat', 'nls_cp437', 'nls_iso8859-1', 'nls_utf8')
BOOT = COMMON + ('loop',)
WINE = BUILD + ('cdrom', 'isofs')
DISKS = {'base.qcow2': '8G', 'empty.qcow2': '32G'}
ARTIFACTS = (*DISKS, 'kernel', 'initrd.gz')
HIDDEN = getattr(subprocess, 'CREATE_NO_WINDOW', 0)


def source(name):
    return (SOURCE / name).read_bytes().replace(b'\r\n', b'\n')


def extract_kernel(cache, stage, extra=()):
    # The installer needs ext4, which is not in Alpine's netboot initramfs.
    # Extract only this kernel and the corresponding compressed modules.
    needed = {name + '.ko.gz' for name in WINE + BOOT + extra}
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


def ramdisk(cache, modules, boot, app):
    selected = (BOOT if app == 'steam' else WINE) if boot else BUILD
    files = {'modules/' + name + '.ko': modules[name] for name in selected}
    if boot:
        files.update({name: source(name) for name in ('login', 'openbox.xml')})
        files['session'] = source('../' + app + 'vm/session')
        if app == 'wine':
            files['openbox.xml'] = source('../winevm/openbox.xml')
        files['window.c'] = source('../desktopvm/window.c')
    else:
        files['configure'] = source('configure')
        files['packages'] = source('../' + app + 'vm/packages')
    files['client'] = app.encode('ascii') + b'\n'
    return linuxkit.rootfs(cache, source('init' if boot else 'build'), modules=(), files=files)


def inputs(cache, stage, packages, app):
    size = 120 << 20
    with (stage / 'files.img').open('x+b') as stream:
        stream.truncate(size)
        fat.format_volume(stream, 0, size, 'SOURCES')
        disk = fat.Fat(stream)
        disk.write('fresh', b'1', 1735689600)
        clients = STEAM if app == 'steam' else {}
        for name in ('ubuntu.tgz', *clients, *packages):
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


def assemble(stage, emulator, accelerated, app):
    utility = emulator.with_name('qemu-img' + emulator.suffix)

    def disk_tool(*args):
        subprocess.run([str(utility), *args], cwd=stage, check=True, timeout=180,
                       stdin=subprocess.DEVNULL, creationflags=HIDDEN)

    for name, size in DISKS.items():
        disk_tool('create', '-q', '-f', 'qcow2', name, size)
    print(f'Installing Ubuntu and {app.title()} in QEMU. This can take several minutes.', flush=True)
    log = stage / 'installer.log'
    with log.open('xb') as output:
        result = subprocess.run(builder(emulator, accelerated), cwd=stage, stdin=subprocess.DEVNULL,
                                stdout=output, stderr=subprocess.STDOUT, timeout=2400, creationflags=HIDDEN)
    data = log.read_bytes()
    if result.returncode or b'UBUNTU_SYSTEM_READY' not in data.splitlines():
        raise ValueError('Ubuntu installation failed\n' + data[-1800:].decode('utf8', 'replace'))
    for name in DISKS:
        disk_tool('check', '-q', '-f', 'qcow2', name)


def build(cache, out, emulator, accelerated, app):
    if app not in ('steam', 'wine'):
        raise ValueError('Unknown client')
    packages = desktopkit.packages(SOURCE / 'alpine.lock')
    downloads = {**FILES, **packages}
    if app == 'steam':
        downloads.update(STEAM)
    linuxkit.acquire(cache, downloads, offline=False)
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out) as folder:
        stage = Path(folder)
        modules = extract_kernel(cache, stage)
        (stage / 'install.gz').write_bytes(ramdisk(cache, modules, False, app))
        (stage / 'initrd.gz').write_bytes(ramdisk(cache, modules, True, app))
        inputs(cache, stage, packages, app)
        assemble(stage, emulator, accelerated, app)
        # Never touch the user's library, even when upgrading the system image.
        for name in ARTIFACTS:
            os.replace(stage / name, out / name)


def valid_disk(path, size):
    # Only the standalone qcow2 images made during setup, with no backing file
    # or external data file. Guest strings cannot select a host filesystem path.
    if path.is_symlink() or not path.is_file():
        return False
    with path.open('rb') as stream:
        header = stream.read(104)
    if len(header) < 104 or not header.startswith(b'QFI\xfb\x00\x00\x00\x03'):
        return False
    backing, length = struct.unpack_from('>QI', header, 8)
    virtual, = struct.unpack_from('>Q', header, 24)
    incompatible, = struct.unpack_from('>Q', header, 72)
    return backing == length == 0 and virtual == size and not (incompatible & 4)


def available(kit):
    return (all((kit / name).is_file() for name in ARTIFACTS)
            and valid_disk(kit / 'base.qcow2', 8 << 30) and valid_disk(kit / 'empty.qcow2', 32 << 30))


def library(kit):
    target = kit / 'library.qcow2'
    if not target.exists():
        # Publish a complete blank filesystem once. A second launcher racing
        # this one may win, but neither may replace a pre-existing library.
        with tempfile.TemporaryDirectory(dir=kit) as directory:
            copy = Path(directory) / target.name
            shutil.copyfile(kit / 'empty.qcow2', copy)
            try:
                if os.name == 'nt':
                    os.rename(copy, target)
                else:
                    os.link(copy, target)
            except FileExistsError:
                pass
    if not valid_disk(target, 32 << 30):
        raise OSError('Invalid library disk')


def main(app):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cache', type=Path, default=ROOT / 'build/ubuntu-cache')
    parser.add_argument('--tcg', action='store_true')
    args = parser.parse_args()
    path = shutil.which('qemu-system-x86_64')
    if not path:
        raise SystemExit('QEMU for x86_64 is required')
    try:
        output = ROOT / 'images' / (app + 'vm')
        build(args.cache, output, Path(path).resolve(), os.name == 'nt' and not args.tcg, app)
    except (OSError, ValueError, tarfile.TarError, subprocess.SubprocessError) as exc:
        raise SystemExit(f'{app.title()} kit: ' + str(exc)) from exc
    print(f'{app.title()} is ready. Restart MiniOS and enter {app} in Win+R.')
