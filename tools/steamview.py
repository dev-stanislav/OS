"""Start the fixed Ubuntu Steam client with a private, persistent library."""
import os
from pathlib import Path
import shutil
import struct
import tempfile

if __package__:
    from . import desktopview, steamkit
    from .linuxvm import VMDriver
else:
    import desktopview
    import steamkit
    from linuxvm import VMDriver

KIT = steamkit.OUT
MAGIC = b'SVM1'


def valid_disk(path, size):
    # Only the standalone qcow2 images made by steamkit, with no backing file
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
    return (all((kit / name).is_file() for name in steamkit.ARTIFACTS)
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
        raise OSError('Invalid Steam library disk')


def command(emulator, port, tag, accelerated, disposable):
    home = 'empty.qcow2,if=virtio,format=qcow2,snapshot=on' if disposable else 'library.qcow2,if=virtio,format=qcow2'
    disks = ['-drive', 'file=base.qcow2,if=virtio,format=qcow2,snapshot=on', '-drive', 'file=' + home]
    return desktopview.display(emulator, port, tag, accelerated, 2048, disks)


class SteamSession(desktopview.DesktopSession):
    progress = True
    grace = 18

    def command(self, port, tag):
        driver = self.server
        if not driver.disposable:
            library(driver.kit)
        return command(driver.emulator, port, tag, driver.accelerated, driver.disposable)


class SteamDriver(VMDriver):
    def __init__(self, emulator, kit=KIT, accelerated=True, disposable=False):
        if not available(Path(kit)):
            raise ValueError('Build the Steam kit first')
        self.disposable = disposable
        super().__init__(SteamSession, 'steamvm', MAGIC, emulator, kit, accelerated)
