"""Build the optional read-only Linux desktop in a headless, offline QEMU."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile

if __package__:
    from . import fat, linuxkit
else:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import fat
    import linuxkit

ROOT = linuxkit.ROOT
SOURCE = ROOT / 'tools/desktopvm'
OUT = ROOT / 'images/desktopvm'
REPO = 'https://dl-cdn.alpinelinux.org/alpine/v3.25/'
MODULES = ('virtio_blk', 'e1000', 'squashfs', 'overlay')
PACKAGES_SIZE = 384 << 20
ROOT_SIZE = 600 << 20


def packages(path=SOURCE / 'alpine.lock'):
    result = {}
    for line in path.read_text('ascii').splitlines():
        if not line or line.startswith('#'):
            continue
        digest, count, repo, name = line.split()
        if (not re.fullmatch('[a-f0-9]{64}', digest) or repo not in ('main', 'community')
                or not re.fullmatch(r'[a-zA-Z0-9][a-zA-Z0-9_.+~-]+\.apk', name)
                or name in result or not 0 < int(count) < PACKAGES_SIZE):
            raise ValueError('Invalid package manifest')
        result[name] = (REPO + repo + '/x86_64/' + name, int(count), digest)
    if not result or sum(row[1] for row in result.values()) >= PACKAGES_SIZE:
        raise ValueError('Invalid package set')
    return result


def package_disk(cache, path, records):
    # Linux's apk checks the original signatures again inside a VM with no NIC.
    with path.open('x+b') as image:
        image.truncate(PACKAGES_SIZE)
        fat.format_volume(image, 0, PACKAGES_SIZE, 'PACKAGES')
        disk = fat.Fat(image)
        for name, (_, count, digest) in records.items():
            data = (cache / name).read_bytes()
            if len(data) != count or hashlib.sha256(data).hexdigest() != digest:
                raise ValueError('Invalid package: ' + name)
            disk.write(name, data, 1735689600)
        disk.commit()


def qemu(emulator, memory, accelerated):
    return [str(emulator), '-no-reboot', '-nodefaults', '-display', 'none', '-monitor', 'none',
            '-audiodev', 'none,id=silent', *(['-accel', 'whpx'] if accelerated else []),
            '-accel', 'tcg,tb-size=64', '-m', str(memory), '-smp', '2']


def finish(path):
    with path.open('r+b') as stream:
        header = stream.read(96)
        if len(header) != 96 or header[:4] != b'hsqs':
            raise ValueError('Missing SquashFS header')
        used, = struct.unpack_from('<Q', header, 40)
        if not (128 << 20) < used <= stream.seek(0, 2):
            raise ValueError('Invalid SquashFS length')
        stream.truncate((used + 4095) & ~4095)


def make_system(cache, stage, emulator, accelerated):
    apks = packages()

    def download(name):
        linuxkit.acquire(cache, {name: apks[name]}, offline=False)

    with ThreadPoolExecutor(4) as pool:
        list(pool.map(download, apks))
    assemble(cache, stage, emulator, accelerated, apks)


def assemble(cache, stage, emulator, accelerated, apks):
    print('Preparing read-only package disk...', flush=True)
    package_disk(cache, stage / 'packages.img', apks)
    (stage / 'build.gz').write_bytes(linuxkit.rootfs(cache, (SOURCE / 'build').read_bytes()))
    target = stage / 'apps.img'
    with target.open('xb') as stream:
        stream.truncate(ROOT_SIZE)
    print('Installing and compressing the desktop in QEMU. This may take several minutes.', flush=True)
    args = qemu(emulator, 2048, accelerated) + [
        '-serial', 'stdio', '-kernel', 'kernel', '-initrd', 'build.gz', '-append', 'console=ttyS0 quiet panic=-1',
        '-drive', 'file=packages.img,if=virtio,format=raw,readonly=on',
        '-drive', 'file=apps.img,if=virtio,format=raw']
    proc = subprocess.run(args, cwd=stage, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, timeout=1200, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    if proc.returncode or b'BUILD_OK' not in proc.stdout.splitlines():
        raise ValueError('Desktop assembly failed\n' + proc.stdout[-1400:].decode('utf8', 'replace'))
    finish(target)


def runtime(cache):
    files = {name: (SOURCE / name).read_bytes().replace(b'\r\n', b'\n')
             for name in ('window.c', 'session', 'openbox.xml')}
    return linuxkit.rootfs(cache, (SOURCE / 'init').read_bytes(), modules=MODULES, files=files)


def build(cache, out, emulator, offline, accelerated):
    linuxkit.acquire(cache, linuxkit.BASE, offline)
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out) as folder:
        stage = Path(folder)
        shutil.copyfile(cache / 'vmlinuz-virt', stage / 'kernel')
        (stage / 'initrd.gz').write_bytes(runtime(cache))
        if offline:
            assemble(cache, stage, emulator, accelerated, packages())
        else:
            make_system(cache, stage, emulator, accelerated)
        for name in ('apps.img', 'initrd.gz', 'kernel'):
            os.replace(stage / name, out / name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cache', type=Path, default=ROOT / 'build/desktop-cache')
    parser.add_argument('--offline', action='store_true')
    parser.add_argument('--tcg', action='store_true')
    args = parser.parse_args()
    emulator = shutil.which('qemu-system-x86_64')
    if not emulator:
        raise SystemExit('Install QEMU for x86_64 first.')
    try:
        build(args.cache, OUT, emulator, args.offline, os.name == 'nt' and not args.tcg)
    except (OSError, ValueError, subprocess.TimeoutExpired) as exc:
        raise SystemExit('Desktop kit: ' + str(exc)) from exc
    print('Linux desktop ready. Restart MiniOS and enter tg in Win+R.')


if __name__ == '__main__':
    main()
