"""Verified downloads and deterministic initramfs images for optional Linux guests."""
import gzip
import hashlib
import os
from pathlib import Path
import re
import stat
import tarfile
import tempfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
ALPINE = 'https://dl-cdn.alpinelinux.org/alpine/v3.25/releases/x86_64/'
REPO = 'https://dl-cdn.alpinelinux.org/alpine/v3.25/'
NETBOOT = ALPINE + 'netboot-3.25.1/'
BASE = {
    'rootfs.tgz': (ALPINE + 'alpine-minirootfs-3.25.1-x86_64.tar.gz', 3722961,
                   'b1382140c8e6c1b83d2aa7a1e2f1ea96d049110e9e75f79ea64af63ec0fa5a53'),
    'vmlinuz-virt': (NETBOOT + 'vmlinuz-virt', 13521408,
                     'e0d2b6564c86a6979191387635e362b980ae948046dc0e4c85112064245adea2'),
    'initramfs-virt': (NETBOOT + 'initramfs-virt', 9621066,
                       '229a8c43670fb2bebcfa8d8970cd91db64475b96ac00e7b949f6b681ff61c878'),
}
MODULES = ('virtio_blk', 'e1000', 'fat', 'vfat', 'nls_cp437', 'nls_iso8859-1', 'nls_utf8')


def packages(path, capacity):
    result = {}
    for line in path.read_text('ascii').splitlines():
        if not line or line.startswith('#'):
            continue
        digest, count, repo, name = line.split()
        if (not re.fullmatch('[a-f0-9]{64}', digest) or repo not in ('main', 'community')
                or not re.fullmatch(r'[a-zA-Z0-9][a-zA-Z0-9_.+~-]+\.apk', name)
                or name in result or not 0 < int(count) < capacity):
            raise ValueError('Invalid package manifest')
        result[name] = (REPO + repo + '/x86_64/' + name, int(count), digest)
    if not result or sum(row[1] for row in result.values()) >= capacity:
        raise ValueError('Invalid package set')
    return result


def verify(path, size, digest):
    if not path.is_file() or path.stat().st_size != size:
        return False
    h = hashlib.sha256()
    with path.open('rb') as stream:
        while data := stream.read(1 << 20):
            h.update(data)
    return h.hexdigest() == digest


def acquire(cache, files, offline):
    cache.mkdir(parents=True, exist_ok=True)
    for name, (url, size, digest) in files.items():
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


def unpack_modules(path, modules=MODULES):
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
        if base.endswith('.ko') and base[:-3] in modules:
            found[base] = data[at:at + size]
        at = (at + size + 3) & ~3
    if len(found) != len(modules):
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


def rootfs(cache, startup, modules=MODULES, files=None):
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
    if modules:
        for name, contents in unpack_modules(cache / 'initramfs-virt', modules).items():
            image.add('modules/' + name, stat.S_IFREG | 0o644, contents)
    for path, contents in (files or {}).items():
        if contents is None:
            image.add(path, stat.S_IFDIR | 0o755)
        else:
            image.add(path, stat.S_IFREG | 0o644, contents)
    image.add('init', stat.S_IFREG | 0o755, startup.replace(b'\r\n', b'\n'))
    return image.finish()
