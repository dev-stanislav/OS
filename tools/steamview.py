"""Start the fixed Ubuntu Steam client with a private, persistent library."""
from pathlib import Path

if __package__:
    from . import desktopview, ubuntukit
    from .linuxvm import VMDriver
else:
    import desktopview
    import ubuntukit
    from linuxvm import VMDriver

KIT = ubuntukit.ROOT / 'images/steamvm'
MAGIC = b'SVM1'


def available(kit):
    return ubuntukit.available(kit)


def command(emulator, port, tag, accelerated, disposable):
    home = 'empty.qcow2,if=virtio,format=qcow2,snapshot=on' if disposable else 'library.qcow2,if=virtio,format=qcow2'
    disks = ['-drive', 'file=base.qcow2,if=virtio,format=qcow2,snapshot=on', '-drive', 'file=' + home]
    return desktopview.display(emulator, port, tag, accelerated, 2048, disks)


class SteamSession(desktopview.DesktopSession):
    progress = True
    # A cold update can leave gigabytes of pending ext4 and qcow2 writes.
    grace = 150
    frame_timeout = 70

    def command(self, port, tag, resources):
        driver = self.server
        if not driver.disposable:
            ubuntukit.library(driver.kit)
        return command(driver.emulator, port, tag, driver.accelerated, driver.disposable)


class SteamDriver(VMDriver):
    def __init__(self, emulator, kit=KIT, accelerated=True, disposable=False):
        if not available(Path(kit)):
            raise ValueError('Build the Steam kit first')
        self.disposable = disposable
        super().__init__(SteamSession, 'steamvm', MAGIC, emulator, kit, accelerated)
