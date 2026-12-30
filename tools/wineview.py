"""A private offline Wine desktop. Installation media never execute on the host."""
from pathlib import Path
import re
import struct
import tempfile

if __package__:
    from . import desktopview, fat, ubuntukit
    from .linuxvm import VMDriver, read_exact
else:
    import desktopview
    import fat
    import ubuntukit
    from linuxvm import VMDriver, read_exact

KIT = ubuntukit.ROOT / 'images/winevm'
MAGIC = b'WVM1'
LIMIT = 32 << 20
MEDIA = ('desktop', 'exe', 'msi')


def valid_program(data, mode):
    if mode == 2:
        return len(data) >= 512 and data.startswith(b'\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1')
    if mode != 1 or len(data) < 64 or not data.startswith(b'MZ'):
        return False
    offset, = struct.unpack_from('<I', data, 60)
    if not 64 <= offset <= len(data) - 26 or data[offset:offset+4] != b'PE\0\0':
        return False
    machine, = struct.unpack_from('<H', data, offset + 4)
    kind, = struct.unpack_from('<H', data, offset + 24)
    return (machine, kind) in ((0x14c, 0x10b), (0x8664, 0x20b))


def receive(sock, target, mode):
    # The only guest-supplied fields are a size and the file bytes. Use a
    # fixed filename on a fresh virtual FAT volume, never on a host path.
    sock.settimeout(18)
    sock.sendall(MAGIC + b'\x03')
    size, = struct.unpack('<I', read_exact(sock, 4))
    if not 0 < size <= LIMIT:
        raise OSError('Invalid installation media size')
    data = read_exact(sock, size, 100)
    if not valid_program(data, mode):
        raise OSError('Unsupported program')
    with target.open('x+b') as image:
        volume = 48 << 20
        image.truncate(volume)
        fat.format_volume(image, 0, volume, 'MINIOS')
        disk = fat.Fat(image)
        disk.write('Setup.' + MEDIA[mode], data)
        disk.commit()
    sock.settimeout(3)


def command(emulator, port, tag, accelerated, disposable, media='desktop', drive=None):
    if media not in (*MEDIA, 'files') or bool(drive) != (media != 'desktop'):
        raise ValueError('Invalid media selection')
    home = 'empty.qcow2,if=virtio,format=qcow2,snapshot=on' if disposable else 'library.qcow2,if=virtio,format=qcow2'
    disks = ['-drive', 'file=base.qcow2,if=virtio,format=qcow2,snapshot=on', '-drive', 'file=' + home]
    if drive:
        if not re.fullmatch(r'(?:tmp[a-zA-Z0-9_-]+/)?media\.img', drive):
            raise ValueError('Invalid installation disk')
        disks += ['-drive', f'file={drive},if=virtio,format=raw,readonly=on']
    return desktopview.display(emulator, port, tag, accelerated, 1536, disks, network=False, media=media)


class WineSession(desktopview.DesktopSession):
    modes = (0, 1, 2)
    progress = True
    grace = 150
    frame_timeout = 70

    def command(self, port, tag, resources):
        driver = self.server
        media, drive = MEDIA[self.mode], None
        if self.mode:
            directory = resources.enter_context(tempfile.TemporaryDirectory(dir=driver.kit))
            target = Path(directory) / 'media.img'
            receive(self.request, target, self.mode)
            drive = target.parent.name + '/' + target.name
        elif not driver.disposable:
            path = driver.kit / 'media.img'
            if path.is_file() and not path.is_symlink():
                media, drive = 'files', path.name
        if not driver.disposable:
            ubuntukit.library(driver.kit)
        return command(driver.emulator, port, tag, driver.accelerated, driver.disposable, media, drive)


class WineDriver(VMDriver):
    def __init__(self, emulator, kit=KIT, accelerated=True, disposable=False):
        if not ubuntukit.available(Path(kit)):
            raise ValueError('Build the Wine kit first')
        self.disposable = disposable
        super().__init__(WineSession, 'winevm', MAGIC, emulator, kit, accelerated)
