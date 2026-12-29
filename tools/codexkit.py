"""Prepare the optional headless Linux VM for Codex. No installation on Windows."""
import argparse
import gzip
import hashlib
from pathlib import Path
import os
import shutil
import stat
import sys
import tarfile
import tempfile
import urllib.request

if __package__:
    from . import fat
else:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import fat

ROOT = Path(__file__).resolve().parents[1]
INIT = ROOT / 'tools/codexvm/init'
OUT = ROOT / 'images/codexvm'
ALPINE = 'https://dl-cdn.alpinelinux.org/alpine/v3.25/releases/x86_64/'
NETBOOT = ALPINE + 'netboot-3.25.1/'
CODEX = 'https://registry.npmjs.org/@openai/codex/-/codex-0.162.1-linux-x64.tgz'
MAIN = 'https://dl-cdn.alpinelinux.org/alpine/v3.25/main/x86_64/'
# Signed Git packages and their dependencies, checked again by apk in the VM.
GIT = {
    'brotli-libs-1.2.1-r0.apk': (429441,
        'c67ba30081a2718359e979d9985e5c2cc361eab02ec050d8a24e74ead74e44e4'),
    'c-ares-1.34.9-r0.apk': (113180,
        '704193543b3545becd01384efb4f0fea7daf6ee4a636d4120f27e4f904bd9a51'),
    'git-2.56.1-r0.apk': (3725814,
        'e67afa2053e54794f80d4cde76f5a1003413f0f6a6bc4f4b8e3f1ea8ba70ed04'),
    'git-init-template-2.56.1-r0.apk': (10828,
        'ac783b918e63820d7dc2fee5596ca4a272cfef63d5dc31952fcf6e0ffdaafe9e'),
    'libcurl-8.24.0-r0.apk': (372756,
        '9d5fac45f2cf4828a57a82f92abd01af839316e1060d1e1ed3178648100f4281'),
    'libexpat-2.11.0-r0.apk': (65231,
        '1d397c489b4790fd35ff5d697882d5dfb3b91dc8d28b214812db36f7505760f6'),
    'libidn2-2.3.8-r0.apk': (104624,
        'a94195a91e5b8fabdd36d15512c105ac57e4ed4e5f17fe9df9a640ab9912d119'),
    'libpsl-0.21.5-r3.apk': (54693,
        'de8ff95a0a92d8820ec6fc35c8d4f70ed5e3bbedb6d7d2454d77f79d5bb778e3'),
    'libunistring-1.4.2-r0.apk': (743688,
        '395e8f8778d969718746266339546d9333afec1129993b732f3bacb7ab5254e7'),
    'nghttp2-libs-1.71.0-r0.apk': (63605,
        '3e542df1d06b72257c820bf02651de589fe05403bcf2420319ffe2afcd032810'),
    'pcre2-10.49-r0.apk': (323100,
        '84902f21a0c62429d59e06e5a1f572619eee7da3770c07070bdb66dea395b85c'),
    'zstd-libs-1.6.0-r1.apk': (346565,
        'caf4a298cda1f30b9c538dc51cd6871993f4595d2e05c95d611dab305a713b7b'),
}
FILES = {
    **{name: (MAIN + name, *info) for name, info in GIT.items()},
    'rootfs.tgz': (ALPINE + 'alpine-minirootfs-3.25.1-x86_64.tar.gz', 3722961,
                   'b1382140c8e6c1b83d2aa7a1e2f1ea96d049110e9e75f79ea64af63ec0fa5a53'),
    'vmlinuz-virt': (NETBOOT + 'vmlinuz-virt', 13521408,
                     'e0d2b6564c86a6979191387635e362b980ae948046dc0e4c85112064245adea2'),
    'initramfs-virt': (NETBOOT + 'initramfs-virt', 9621066,
                       '229a8c43670fb2bebcfa8d8970cd91db64475b96ac00e7b949f6b681ff61c878'),
    'codex.tgz': (CODEX, 165453522,
                  '7417711678b464eee70664126e39e88bb3c84c2928da0e71f14b56e04ff5c09f'),
}
MODULES = ('virtio_blk', 'e1000', 'fat', 'vfat', 'nls_cp437', 'nls_iso8859-1', 'nls_utf8')


