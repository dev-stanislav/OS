"""Drive a MiniOS virtual machine: serial console, keyboard, mouse, screenshots.

    with VM(arch="i686", kernel="build/i686-debug/kernel", cmdline="...") as vm:
        vm.wait_serial(r"login:")
        vm.type_text("ls\n")
        vm.screenshot("out.png")

Only temporary disk images may be attached: use `snapshot=True` (default) to
leave the image untouched, or pass a copy.
"""
import codecs
import json
import os
import re
import shutil
import socket
import subprocess
import tempfile
import threading
import time

PANIC = re.compile(r"\*\*\* (KERNEL )?PANIC|\[KTEST\] FAIL")

QCODES = {
    " ": "spc", "\n": "ret", "\t": "tab", "\b": "backspace", "\x1b": "esc",
    "-": "minus", "=": "equal", "[": "bracket_left", "]": "bracket_right",
    ";": "semicolon", "'": "apostrophe", "`": "grave_accent", "\\": "backslash",
    ",": "comma", ".": "dot", "/": "slash",
}
SHIFTED = dict(zip('!@#$%^&*()_+{}:"~|<>?', "1234567890-=[];'`\\,./"))


# UEFI firmware (code, variables) as installed by common packages.
FIRMWARE = [
    ("/usr/share/OVMF/OVMF_CODE_4M.fd", "/usr/share/OVMF/OVMF_VARS_4M.fd"),
    ("/usr/share/OVMF/OVMF_CODE.fd", "/usr/share/OVMF/OVMF_VARS.fd"),
    ("/usr/share/edk2/x64/OVMF_CODE.4m.fd", "/usr/share/edk2/x64/OVMF_VARS.4m.fd"),
    ("/usr/share/edk2/ovmf/OVMF_CODE.fd", "/usr/share/edk2/ovmf/OVMF_VARS.fd"),
]


class VMError(Exception):
    pass


def uefi_firmware():
    """Paths of the 64-bit UEFI firmware, or None when it is not installed."""
    return next((pair for pair in FIRMWARE if all(map(os.path.exists, pair))), None)


