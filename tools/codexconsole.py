"""Local terminal for a dedicated, headless Codex Linux VM."""
from contextlib import ExitStack
from pathlib import Path
import select
import secrets
import socket
import struct
import subprocess
import time

if __package__:
    from . import linuxprofiles
    from .codexprojects import prepare_workspace, workspace_lock
    from .linuxvm import LocalSession, VMDriver, read_exact
else:
    import linuxprofiles
    from codexprojects import prepare_workspace, workspace_lock
    from linuxvm import LocalSession, VMDriver, read_exact

ROOT = Path(__file__).resolve().parents[1]
KIT = ROOT / 'images/codexvm'
MODES = ('interactive', 'version', 'help', 'projects', 'development')


def command(emulator, kit, mode, rows, cols, port, tag, *, accelerated=True, workspace=False, resize_port=None):
    if mode not in MODES or not (8 <= rows <= 120 and 20 <= cols <= 300):
        raise ValueError('Invalid Codex console settings')
    accel = ['-accel', 'whpx'] if accelerated else []
    args = [str(emulator), *accel, '-accel', 'tcg,tb-size=32', '-smp', '2', '-m', '768',
            '-no-reboot', '-nodefaults', '-display', 'none', '-audiodev', 'none,id=silent',
            '-monitor', 'none', '-serial', 'none', '-kernel', str(kit / 'kernel'),
            '-initrd', str(kit / 'initrd.gz'), '-rtc', 'base=utc',
            '-append', f'console=hvc0 quiet loglevel=3 panic=-1 minios={mode} rows={rows} cols={cols} console_id={tag}',
            '-device', 'virtio-serial-pci',
            '-chardev', f'socket,id=tty,host=127.0.0.1,port={port},server=off,nodelay=on',
            '-device', 'virtconsole,chardev=tty', '-netdev', 'user,id=net',
            '-device', 'e1000,netdev=net',
            '-drive', 'file=tools.img,format=raw,if=virtio,readonly=on']
    if workspace:
        args.extend(['-drive', 'file=workspace.img,format=raw,if=virtio,cache=writethrough'])
    if resize_port is not None:
        args.extend(['-chardev', f'socket,id=resize,host=127.0.0.1,port={resize_port},server=off',
                     '-device', 'virtserialport,chardev=resize,name=org.minios.terminal,nr=1'])
    return args


def available(kit):
    return all((kit / part).is_file() for part in ('kernel', 'initrd.gz', 'tools.img'))


class Session(LocalSession):
    def handle(self):
        server, sock = self.server, self.request
        sock.settimeout(2)
        try:
            header = read_exact(sock, 41)
            if not secrets.compare_digest(header[:36], server.hello):
                return
            op, rows, cols = struct.unpack_from('<BHH', header, 36)
            if op >= len(MODES) or not 8 <= rows <= 120 or not 20 <= cols <= 300:
                return
            if server.stopping.is_set() or not server.slot.acquire(blocking=False):
                sock.sendall(b'CXT1\x01')
                return
            try:
                self.run_console(MODES[op], rows, cols)
            finally:
                server.slot.release()
        except (EOFError, OSError):
            pass

    def run_console(self, mode, rows, cols):
        server, sock = self.server, self.request
        interactive = mode in ('interactive', 'projects', 'development')
        workspace = interactive and not server.disposable
        tag = secrets.token_hex(16)
        # Windows stdio translates CR/LF and can hold a lone Enter until the
        # next key. Use byte-transparent loopback sockets with QEMU as client.
        with ExitStack() as resources:
            try:
                if workspace:
                    resources.enter_context(workspace_lock(server.kit))
                    prepare_workspace(server.kit)
                tty = self.listen(resources)
                control = self.listen(resources) if interactive else None
                args = command(server.emulator, server.kit, mode, rows, cols, tty.getsockname()[1], tag,
                               accelerated=server.accelerated, workspace=workspace,
                               resize_port=control.getsockname()[1] if control else None)
                if workspace and server.persistent and mode in ('interactive', 'projects'):
                    linuxprofiles.attach(args, server.kit, resources)
                vm = subprocess.Popen(args, cwd=server.kit, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                      stderr=subprocess.DEVNULL, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
            except (OSError, ValueError):
                sock.sendall(b'CXT1\x02')
                return
            try:
                try:
                    machine = self.accept(resources, tty)
                    resize = self.accept(resources, control) if control else None
                except OSError:
                    sock.sendall(b'CXT1\x02')
                    return
                sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                sock.sendall(b'CXT1\x00')
                self.bridge(machine, resize, tag, vm)
            finally:
                try:
                    vm.wait(timeout=12)
                except subprocess.TimeoutExpired:
                    vm.kill()
                    vm.wait()

    def input(self, machine, resize):
        size, = struct.unpack('<H', read_exact(self.request, 2))
        if size == 0:
            rows, cols = struct.unpack('<HH', read_exact(self.request, 4))
            if not 8 <= rows <= 120 or not 20 <= cols <= 300:
                raise EOFError
            resize.sendall(f'{rows} {cols}\n'.encode('ascii'))
        elif size <= 4096:
            machine.sendall(read_exact(self.request, size))
        else:
            raise EOFError

    def bridge(self, machine, resize, tag, vm):
        # Only pass input after PID 1 has identified this specific boot. Never
        # record a transcript, attach to a host terminal or resume an old VM.
        sock = self.request
        marker = b'\x1eCXT1:' + tag.encode('ascii') + b'\x1f'
        tail = b''
        ready = False
        deadline = time.monotonic() + 90
        try:
            while not self.server.stopping.is_set() and time.monotonic() < deadline:
                sources = [machine, sock] if ready else [machine]
                readable, _, _ = select.select(sources, [], [], 0.25)
                if machine in readable:
                    try:
                        chunk = machine.recv(8192)
                    except ConnectionResetError:
                        # On Windows a clean QEMU poweroff can reset the socket.
                        # Require both the exit marker and process status below.
                        break
                    if not chunk:
                        break
                    data = tail + chunk
                    if not ready:
                        start = data.find(marker)
                        if start < 0:
                            tail = data[-len(marker):]
                            continue
                        data = data[start + len(marker):]
                        ready = True
                        if resize:
                            deadline = time.monotonic() + 8 * 3600
                    # Do not split an exit marker at an arbitrary read boundary.
                    end = data.rfind(b'\x1e')
                    hold = end if end >= 0 and len(data) - end <= 10 else len(data)
                    tail = data[hold:]
                    if hold:
                        sock.sendall(struct.pack('<H', hold) + data[:hold])
                if sock in readable:
                    if not resize:
                        break
                    self.input(machine, resize)
            status = 1
            if ready and len(tail) == 10 and tail.startswith(b'\x1eEXIT:') and tail[6:9].isdigit() and tail[9] == 31:
                status = min(255, int(tail[6:9]))
                if vm.wait(timeout=12) != 0:
                    status = 1
            sock.sendall(struct.pack('<HB', 0, status))
        except subprocess.TimeoutExpired:
            pass
        finally:
            if ready and resize and vm.poll() is None:
                try:
                    machine.sendall(b'\x03\x03')
                except OSError:
                    pass


class ConsoleDriver(VMDriver):
    def __init__(self, emulator, kit=KIT, accelerated=True, disposable=False, persistent=False):
        if not available(Path(kit)):
            raise ValueError('Build the Codex kit first')
        self.disposable = disposable
        self.persistent = persistent and not disposable
        super().__init__(Session, 'codexvm', b'CXT1', emulator, kit, accelerated)
