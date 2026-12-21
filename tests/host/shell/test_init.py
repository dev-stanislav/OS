"""Init and service(1): a real init that is not process 1, below INIT_ROOT."""
import os
import signal
import socket
import subprocess
import time

from common import SANITIZER

SERVICES = r"""
# comment
steady     always      -     -            /bin/sh -c "PATH=/usr/bin:/bin; echo hello; echo problem >&2; exec sleep 1000"
once       never       root  -            /bin/sh -c "PATH=/usr/bin:/bin; echo ran >> $OUT/once"
crash      on-failure  root  -            /bin/sh -c "PATH=/usr/bin:/bin; echo x >> $OUT/crash; exit 3"
finished   on-failure  root  -            /bin/true
absent     always      root  -            /System/Services/nothing
screen     always      root  graphical    /bin/sleep 1000
nosafe     always      root  !safe        /bin/sleep 1000
serial     always      root  console=ttyS0,!never  /bin/sleep 1000
other      always      root  console=ttyS1  /bin/sleep 1000
person     never       user  -            nice=3 /bin/sh -c "PATH=/usr/bin:/bin; echo $USER; id -G; echo $HOME; nice"
waiting    always      root  -            wait=$OUT/ready /bin/sleep 1000
stubborn   always      root  -            /bin/sh -c "PATH=/usr/bin:/bin; trap '' TERM; while :; do sleep 1; done"
bad line
wrong      sometimes   root  -            /bin/true
steady     always      root  -            /bin/true
"""


class Init:
    def __init__(self, suite, services=SERVICES, cmdline="console=ttyS0 root=auto safe", files=None):
        self.suite = suite
        self.root = suite.directory()
        self.config = suite.accounts()
        for path in ("Library/Logs", "Library/Preferences", "Temporary", "Users", "out"):
            os.makedirs(os.path.join(self.root, path))
        self.out = os.path.join(self.root, "out")
        os.chmod(self.out, 0o777)
        with open(os.path.join(self.config, "services"), "w") as f:
            f.write(services.replace("$OUT", self.out))
        os.mkdir(os.path.join(self.config, "skel"))
        for name, text in dict(files or {}, **{"skel/.profile": "# mine\n", "timezone": "Europe/Kyiv\n"}).items():
            with open(os.path.join(self.config, name), "w") as f:
                f.write(text)
        self.log = os.path.join(self.root, "calls")
        self.env = dict(suite.env, INIT_ROOT=self.root, FAKE_CONFIG=self.config, FAKE_LOG=self.log,
                        FAKE_CMDLINE=cmdline,
                        INIT_SOCKET=os.path.join(self.root, "Temporary/run/init.sock"))
        self.errors = open(os.path.join(self.root, "stderr"), "w+b")
        self.process = subprocess.Popen([suite.program("init")], env=self.env, stdin=subprocess.DEVNULL,
                                        stdout=self.errors, stderr=self.errors, start_new_session=True)

    def read(self, path):
        try:
            with open(os.path.join(self.root, path), errors="replace") as f:
                return f.read()
        except OSError:
            return ""

    def syslog(self):
        return self.read("Library/Logs/system.log")

    def wait(self, test, timeout=8):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if test():
                return True
            time.sleep(0.03)
        return False

    def service(self, *arguments):
        result = self.suite.run(["service"] + list(arguments), env=self.env)
        return result.out.decode(), result.err.decode(), result.status

    def state(self, name):
        for line in self.service("list")[0].split("\n"):
            if line.split() and line.split()[0] == name:
                return line.split()[1]
        return None

    def end(self, sig=signal.SIGTERM):
        self.process.send_signal(sig)
        try:
            self.process.wait(20)
        except subprocess.TimeoutExpired:
            self.process.kill()
            return "timeout"
        self.errors.seek(0)
        text = self.errors.read()
        return SANITIZER.search(text) and text.decode(errors="replace")[-3000:]