class VM:
    def __init__(self, arch="i686", kernel=None, initrd=None, cmdline="", disks=(),
                 cdrom=None, memory=512, extra=(), snapshot=True, name="vm",
                 out_dir="tests/out", pointer="ps2", net="user", binary=None, uefi=False):
        os.makedirs(out_dir, exist_ok=True)
        self.name, self.out_dir = name, out_dir
        self.binary = binary or ("qemu-system-x86_64" if arch == "x86_64" else "qemu-system-i386")
        self.tmp = tempfile.mkdtemp(prefix="minios-")
        self.qmp_address = self._channel("qmp")
        self.serial_address = self._channel("serial")
        self.pointer = pointer
        self.serial = ""
        self.serial_ended = False       # QEMU closed the line: nothing more will come
        self.serial_lock = threading.Condition()
        self.process = self.qmp = self.serial_socket = None
        args = [self.binary, "-m", str(memory), "-display", "none", "-vga", "std",
                "-no-reboot",
                "-chardev", "socket,id=qmp0,%s,server=on,wait=off" % self._option(self.qmp_address),
                "-mon", "chardev=qmp0,mode=control",
                "-chardev", "socket,id=ser0,%s,server=on,wait=on" % self._option(self.serial_address),
                "-serial", "chardev:ser0",
                "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04",
                "-audiodev", "none,id=snd0", "-device", "ac97,audiodev=snd0",
                "-rtc", "base=utc"]
        if net:
            args += ["-netdev", "%s,id=net0" % net, "-device", "e1000,netdev=net0"]
        else:
            args += ["-nic", "none"]
        if pointer == "usb-tablet":
            args += ["-usb", "-device", "usb-tablet"]
        elif pointer == "virtio-tablet":
            args += ["-device", "virtio-tablet-pci"]
        if kernel:
            args += ["-kernel", kernel]
            if cmdline:
                args += ["-append", cmdline]
            if initrd:
                # The multiboot loader splits the module path at the first
                # space, even when the host already passed a single argument.
                if " " in os.fspath(initrd):
                    try:
                        local = os.path.relpath(initrd)
                    except ValueError:  # Windows, on a different drive
                        local = initrd
                    if " " in os.fspath(local):
                        # A temporary directory can itself contain spaces.
                        # Give QEMU only a local basename in that case.
                        self.module_dir = tempfile.TemporaryDirectory(dir=os.curdir, prefix="minios-module-")
                        local = os.path.join(os.path.basename(self.module_dir.name), "initrd.tar")
                        shutil.copyfile(initrd, local)
                    initrd = local
                args += ["-initrd", initrd]
        if cdrom:
            args += ["-cdrom", cdrom, "-boot", "d"]
        if uefi:
            firmware = uefi_firmware()
            if not firmware:
                raise VMError("UEFI firmware (package ovmf) is not installed")
            variables = os.path.join(self.tmp, "vars.fd")
            shutil.copyfile(firmware[1], variables)
            args += ["-drive", "if=pflash,format=raw,readonly=on,file=" + firmware[0],
                     "-drive", "if=pflash,format=raw,file=" + variables]
        for index, disk in enumerate(disks):
            spec = "file=%s,format=raw,if=ide,index=%d" % (disk, index)
            args += ["-drive", spec + (",snapshot=on" if snapshot else "")]
        self.args = args + list(extra)

    # Unix sockets where Python has them, local TCP ports on Windows.
    def _channel(self, name):
        if hasattr(socket, "AF_UNIX"):
            return os.path.join(self.tmp, name + ".sock")
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            return probe.getsockname()

    @staticmethod
    def _option(address):
        return "path=" + address if isinstance(address, str) else "host=%s,port=%d" % address

    # -- life cycle --------------------------------------------------------
    def __enter__(self):
        return self.start()

    def __exit__(self, kind, value, traceback):
        if kind is not None and self.alive():
            try:
                self.screenshot(os.path.join(self.out_dir, self.name + "-failure.png"))
            except Exception:
                pass
        self.stop()

    def start(self):
        self.process = subprocess.Popen(self.args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.serial_socket = self._connect(self.serial_address)
        threading.Thread(target=self._read_serial, daemon=True).start()
        self.qmp_socket = self._connect(self.qmp_address)
        self.qmp = self.qmp_socket.makefile("rw")
        self.qmp.readline()
        self.command("qmp_capabilities")
        return self

    def _connect(self, address):
        for _ in range(200):
            if self.process.poll() is not None:
                raise VMError("QEMU exited: " + self.process.stdout.read().decode(errors="replace"))
            try:
                family = socket.AF_UNIX if isinstance(address, str) else socket.AF_INET
                sock = socket.socket(family)
                sock.connect(address)
                return sock
            except OSError:
                time.sleep(0.05)
        raise VMError("cannot connect to %s" % (address,))

    def alive(self):
        return self.process is not None and self.process.poll() is None

    def stop(self):
        if self.alive():
            try:
                self.command("quit")
                self.process.wait(5)
            except Exception:
                self.process.kill()
                self.process.wait()
        with open(os.path.join(self.out_dir, self.name + ".serial.log"), "w") as log:
            log.write(self.serial)
        shutil.rmtree(self.tmp, ignore_errors=True)
        if hasattr(self, "module_dir"):
            self.module_dir.cleanup()

    def wait_exit(self, timeout=60):
        """Wait until the guest leaves QEMU; returns the exit status.
        The kernel's debug-exit port gives (value << 1) | 1."""
        try:
            return self.process.wait(timeout)
        except subprocess.TimeoutExpired:
            raise VMError("guest still running after %ss" % timeout)

    # -- monitor --------------------------------------------------------------
    def command(self, name, **arguments):
        self.qmp.write(json.dumps({"execute": name, "arguments": arguments}) + "\n")
        self.qmp.flush()
        while True:
            try:
                line = self.qmp.readline()
            except OSError:
                line = ""
            if not line:
                output = b"" if self.alive() else self.process.stdout.read()
                raise VMError("QEMU closed the monitor during %s %s"
                              % (name, output.decode(errors="replace")))
            reply = json.loads(line)
            if "return" in reply:
                return reply["return"]
            if "error" in reply:
                raise VMError("%s: %s" % (name, reply["error"].get("desc")))

    def screenshot(self, path):
        path = os.path.abspath(path)
        self.command("screendump", filename=path, format="png")
        return path

    # -- serial -----------------------------------------------------------------
    def _read_serial(self):
        decoder = codecs.getincrementaldecoder("utf-8")("replace")      # characters may arrive in pieces
        while True:
            try:
                data = self.serial_socket.recv(4096)
            except OSError:
                data = b""
            with self.serial_lock:
                # A "\r\n" may be split as well.
                self.serial = self.serial.removesuffix("\r") + (("\r" if self.serial.endswith("\r") else "") +
                                                                 decoder.decode(data)).replace("\r\n", "\n")
                self.serial_ended = not data
                self.serial_lock.notify_all()
            if not data:
                return

    def wait_serial(self, pattern, timeout=60, start=0, allow_panic=False):
        """Wait for a regular expression in the serial output (searching from
        offset `start`); returns the match."""
        regex = re.compile(pattern, re.M)
        deadline = time.monotonic() + timeout
        with self.serial_lock:
            while True:
                match = regex.search(self.serial, start)
                if match:
                    return match
                if not allow_panic and PANIC.search(self.serial, start):
                    # Let the report finish before giving up.
                    self.serial_lock.wait(1.0)
                    raise VMError("guest failed:\n" + self.serial[-3000:])
                remaining = deadline - time.monotonic()
                if remaining <= 0 or self.serial_ended:
                    state = "guest stopped" if self.serial_ended else "timeout"
                    raise VMError("%s waiting for %r; serial tail:\n%s"
                                  % (state, pattern, self.serial[-3000:]))
                self.serial_lock.wait(min(remaining, 0.5))

    def send_serial(self, text):
        self.serial_socket.sendall(text.encode())

    runs = 0
    status = 0                          # exit status of the last run()

    def run(self, command, timeout=30, check=False):
        """Type a shell command on the serial console and return its output."""
        self.runs += 1
        mark, start = self.runs, len(self.serial)
        self.send_serial("echo '@<%d'; %s; echo \"@>%d $?\"\n" % (mark, command, mark))
        # In the echo of the command line quotes follow the marks.
        match = self.wait_serial(r"(?s)@<%d\n(.*?)@>%d (\d+)\n" % (mark, mark), timeout, start)
        self.status = int(match.group(2))
        if check and self.status:
            raise AssertionError("%s: status %d\n%s" % (command, self.status, match.group(1)))
        return match.group(1).rstrip("\n")

    # -- keyboard ------------------------------------------------------------------
    def _key(self, code, down):
        self.command("input-send-event", events=[
            {"type": "key", "data": {"down": down, "key": {"type": "qcode", "data": code}}}])

    def key(self, *codes, hold=0.02):
        """Press a chord, e.g. key("ctrl", "c")."""
        for code in codes:
            self._key(code, True)
            time.sleep(0.005)
        time.sleep(hold)
        for code in reversed(codes):
            self._key(code, False)
        time.sleep(0.02)

    def type_text(self, text):
        for char in text:
            shift = char.isupper() or char in SHIFTED
            char = SHIFTED.get(char, char.lower())
            code = QCODES.get(char, char)
            self.key(*(("shift", code) if shift else (code,)), hold=0.01)

    # -- mouse -----------------------------------------------------------------------
    # A plain PS/2 mouse is relative: tests first call home_pointer(), which pushes
    # the pointer into the top-left corner, and then positions are tracked here.
    pointer_x = pointer_y = 0
    screen = (1280, 800)
    _absolute = False

    def absolute(self):
        """True once the guest uses a pointer that reports positions."""
        if not self._absolute:
            self._absolute = any(m["absolute"] and m["current"] for m in self.command("query-mice"))
        return self._absolute

    def _relative(self, dx, dy):
        self.command("input-send-event", events=[
            {"type": "rel", "data": {"axis": "x", "value": dx}},
            {"type": "rel", "data": {"axis": "y", "value": dy}}])

    def home_pointer(self):
        if self.absolute():
            return self.move(0, 0)
        for _ in range(20):
            self._relative(-200, -200)
            time.sleep(0.01)
        self.pointer_x = self.pointer_y = 0

    def move(self, x, y, steps=None):
        """Move to absolute screen coordinates (in guest pixels)."""
        dx, dy = x - self.pointer_x, y - self.pointer_y
        if self.absolute():
            for step in range(1, (steps or 1) + 1):
                at = (self.pointer_x + dx * step / (steps or 1), self.pointer_y + dy * step / (steps or 1))
                self.command("input-send-event", events=[
                    {"type": "abs", "data": {"axis": axis, "value": round(value * 32767 / (size - 1))}}
                    for axis, value, size in zip("xy", at, self.screen)])
                time.sleep(0.012)
            self.pointer_x, self.pointer_y = x, y
            time.sleep(0.03)
            return
        steps = steps or max(1, (max(abs(dx), abs(dy)) + 99) // 100)
        for step in range(1, steps + 1):
            tx, ty = self.pointer_x + dx * step // steps, self.pointer_y + dy * step // steps
            px = self.pointer_x + dx * (step - 1) // steps
            py = self.pointer_y + dy * (step - 1) // steps
            self._relative(tx - px, ty - py)
            time.sleep(0.012)
        self.pointer_x, self.pointer_y = x, y
        time.sleep(0.03)

    def button(self, name, down):
        self.command("input-send-event", events=[
            {"type": "btn", "data": {"down": down, "button": name}}])
        time.sleep(0.03)

    def click(self, x=None, y=None, button="left", count=1):
        if x is not None:
            self.move(x, y)
        for _ in range(count):
            self.button(button, True)
            self.button(button, False)

    def double_click(self, x=None, y=None):
        self.click(x, y, count=2)

    def drag(self, x0, y0, x1, y1, steps=10):
        self.move(x0, y0)
        self.button("left", True)
        self.move(x1, y1, steps=steps)
        self.button("left", False)

    def wheel(self, clicks):
        name = "wheel-up" if clicks > 0 else "wheel-down"
        for _ in range(abs(clicks)):
            self.button(name, True)
            self.button(name, False)