def verify(path, size, digest):
    if not path.is_file() or path.stat().st_size != size:
        return False
    h = hashlib.sha256()
    with path.open('rb') as stream:
        while data := stream.read(1 << 20):
            h.update(data)
    return h.hexdigest() == digest


def acquire(cache, offline):
    cache.mkdir(parents=True, exist_ok=True)
    for name, (url, size, digest) in FILES.items():
        path = cache / name
        if verify(path, size, digest):
            continue
        if offline:
            raise ValueError('Missing or incorrect local file: ' + name)
        print('Downloading', name, flush=True)
        with tempfile.TemporaryDirectory(dir=cache) as folder:
            partial = Path(folder) / name
            with urllib.request.urlopen(url, timeout=90) as response, partial.open('xb') as stream:
                if not response.geturl().startswith('https://'):
                    raise ValueError('Unexpected download protocol')
                while chunk := response.read(1 << 20):
                    stream.write(chunk)
                    if stream.tell() > size:
                        raise ValueError('Unexpected download size: ' + name)
            if not verify(partial, size, digest):
                raise ValueError('Download integrity check failed: ' + name)
            os.replace(partial, path)


def unpack_modules(path):
    with gzip.open(path) as stream:
        data = stream.read(64 << 20)
    found = {}
    at = 0
    while data[at:at + 6] == b'070701':
        size = int(data[at + 54:at + 62], 16)
        length = int(data[at + 94:at + 102], 16)
        name = data[at + 110:at + 109 + length].decode('utf8')
        at = (at + 110 + length + 3) & ~3
        if not 0 < length <= 4096 or at + size > len(data):
            raise ValueError('Invalid Alpine netboot archive')
        base = name.rsplit('/', 1)[-1]
        if base.endswith('.ko') and base[:-3] in MODULES:
            found[base] = data[at:at + size]
        at = (at + size + 3) & ~3
    if len(found) != len(MODULES):
        raise ValueError('Incomplete set of kernel modules')
    return found


class Ramdisk:
    """A newc archive. No tar paths or symlinks touch the Windows filesystem."""
    def __init__(self):
        self.data = bytearray()
        self.index = 0

    def add(self, name, mode, contents=b'', device=(0, 0)):
        self.index += 1
        path = name.encode('utf8') + b'\0'
        fields = [self.index, mode, 0, 0, 1, 0, len(contents), 0, 0, *device, len(path), 0]
        self.data.extend(b'070701' + b''.join(b'%08x' % n for n in fields))
        self.data.extend(path)
        self.data.extend(bytes(-len(self.data) & 3))
        self.data.extend(contents)
        self.data.extend(bytes(-len(self.data) & 3))

    def finish(self):
        self.add('TRAILER!!!', 0)
        self.data.extend(bytes(-len(self.data) & 511))
        return gzip.compress(bytes(self.data), compresslevel=3, mtime=0)


def rootfs(cache, startup):
    image = Ramdisk()
    with tarfile.open(cache / 'rootfs.tgz') as archive:
        for item in archive:
            name = item.name.removeprefix('./')
            if name in ('', '.'):
                continue
            if item.isdir():
                image.add(name, stat.S_IFDIR | item.mode)
            elif item.issym():
                image.add(name, stat.S_IFLNK | 0o777, item.linkname.encode('utf8'))
            elif item.isfile() or item.islnk():
                image.add(name, stat.S_IFREG | item.mode, archive.extractfile(item).read())
    image.add('dev/console', stat.S_IFCHR | 0o600, device=(5, 1))
    image.add('modules', stat.S_IFDIR | 0o755)
    for name, contents in unpack_modules(cache / 'initramfs-virt').items():
        image.add('modules/' + name, stat.S_IFREG | 0o644, contents)
    image.add('packages', stat.S_IFDIR | 0o755)
    for name in GIT:
        image.add('packages/' + name, stat.S_IFREG | 0o644, (cache / name).read_bytes())
    image.add('init', stat.S_IFREG | 0o755, startup.replace(b'\r\n', b'\n'))
    return image.finish()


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
            disk.write(name, archive.extractfile(item).read(), item.mtime)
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
