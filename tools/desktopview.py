"""Run a fixed Linux desktop application for the MiniOS foreground window."""
from contextlib import ExitStack
from pathlib import Path
import secrets
import select
import socket
import struct
import subprocess
import time

if __package__:
    from . import desktopkit
    from .linuxvm import LocalSession, VMDriver, read_exact
else:
    import desktopkit
    from linuxvm import LocalSession, VMDriver, read_exact

KIT = desktopkit.OUT
MAGIC = b'LXA1'
MAX_EVENTS = 128
MAX_FRAME = 2 << 20


def available(kit):
    return all((kit / name).is_file() for name in ('kernel', 'initrd.gz', 'apps.img'))


def command(emulator, port, tag, accelerated):
    return desktopkit.qemu(emulator, 1024, accelerated) + [
        '-serial', 'null', '-kernel', 'kernel', '-initrd', 'initrd.gz', '-rtc', 'base=utc',
        '-append', f'console=ttyS0 quiet panic=-1 display_id={tag}',
        '-drive', 'file=apps.img,if=virtio,format=raw,readonly=on',
        '-netdev', 'user,id=n', '-device', 'e1000,netdev=n', '-device', 'virtio-serial-pci',
        '-chardev', f'socket,id=graphics,host=127.0.0.1,port={port},server=off,nodelay=on',
        '-device', 'virtserialport,chardev=graphics,name=org.minios.app,nr=1']


class DesktopSession(LocalSession):
    def handle(self):
        server, guest = self.server, self.request
        guest.settimeout(3)
        try:
            if not secrets.compare_digest(read_exact(guest, 37), server.hello + b'\x00'):
                return
            if server.stopping.is_set() or not server.slot.acquire(blocking=False):
                guest.sendall(MAGIC + b'\x01')
                return
            try:
                self.launch()
            finally:
                server.slot.release()
        except (EOFError, OSError):
            pass

    def launch(self):
        server, guest = self.server, self.request
        tag = secrets.token_hex(16)
        with ExitStack() as stack:
            try:
                listener = self.listen(stack)
                args = command(server.emulator, listener.getsockname()[1], tag, server.accelerated)
                vm = subprocess.Popen(args, cwd=server.kit, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                      stderr=subprocess.DEVNULL, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
            except OSError:
                guest.sendall(MAGIC + b'\x02')
                return
            try:
                try:
                    machine = self.accept(stack, listener)
                    if not self.ready(machine, vm, tag):
                        guest.sendall(MAGIC + b'\x02')
                        return
                except (EOFError, OSError):
                    guest.sendall(MAGIC + b'\x02')
                    return
                guest.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                guest.sendall(MAGIC + b'\x00')
                self.frames(machine)
            finally:
                # The only backing disk is read-only. Ending the VM releases
                # the X display, RAM overlay and temporary application profile.
                if vm.poll() is None:
                    vm.terminate()
                try:
                    vm.wait(timeout=4)
                except subprocess.TimeoutExpired:
                    vm.kill()
                    vm.wait()

    def ready(self, machine, vm, tag):
        until = time.monotonic() + 90
        while not self.server.stopping.is_set() and vm.poll() is None and time.monotonic() < until:
            ready, _, _ = select.select([self.request, machine], [], [], .25)
            if self.request in ready:
                break
            if machine in ready:
                return secrets.compare_digest(read_exact(machine, 32), tag.encode('ascii'))
        return False

    def frames(self, machine):
        guest = self.request
        until = time.monotonic() + 8 * 3600
        while not self.server.stopping.is_set() and time.monotonic() < until:
            ready, _, _ = select.select([guest, machine], [], [], .25)
            if machine in ready:  # Closed or unsolicited data
                break
            if guest not in ready:
                continue
            header = read_exact(guest, 4)
            count, = struct.unpack('<I', header)
            if count > MAX_EVENTS:
                break
            machine.sendall(header + read_exact(guest, 12 * count))
            header = read_exact(machine, 4)
            length, = struct.unpack('<I', header)
            if length > MAX_FRAME:
                break
            guest.sendall(header + read_exact(machine, length))


class DesktopDriver(VMDriver):
    def __init__(self, emulator, kit=KIT, accelerated=True):
        if not available(Path(kit)):
            raise ValueError('Build the Linux desktop kit first')
        super().__init__(DesktopSession, 'desktopvm', MAGIC, emulator, kit, accelerated)