def scenario(suite):
    init = Init(suite)

    def check(name, good, detail=None):
        suite.check("init: " + name, good, "  %r\n%s" % (detail, init.syslog()[-3000:]))

    check("services start", init.wait(lambda: init.state("steady") == "running"))
    check("output goes to the log", init.wait(lambda: "steady: hello\n" in init.syslog() and "steady: problem\n" in init.syslog()))
    check("a service runs once", init.wait(lambda: init.read("out/once") == "ran\n"))
    check("normal end", init.wait(lambda: init.state("finished") == "stopped"), init.state("finished"))
    check("missing program", init.state("absent") == "missing")
    check("conditions", [init.state(n) for n in ("screen", "nosafe", "serial", "other")] ==
          ["stopped", "stopped", "running", "stopped"], init.service("list"))
    check("another user", init.wait(lambda: "person: user\n" in init.syslog()))
    check("groups, home and priority", "person: 100 0\n" in init.syslog() or "person: 100 0 20\n" in init.syslog())
    check("priority", init.wait(lambda: "person: 3\n" in init.syslog()))
    check("waits for a path", init.state("waiting") == "waiting", init.state("waiting"))
    with open(os.path.join(init.out, "ready"), "w"):
        pass
    check("goes on when the path appears", init.wait(lambda: init.state("waiting") == "running"))
    calls = init.read("calls")
    check("mistakes in the file are reported", "line 15:" in calls and "line 16: restart must be" in calls and
          "line 17: this name" in calls, calls)
    check("crash loop with growing pauses", init.wait(lambda: init.state("crash") == "failed", 25), init.state("crash"))
    check("number of starts", init.read("out/crash").count("x") == 6, init.read("out/crash"))

    out, err, status = init.service("stop", "steady")
    check("stop", status == 0 and init.state("steady") == "stopped", (out, err))
    out, err, status = init.service("start", "steady")
    check("start", status == 0 and init.wait(lambda: init.state("steady") == "running"), (out, err))
    before = init.service("status", "steady")[0].split()[2]
    out, err, status = init.service("restart", "steady")
    after = init.service("status", "steady")[0].split()[2]
    check("restart", status == 0 and before != after, (out, err, before, after))
    pid = int(after)
    os.kill(pid, signal.SIGKILL)
    check("a killed service comes back", init.wait(
        lambda: init.state("steady") == "running" and int(init.service("status", "steady")[0].split()[2]) != pid))
    check("unknown service", init.service("stop", "nonsense")[2] == 1)
    check("cannot start a missing program", init.service("start", "absent")[2] == 1)
    check("start by hand ignores the conditions", init.service("start", "other")[2] == 0 and
          init.wait(lambda: init.state("other") == "running"))
    with open(os.path.join(init.config, "services"), "w") as f:
        f.write("steady always root - /bin/sh -c \"PATH=/usr/bin:/bin; exec sleep 1000\"\nnew always root - /bin/sleep 1000\n"
                "stubborn always root - /bin/sh -c \"PATH=/usr/bin:/bin; trap '' TERM; while :; do sleep 1; done\"\n")
    check("reload", init.service("reload")[2] == 0 and init.wait(
        lambda: init.state("new") == "running" and init.state("serial") is None), init.service("list"))
    check("reload keeps what runs", init.state("steady") == "running")

    home = os.path.join(init.root, "Users/user")
    check("home directory", os.path.isdir(home + "/Documents") and os.path.exists(home + "/.profile") and
          os.stat(home).st_mode & 0o777 == 0o700 and
          (os.geteuid() or os.stat(home + "/.profile").st_uid == 1000), os.path.exists(home) and os.listdir(home))
    check("time zone", init.read("Library/Preferences/timezone") == "Europe/Kyiv\n")

    # The protocol: garbage and slow clients must not disturb init.
    clients = []
    for text in (b"", b"\xff\0\n", b"list", b"start", b"x" * 1000, b"status", b"start " + b"y" * 300) * 3:
        s = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        s.connect(init.env["INIT_SOCKET"])
        s.send(text)
        clients.append(s)
    check("survives bad clients", init.state("steady") == "running")
    for s in clients:
        s.close()

    start = time.monotonic()
    problem = init.end()
    check("ends cleanly", not problem and init.process.returncode == 0, problem or init.process.returncode)
    check("kills what ignores SIGTERM", 4 < time.monotonic() - start < 12, time.monotonic() - start)
    calls = init.read("calls")
    check("read-only and off", "\nreboot 2\n" in calls and "\nmount none /" in calls, calls)


def power(suite):
    for text, sig, number in (("reboot", signal.SIGINT, 1), ("halt", signal.SIGUSR2, 3)):
        init = Init(suite, "a always root - /bin/sleep 1000\n")
        init.wait(lambda: init.state("a") == "running")
        problem = init.end(sig)
        suite.check("init: " + text, not problem and "reboot %d" % number in init.read("calls"), str(problem))
    init = Init(suite, "a always root - /bin/sleep 1000\n")
    init.wait(lambda: init.state("a") == "running")
    s = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    s.connect(init.env["INIT_SOCKET"])
    s.send(b"poweroff")
    answer = s.recv(100)
    init.process.wait(10)
    suite.check("init: poweroff request", answer == b"ok" and "reboot 2" in init.read("calls"), repr(answer))


def rotation(suite):
    init = Init(suite, 'noise never root - /bin/sh -c "PATH=/usr/bin:/bin; yes 0123456789012345678901234567890123456789 | head -n 16000"\n')
    done = init.wait(lambda: "noise finished" in init.syslog(), 15)
    sizes = [os.path.getsize(os.path.join(init.root, "Library/Logs", n))
             for n in sorted(os.listdir(os.path.join(init.root, "Library/Logs")))]
    suite.check("init: log rotation", done and len(sizes) == 4 and max(sizes) <= 256 << 10, repr(sizes))
    init.end()


def run(suite):
    if suite.wanted("init"):
        scenario(suite)
        power(suite)
        rotation(suite)
