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
    from . import desktopkit, linuxprofiles
    from .linuxvm import LocalSession, VMDriver, read_exact
else:
    import desktopkit
    import linuxprofiles
    from linuxvm import LocalSession, VMDriver, read_exact

KIT = desktopkit.OUT
MAGIC = b'LXA1'
MAX_EVENTS = 128
MAX_FRAME = 2 << 20
PROGRESS = 0xffffffff


def available(kit):
    return all((kit / name).is_file() for name in ('kernel', 'initrd.gz', 'apps.img'))


def display(emulator, port, tag, accelerated, memory, disks, *, network=True, media=''):
    nic = ['-netdev', 'user,id=n', '-device', 'e1000,netdev=n'] if network else ['-nic', 'none']
    return desktopkit.qemu(emulator, memory, accelerated) + [
        '-serial', 'null', '-kernel', 'kernel', '-initrd', 'initrd.gz', '-rtc', 'base=utc',
        '-append', f'console=ttyS0 quiet panic=-1 display_id={tag}' + (f' media={media}' if media else ''),
        *disks,
        *nic, '-device', 'virtio-serial-pci',
        '-chardev', f'socket,id=graphics,host=127.0.0.1,port={port},server=off,nodelay=on',
        '-device', 'virtserialport,chardev=graphics,name=org.minios.app,nr=1']


def command(emulator, port, tag, accelerated):
    disks = ['-drive', 'file=apps.img,if=virtio,format=raw,readonly=on']
    return display(emulator, port, tag, accelerated, 1024, disks)


class DesktopSession(LocalSession):
    modes = (0,)
    progress = False
    grace = 0
    frame_timeout = 8

    def command(self, port, tag, resources):
        args = command(self.server.emulator, port, tag, self.server.accelerated)
        if self.server.persistent:
            self.grace = 20
            linuxprofiles.attach(args, self.server.kit, resources)
        return args

    def handle(self):
        server, guest = self.server, self.request
        guest.settimeout(3)
        try:
            hello = read_exact(guest, 37)
            self.mode = hello[-1]
            if not secrets.compare_digest(hello[:-1], server.hello) or self.mode not in self.modes:
                return
            if server.stopping.is_set() or not server.slot.acquire(blocking=False):
                guest.sendall(server.hello[:4] + b'\x01')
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
                args = self.command(listener.getsockname()[1], tag, stack)
                vm = subprocess.Popen(args, cwd=server.kit, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                      stderr=subprocess.DEVNULL, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
            except OSError:
                guest.sendall(server.hello[:4] + b'\x02')
                return
            machine = None
            try:
                try:
                    machine = self.accept(stack, listener)
                    if not self.ready(machine, vm, tag):
                        guest.sendall(server.hello[:4] + b'\x02')
                        return
                except (EOFError, OSError):
                    guest.sendall(server.hello[:4] + b'\x02')
                    return
                guest.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                guest.sendall(server.hello[:4] + b'\x00')
                machine.settimeout(self.frame_timeout)
                self.frames(machine)
            finally:
                if self.grace and vm.poll() is None:
                    # EOF releases the private display. Let a writable guest
                    # close its client and flush the library before poweroff.
                    if machine:
                        try:
                            machine.shutdown(socket.SHUT_RDWR)
                        except OSError:
                            pass
                        machine.close()
                    try:
                        vm.wait(timeout=self.grace)
                    except subprocess.TimeoutExpired:
                        pass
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
            header = read_exact(machine, 4, self.frame_timeout)
            length, = struct.unpack('<I', header)
            if self.progress and length == PROGRESS:
                length = 4
            if length > MAX_FRAME:
                break
            guest.sendall(header + read_exact(machine, length, self.frame_timeout))


class DesktopDriver(VMDriver):
    def __init__(self, emulator, kit=KIT, accelerated=True, persistent=False):
        if not available(Path(kit)):
            raise ValueError('Build the Linux desktop kit first')
        self.persistent = persistent
        super().__init__(DesktopSession, 'desktopvm', MAGIC, emulator, kit, accelerated)
