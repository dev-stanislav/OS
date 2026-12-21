"""Helpers shared by the behaviour tests."""
import base64
import fcntl
import hashlib
import os
import pty
import re
import select
import shutil
import signal
import struct
import subprocess
import tempfile
import termios
import time

SANITIZER = re.compile(rb"runtime error:|AddressSanitizer|LeakSanitizer")


ACCOUNTS = {
    "passwd": "root:x:0:0:Administrator:/root:/bin/sh\n"
              "user:x:1000:100:MiniOS User:/Users/user:/System/Commands/sh\n",
    "group": "wheel:x:0:root,user\nusers:x:100:\naudio:x:20:user\n",
    # The passwords are "root" and "user".
    "shadow": "root:%s:20000:0:99999:7:::\nuser:%s:20000:0:99999:7:::\n",
}


def password_hash(password, rounds=1000, salt=b"0123456789abcdef"):
    def text(data):
        return base64.b64encode(data).decode().rstrip("=").replace("+", ".")
    key = hashlib.pbkdf2_hmac("sha256", password.encode(), salt, rounds)
    return "$pbkdf2-sha256$%d$%s$%s" % (rounds, text(salt), text(key))


class Result:
    def __init__(self, out, err, status):
        self.out, self.err, self.status = out, err, status


class Terminal:
    """A program on a pseudo terminal, used like a person would."""

    def __init__(self, suite, argv, cwd=None, env=None, size=(24, 80)):
        environment = dict(suite.env, **dict({"TERM": "xterm"}, **(env or {})))
        self.output = self.seen = b""
        self.status = None
        self.pid, self.fd = pty.fork()
        if not self.pid:
            try:
                fcntl.ioctl(0, termios.TIOCSWINSZ, struct.pack("4H", size[0], size[1], 0, 0))
                os.chdir(cwd or suite.root)
                os.execve(suite.program(argv[0]), argv, environment)
            finally:
                os._exit(126)

    def read(self, seconds):
        if not select.select([self.fd], [], [], seconds)[0]:
            return False
        try:
            data = os.read(self.fd, 65536)
        except OSError:
            data = b""
        self.output += data
        self.seen += data
        return bool(data)

    def wait(self, pattern, seconds=10):
        """Read until the text appears; what was read counts only once."""
        pattern = re.compile(pattern if isinstance(pattern, bytes) else pattern.encode(), re.S)
        end = time.monotonic() + seconds
        while True:
            found = pattern.search(self.seen)
            if found:
                self.seen = self.seen[found.end():]
                return True
            if time.monotonic() > end or not self.read(max(0.01, end - time.monotonic())):
                return False

    def send(self, text):
        os.write(self.fd, text if isinstance(text, bytes) else text.encode())

    def quiet(self, seconds=0.15):
        """Read until nothing more comes: the program waits for keys."""
        while self.read(seconds):
            pass

    def finish(self, seconds=10):
        """The exit status; a program that does not end is killed."""
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            self.read(0.02)
            pid, status = os.waitpid(self.pid, os.WNOHANG)
            if pid:
                self.quiet(0.02)
                os.close(self.fd)
                self.status = os.waitstatus_to_exitcode(status)
                return self.status
        os.kill(self.pid, signal.SIGKILL)
        os.waitpid(self.pid, 0)
        os.close(self.fd)
        return None


class Suite:
    def __init__(self, bin_dir, verbose, pattern):
        self.bin, self.verbose, self.pattern = bin_dir, verbose, pattern
        self.passed = self.failed = self.skipped = 0
        self.root = tempfile.mkdtemp(prefix="minios-shell-")
        self.count = 0
        self.config = self.accounts()
        self.env = {"PATH": "/usr/bin:/bin", "HOME": "/root", "LC_ALL": "C.UTF-8", "TERM": "dumb",
                    "TZ": "UTC0", "FAKE_CONFIG": self.config,
                    "ASAN_OPTIONS": "detect_leaks=0:detect_stack_use_after_return=0",
                    "UBSAN_OPTIONS": "print_stacktrace=1"}

    def wanted(self, name):
        return self.pattern in name

    def directory(self):
        self.count += 1
        path = os.path.join(self.root, str(self.count))
        os.mkdir(path)
        return path

    def accounts(self):
        """A fresh account database; programs find it through FAKE_CONFIG."""
        path = self.directory()
        for name, text in ACCOUNTS.items():
            if name == "shadow":
                text = text % (password_hash("root"), password_hash("user"))
            with open(os.path.join(path, name), "w") as f:
                f.write(text)
        os.chmod(os.path.join(path, "shadow"), 0o600)
        return path

    def program(self, name):
        return os.path.join(self.bin, name)

    def run(self, argv, cwd=None, data=b"", env=None, timeout=20, ours=True):
        """Run a program: ours by name, or (ours=False) one of the system."""
        if ours:
            argv = [self.program(argv[0])] + list(argv[1:])
        if isinstance(data, str):
            data = data.encode()
        try:
            p = subprocess.run(argv, input=data, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                               cwd=cwd or self.root, env=dict(self.env, **(env or {})), timeout=timeout)
        except subprocess.TimeoutExpired as error:
            return Result(error.stdout or b"", b"timeout", 999)
        return Result(p.stdout, p.stderr, p.returncode)

    def check(self, name, good, detail=""):
        if good:
            self.passed += 1
            if self.verbose:
                print("ok      " + name)
        else:
            self.failed += 1
            print("FAILED  %s\n%s" % (name, detail[:4000]))
        return good

    def expect(self, name, result, out=None, status=0, err=None):
        """Compare a result; `out` is text, bytes or a compiled pattern."""
        if SANITIZER.search(result.err):
            return self.check(name, False, result.err.decode(errors="replace")[-3000:])
        good = status is None or result.status == status
        if isinstance(out, str):
            out = out.encode()
        if isinstance(out, bytes):
            good = good and result.out == out
        elif out is not None:
            good = good and out.search(result.out.decode(errors="replace")) is not None
        if err is not None:
            good = good and re.search(err, result.err.decode(errors="replace")) is not None
        return self.check(name, good, "  status %s, expected %s\n  output   %r\n  expected %r\n  stderr   %r" % (
            result.status, status, result.out[:1500], getattr(out, "pattern", out), result.err[:600]))

    def finish(self):
        shutil.rmtree(self.root, ignore_errors=True)
        print("shell: %d passed, %d failed%s" % (
            self.passed, self.failed, ", %d skipped" % self.skipped if self.skipped else ""))
        return 1 if self.failed or not self.passed else 0
