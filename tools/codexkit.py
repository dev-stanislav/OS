"""Prepare the optional headless Linux VM for Codex. No installation on Windows."""
import argparse
from pathlib import Path
import os
import shutil
import sys
import tarfile
import tempfile

if __package__:
    from . import fat, linuxkit
else:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import fat
    import linuxkit

ROOT = linuxkit.ROOT
INIT = ROOT / 'tools/codexvm/init'
OUT = ROOT / 'images/codexvm'
CODEX = 'https://registry.npmjs.org/@openai/codex/-/codex-0.162.1-linux-x64.tgz'
# APK verifies the original signatures again inside the VM.
PACKAGES = linuxkit.packages(INIT.with_name('alpine.lock'), 64 << 20)
FILES = {
    **PACKAGES,
    **linuxkit.BASE,
    'codex.tgz': (CODEX, 165453522,
                  '7417711678b464eee70664126e39e88bb3c84c2928da0e71f14b56e04ff5c09f'),
}


def acquire(cache, offline):
    linuxkit.acquire(cache, FILES, offline)


def rootfs(cache, startup):
    files = {'packages': None}
    for name in PACKAGES:
        files['packages/' + name] = (cache / name).read_bytes()
    files['projects'] = INIT.with_name('projects').read_bytes().replace(b'\r\n', b'\n')
    return linuxkit.rootfs(cache, startup, files=files)


def tool_disk(cache, destination):
    # Read-only FAT32 keeps the large executables out of the initramfs.
    prefix = 'package/vendor/x86_64-unknown-linux-musl/'
    names = {'bin/codex', 'bin/codex-code-mode-host', 'codex-path/rg', 'codex-resources/bwrap',
             'codex-resources/zsh/bin/zsh', 'codex-package.json'}
    with tarfile.open(cache / 'codex.tgz', mode='r|gz') as archive, \
            destination.open('x+b') as image:
        size = 400 << 20
        image.truncate(size)
        fat.format_volume(image, 0, size, 'CODEX')
        disk = fat.Fat(image)
        for item in archive:
            if not item.name.startswith(prefix):
                continue
            name = item.name[len(prefix):]
            if name not in names or not item.isfile():
                continue
            names.remove(name)
            with archive.extractfile(item) as stream:
                disk.write_stream(name, stream, item.size, item.mtime)
        disk.commit()
    if names:
        raise ValueError('Incomplete Codex distribution')


def build(cache, out, offline):
    acquire(cache, offline)
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out) as folder:
        stage = Path(folder)
        (stage / 'initrd.gz').write_bytes(rootfs(cache, INIT.read_bytes()))
        shutil.copyfile(cache / 'vmlinuz-virt', stage / 'kernel')
        tool_disk(cache, stage / 'tools.img')
        for name in ('tools.img', 'initrd.gz', 'kernel'):
            os.replace(stage / name, out / name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cache', type=Path, default=ROOT / 'build/codex-cache')
    parser.add_argument('--offline', action='store_true')
    args = parser.parse_args()
    try:
        build(args.cache, OUT, args.offline)
    except (OSError, ValueError, tarfile.TarError) as error:
        raise SystemExit('Codex kit: ' + str(error)) from error
    print('Codex kit ready. Restart MiniOS and run codex.')


if __name__ == '__main__':
    main()
