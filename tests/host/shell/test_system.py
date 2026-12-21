"""Programs that ask the kernel (fake.c answers), and those for accounts."""
import io
import os
import re
import shutil
import socket
import subprocess
import sys
import tarfile

from common import Terminal

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../.."))
# Their arguments are data, "--help" included, as POSIX wants it.
NO_HELP = {"echo", "true", "false", "test"}

# (command, expected pattern)
SHOWS = [
    ("ps -e", r"^    7 SNsl +0:01 netd$"),
    ("ps -ef", r"^user +12 +1 \S+ +1:01 sh$"),
    ("ps aux", r"^\S+ +12 +0\.1 +0\.1 +2048 +700 Rs"),
    ("ps -el", r"^S +0 +7 +1 +7 +7 +5 "),
    ("ps -u user", r"CMD\n +12 .* sh\n$"),
    ("ps -p 1,7", r"CMD\n +1 .* init\n +7 .* netd\n$"),
    ("top -b -n 1", r"3 processes, 1 running(.|\n)*132M of 512M used, 80M cache(.|\n)* 12 user +0 R +0\.1(.|\n)* 7 root"),
    ("pidof init", r"^1\n$"),
    ("pidof -s sh init", r"^12\n$"),
    ("free", r"^Mem: +524288 +135168 +307200 +30720 +81920 +389120$"),
    ("free -h", r"^Mem: +512M +132M +300M +30M +80M +380M$"),
    ("free -v", r"^page tables +1024$"),
    ("df", r"^/dev/hda1 +400000 +300000 +100000 +75% /\nnone +4096 +96 +4000 +3% /Temporary\n$"),
    ("df -hT", r"^/dev/hda1 +mnfs +391M +293M +98M +75% /$"),
    ("df -i", r"^/dev/hda1 +1000 +600 +400 +60% /$"),
    ("df -a /dev/null", r"\nnone +0 +0 +0 +- /dev\n$"),
    ("mount", r"^none on /Temporary type tmpfs \(rw,nosuid,nodev\)$"),
    ("dmesg -n 1", r"^\[ +1\.500000\] net: e1000 ready\n$"),
    ("dmesg", r"^\[ +0\.000000\] MiniOS"),
    ("lspci", r"^00:03\.0 Ethernet controller: 8086:100e \(rev 03\)$"),
    ("lspci -k", r"Intel 440FX \[8086:1237\]\n +driver none\n(.|\n)*driver e1000, interrupt 11\n$"),
    ("lspci -n", r"^00:00\.0 0600: 8086:1237$"),
    ("lsblk", r"^hda +512M disk +rw +QEMU HARDDISK\n`-hda1 +64M part +rw +83  /\ncd0 +0 rem +ro\n$"),
    ("ip addr", r"^2: eth0: <UP,CABLE> mtu 1500 driver e1000\n    ether 52:54:00:12:34:56\n    inet 10\.0\.2\.15/24 dhcp\n"),
    ("ip a show eth0", r"^2: eth0"),
    ("ip -s link", r"received 10 packets, 1000 bytes"),
    ("ip route", r"^default via 10\.0\.2\.2 dev eth0\n10\.0\.2\.0/24 dev eth0 src 10\.0\.2\.15$"),
    ("netstat", r"address.*State *\ntcp +0 +5 10\.0\.2\.15:40000 +1\.1\.1\.1:80 +ESTABLISHED\n$"),
    ("netstat -lp", r"^tcp +0 +0 \*:22 +\*:\* +LISTEN +7/netd\nudp +0 +0 \*:68 +\*:\* +7/netd\n$"),
    ("uptime", r"^\d\d:\d\d:\d\d up 1 day, 2:03, 5 threads"),
    ("about", r"^MiniOS 0\.2\.0 \(abc1234"),
    ("minifetch", r"Processor Test CPU 1000\n(.|\n)*132M of 512M used\n(.|\n)*eth0 10\.0\.2\.15\n"),
    ("cal 2 2024", r"^ *February 2024 *$"),
    ("kill -l", r"^ 9 KILL$"),
]


def programs():
    names = set()
    for name in os.listdir(os.path.join(ROOT, "userspace/bin")):
        names.add(name[:-2] if name.endswith(".c") else name)
    return names


def table():
    with open(os.path.join(ROOT, "userspace/bin/sh/help.c"), encoding="utf-8") as f:
        return re.findall(r'^    \{"\w+", "(\w+)", "[^"]+"\},', f.read(), re.M)


def test_help(suite):
    listed = table()
    # Named elsewhere: the shell itself, its builtins, and three oddities.
    known = set(listed) | {"sh", "echo", "printf", "test", "true", "false", "kill"}
    ours = programs()
    suite.check("system help table: existing programs", set(listed) <= ours, str(set(listed) - ours))
    own = {n for n in ours if os.path.exists(suite.program(n))}
    suite.check("system help table: complete", own <= known, str(own - known))
    suite.check("system help table: no repetition", len(listed) == len(set(listed)))
    for name in sorted(own - NO_HELP):
        r = suite.run([name, "--help"])
        suite.expect("system %s --help" % name, r, re.compile(r"\AUsage: " + re.escape(name) + r"\b"), err=r"\A\Z")
        if name not in ("printf", "kill", "sh", "yes", "printenv"):
            r = suite.run([name, "--no-such-option"])
            suite.check("system %s with a wrong option" % name, r.status not in (0, 999) and r.err and not r.out,
                        "%s %r %r" % (r.status, r.out, r.err))
    shown = suite.run(["sh", "-c", "PATH=%s; help" % suite.bin])
    suite.expect("system help", shown, re.compile(r"^  ls +list files$", re.M))
    suite.check("system help hides what is missing", b" minipkg " not in shown.out)


def test_shows(suite):
    for command, pattern in SHOWS:
        suite.expect("system " + command, suite.run(command.split()), re.compile(pattern, re.M))
    suite.expect("system ps -p without result", suite.run(["ps", "-p", "99"]), status=1)
    suite.expect("system pidof without result", suite.run(["pidof", "nothing"]), "", 1)
    suite.expect("system killall without result", suite.run(["killall", "nothing"]), "", 1, "no such process")
    suite.expect("system ip with a wrong name", suite.run(["ip", "addr", "eth9"]), "", 1, "no interface")
    dump = bytes(range(20)) + b"0" * 32 + b"end"
    suite.expect("system hexdump -C", suite.run(["hexdump", "-C"], data=dump),
                 "00000000  00 01 02 03 04 05 06 07  08 09 0a 0b 0c 0d 0e 0f  |................|\n"
                 "00000010  10 11 12 13 30 30 30 30  30 30 30 30 30 30 30 30  |....000000000000|\n"
                 "00000020  30 30 30 30 30 30 30 30  30 30 30 30 30 30 30 30  |0000000000000000|\n"
                 "00000030  30 30 30 30 65 6e 64                              |0000end|\n00000037\n")
    suite.expect("system hexdump -C -s -n", suite.run(["hexdump", "-C", "-s", "50", "-n", "2"], data=dump),
                 re.compile(r"^00000032  30 30 .*\|00\|\n00000034\n$"))
    suite.expect("system cal: weeks start on Monday", suite.run(["cal", "10", "2023"]), re.compile(r"October 2023 *\nMo .*Su *\n +1 *\n +2 +3 "))


def test_calls(suite):
    """Programs that change the system: fake.c writes down what they ask for."""
    d = suite.directory()
    log = os.path.join(d, "log")
    env = {"FAKE_LOG": log}
    os.mkdir(os.path.join(d, "point"))
    with open(os.path.join(suite.config, "fstab"), "w", encoding="ascii") as f:
        f.write("# comment\n/dev/hda1 / mnfs rw 0 0\n/dev/hdb1 %s fat32 ro,nosuid,umask=22 0 0\n"
                "/dev/hdc1 /never tmpfs noauto\n" % d)

    def call(name, argv, expected, status=0):
        open(log, "w").close()
        r = suite.run(argv, env=env)
        with open(log, encoding="utf-8") as f:
            text = f.read()
        suite.check("system " + name, r.status == status and text == expected, "%s %r %r" % (r.status, text, r.err))

    call("mount", ["mount", "-t", "fat32", "-o", "ro,nosuid,name=x", "/dev/hdb1", d + "/point"],
         "mount /dev/hdb1 %s/point fat32 3 name=x\n" % d)
    call("mount without a type", ["mount", "/dev/hdb1", d], "mount /dev/hdb1 %s  0 \n" % d)
    call("mount remount", ["mount", "-o", "remount,ro", "/"], "mount /dev/hda1 / mnfs 33 \n")
    call("mount remount of no mount point", ["mount", "-o", "remount,ro", d], "", 1)
    call("mount from fstab", ["mount", d], "mount /dev/hdb1 %s fat32 3 umask=22\n" % d)
    call("mount -a", ["mount", "-a"], "mount /dev/hdb1 %s fat32 3 umask=22\n" % d)
    call("mount of something unknown", ["mount", "/nowhere"], "", 1)
    call("umount", ["umount", "/dev/hda1"], "umount / 0\n")
    call("umount of something else", ["umount", d], "", 1)


def test_processes(suite):
    p = subprocess.Popen(["/bin/sleep", "60"])
    suite.expect("system kill", suite.run(["kill", "-s", "INT", str(p.pid)]), "")
    suite.check("system kill: the signal", p.wait(5) == -2)
    p = subprocess.Popen(["/bin/sleep", "60"])
    suite.expect("system kill -9", suite.run(["kill", "-9", str(p.pid)]), "")
    suite.check("system kill -9: the signal", p.wait(5) == -9)
    p = subprocess.Popen(["/bin/sleep", "60"], start_new_session=True)
    suite.expect("system kill of a group", suite.run(["kill", "-TERM", "-%d" % p.pid]), "")
    suite.check("system kill of a group: the signal", p.wait(5) == -15)
    suite.expect("system kill x", suite.run(["kill", "x"]), "", 1, "not a process number")
    suite.expect("system kill -NOPE", suite.run(["kill", "-NOPE", str(os.getpid())]), "", 1, "unknown signal")


def test_accounts(suite):
    config = suite.accounts()
    homes = suite.directory()
    env = {"FAKE_CONFIG": config}

    def text(name):
        with open(os.path.join(config, name), encoding="utf-8") as f:
            return f.read()

    def run(name, argv, status=0, err=None, data=""):
        return suite.expect("system " + name, suite.run(argv, env=env, data=data), status=status, err=err)

    run("useradd", ["useradd", "-c", "Ann Example", "-G", "wheel,audio", "-d", homes + "/ann", "-s", "/bin/sh", "ann"])
    suite.check("system useradd: entry", "\nann:x:1001:100:Ann Example:%s/ann:/bin/sh\n" % homes
                in text("passwd"), text("passwd"))
    suite.check("system useradd: groups", "wheel:x:0:root,user,ann\n" in text("group") and
                "audio:x:20:user,ann\n" in text("group"), text("group"))
    suite.check("system useradd: locked", re.search(r"^ann:!:\d*:", text("shadow"), re.M), text("shadow"))
    suite.check("system useradd: home", os.path.isdir(homes + "/ann") and
                os.stat(homes + "/ann").st_uid == (1001 if not os.geteuid() else os.geteuid()))
    mode = os.stat(os.path.join(config, "shadow")).st_mode & 0o777
    suite.check("system useradd: shadow stays private", mode == 0o600, oct(mode))
    for name in ("ann", "Bad:Name", "-x", "a/b", ""):
        run("useradd %r is refused" % name, ["useradd", "-M", "--", name], 1)
    run("useradd with a used number", ["useradd", "-M", "-u", "1000", "bob"], 1)
    run("useradd with an unknown group", ["useradd", "-M", "-g", "nogroup", "bob"], 1)
    run("passwd as root", ["passwd", "ann"], data="secret-12\nsecret-12\n")
    stored = re.search(r"^ann:(\$pbkdf2-sha256\$\d+\$[^:]+):", text("shadow"), re.M)
    suite.check("system passwd: hash", stored and "secret" not in text("shadow"), text("shadow"))
    run("passwd with a typing error", ["passwd", "ann"], 1, data="secret-12\nsecret-13\n")
    run("passwd -l", ["passwd", "-l", "ann"])
    suite.check("system passwd -l: entry", "\nann:!$pbkdf2" in text("shadow"))
    run("passwd -u", ["passwd", "-u", "ann"])
    suite.check("system passwd -u: entry", "\nann:$pbkdf2" in text("shadow"))
    run("groupadd", ["groupadd", "staff"])
    suite.check("system groupadd: entry", re.search(r"^staff:x:1\d\d\d?:$", text("group"), re.M), text("group"))
    run("groupadd twice", ["groupadd", "staff"], 1)
    run("usermod", ["usermod", "-c", "Ann B", "-a", "-G", "staff", "ann"])
    suite.check("system usermod: entry", ":Ann B:" in text("passwd") and
                re.search(r"^staff:x:\d+:ann$", text("group"), re.M), text("group"))
    suite.expect("system id of a user", suite.run(["id", "ann"], env=env),
                 re.compile(r"^uid=1001\(ann\) gid=100\(users\) groups=100\(users\),0\(wheel\),20\(audio\),\d+\(staff\)$"))
    suite.expect("system groups", suite.run(["groups", "ann"], env=env), "ann : users wheel audio staff\n")
    run("userdel", ["userdel", "-r", "ann"])
    suite.check("system userdel: nothing left", not any("ann" in text(n) for n in ("passwd", "group", "shadow")) and
                not os.path.exists(homes + "/ann"))
    run("userdel of root is refused", ["userdel", "root"], 1)
    run("userdel of nobody", ["userdel", "ann"], 1)


def test_login(suite):
    if os.geteuid():
        suite.skipped += 1
        return
    config = suite.accounts()
    home = suite.directory()
    with open(os.path.join(config, "passwd"), "w", encoding="ascii") as f:
        f.write("root:x:0:0:Administrator:/:/bin/sh\nuser:x:1000:100:MiniOS User:%s:/bin/sh\n" % home)
    with open(os.path.join(config, "motd"), "w", encoding="ascii") as f:
        f.write("Hello there\n")
    os.chmod(suite.root, 0o755)
    for d in (config, home):
        os.chmod(d, 0o755)
    # The set-uid copies start other programs, so the search path is wide open.
    env = {"FAKE_CONFIG": config, "PS1": "$ ", "ENV": ""}
    t = Terminal(suite, ["login"], env=env)
    good = t.wait("login: ")
    t.send("user\n")
    good = good and t.wait("Password: ")
    t.quiet()
    t.send("wrong\n")
    good = good and t.wait("Login incorrect", 8) and t.wait("login: ")
    t.send("user\n")
    good = good and t.wait("Password: ")
    t.quiet()
    t.send("user\n")
    good = good and t.wait("Hello there") and t.wait(r"\$ ")
    t.send("/usr/bin/id -u; pwd; echo $USER-$HOME; /usr/bin/tty\n")
    good = good and t.wait(r"\n1000\r\n" + home + "\r\nuser-" + home + "\r\n/dev/pts")
    t.send("exit\n")
    status = t.finish()
    suite.check("system login", good and status == 0, "%s %r" % (status, t.output))
    suite.check("system login: no password on the screen", b"wrong" not in t.output)

    directory = suite.directory()
    su = os.path.join(directory, "su")
    shutil.copy(suite.program("su"), su)
    os.chmod(directory, 0o755)
    os.chmod(su, 0o4755)

    def switch(name, uid, password, arguments, expected, groups=(100,)):
        def become():
            os.setgroups(groups)
            os.setgid(100)
            os.setuid(uid)
        p = subprocess.run([su] + arguments, input=password.encode(), stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           cwd="/", env=dict(suite.env, **env), preexec_fn=become, timeout=20, start_new_session=True)
        suite.check("system su " + name, (p.returncode, p.stdout.decode()) == expected,
                    "%r %r %r" % (p.returncode, p.stdout, p.stderr))
    switch("to root", 1000, "root\n", ["-c", "id -u"], (0, "0\n"))
    switch("with a wrong password", 1000, "Root\n", ["-c", "id -u"], (1, ""))
    switch("to root outside of wheel", 1234, "root\n", ["-c", "id -u"], (1, ""))
    switch("to a user", 1234, "user\n", ["-", "user", "-c", "/usr/bin/id -u; pwd"], (0, "1000\n%s\n" % home))
    switch("from root", 0, "", ["user", "-c", "id -u"], (0, "1000\n"))
    switch("to nobody known", 1000, "x\n", ["nouser"], (1, ""))


def test_shutdown(suite):
    d = suite.directory()
    path = os.path.join(d, "init.sock")
    for argv, expected in ((["poweroff"], b"poweroff"), (["reboot"], b"reboot"), (["shutdown", "-r", "now"], b"reboot"),
                           (["shutdown", "now"], b"poweroff")):
        server = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        server.bind(path)
        server.listen(1)
        server.settimeout(10)
        p = subprocess.Popen([suite.program(argv[0])] + argv[1:], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                             stderr=subprocess.PIPE, env=dict(suite.env, INIT_SOCKET=path))
        try:
            client = server.accept()[0]
            got = client.recv(1000)
            client.send(b"ok")
            client.close()
        except OSError as error:
            got = str(error).encode()
        out = p.communicate(timeout=10)
        suite.check("system " + " ".join(argv), got.strip(b"\0\n") == expected and p.returncode == 0, "%r %r" % (got, out))
        server.close()
        os.unlink(path)


def test_tar(suite):
    """Archives that try to write somewhere else."""
    d = suite.directory()
    inside = os.path.join(d, "in")
    os.mkdir(inside)
    evil = os.path.join(d, "evil.tar")

    def member(tar, name, kind=tarfile.REGTYPE, link="", data=b"", mode=0o644):
        m = tarfile.TarInfo(name)
        m.type, m.linkname, m.size, m.mode = kind, link, len(data), mode
        tar.addfile(m, io.BytesIO(data))
    with tarfile.open(evil, "w") as tar:
        member(tar, "../up", data=b"x")
        member(tar, "a/../../up", data=b"x")
        member(tar, d + "/absolute", data=b"x")
        member(tar, "link", tarfile.SYMTYPE, d)
        member(tar, "link/through", data=b"x")
        member(tar, "hard", tarfile.LNKTYPE, "link/victim")
        member(tar, "good", data=b"fine", mode=0o4755)
        member(tar, "file", tarfile.SYMTYPE, d + "/victim")
        member(tar, "file", data=b"replaced")
        member(tar, "device", tarfile.CHRTYPE)
    with open(os.path.join(d, "victim"), "w", encoding="ascii") as f:
        f.write("untouched")
    r = suite.run(["tar", "-xf", evil, "-C", inside])
    suite.expect("system tar with hostile names", r, "", 2, r"names with \.\. are not extracted")
    with open(os.path.join(d, "victim"), encoding="ascii") as f:
        suite.check("system tar: nothing outside changed", f.read() == "untouched" and
                    sorted(os.listdir(d)) == ["evil.tar", "in", "victim"], str(os.listdir(d)))
    good = os.path.join(inside, "good")
    suite.check("system tar: harmless files are there", os.path.exists(good) and not os.stat(good).st_mode & 0o7000 and
                open(os.path.join(inside, "file"), "rb").read() == b"replaced" and not os.path.exists(inside + "/hard"))
    # Long names in both formats of other programs, and in ours for them.
    long = "/".join(["directory" * 8] * 4) + "/" + "name" * 30
    for number, kind in enumerate((tarfile.PAX_FORMAT, tarfile.GNU_FORMAT)):
        path, target = os.path.join(d, "long.tar"), os.path.join(d, "long%d" % number)
        os.mkdir(target)
        with tarfile.open(path, "w", format=kind) as tar:
            member(tar, long, data=b"deep")
        suite.expect("system tar reads long names %d" % number, suite.run(["tar", "xf", path, "-C", target]), "")
        suite.check("system tar: long name %d" % number, os.path.exists(os.path.join(target, long)))
    suite.expect("system tar writes long names", suite.run(["tar", "cf", path, "-C", target, "directory" * 8]), "")
    with tarfile.open(path) as tar:
        suite.check("system tar: Python reads them", tar.extractfile(long).read() == b"deep")
    with open(path, "rb") as f:
        data = f.read()
    for name, broken in (("cut", data[:700]), ("a changed header", data[:20] + b"\xff" + data[21:]),
                         ("a huge size", data[:124] + b"77777777777\0" + data[136:])):
        with open(path, "wb") as f:
            f.write(broken)
        suite.expect("system tar with %s" % name, suite.run(["tar", "tf", path]), None, 2, "archive")


def test_network(suite):
    server = socket.socket()
    server.bind(("127.0.0.1", 0))
    server.listen(1)
    port = str(server.getsockname()[1])
    p = subprocess.Popen([suite.program("nc"), "127.0.0.1", port], stdin=subprocess.PIPE, stdout=subprocess.PIPE, env=suite.env)
    server.settimeout(10)
    client = server.accept()[0]
    p.stdin.write(b"question\n")
    p.stdin.close()
    got = b""
    while not got.endswith(b"\n"):
        got += client.recv(100)
    client.sendall(b"answer\n" * 20000)
    client.close()
    out = p.stdout.read()
    suite.check("system nc as a client", got == b"question\n" and out == b"answer\n" * 20000 and p.wait(10) == 0)
    suite.expect("system nc -z", suite.run(["nc", "-z", "127.0.0.1", port]), "port %s is open\n" % port)
    server.close()
    suite.expect("system nc to a closed port", suite.run(["nc", "-w", "3", "127.0.0.1", port]), "", 1, "refused")
    # Somebody else may take a free port before nc does: then try another one.
    for _ in range(5):
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            port = str(probe.getsockname()[1])
        p = subprocess.Popen([suite.program("nc"), "-v", "-l", "127.0.0.1", port], stdin=subprocess.DEVNULL,
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=suite.env)
        message = p.stderr.readline()
        if b"waiting at" in message:
            client = socket.create_connection(("127.0.0.1", int(port)), 10)
            client.sendall(b"to the server")
            client.close()
            break
    suite.check("system nc -l", p.communicate(timeout=10)[0] == b"to the server" and p.returncode == 0, repr(message))
    udp = socket.socket(type=socket.SOCK_DGRAM)
    udp.bind(("127.0.0.1", 0))
    udp.settimeout(10)
    suite.expect("system nc -u", suite.run(["nc", "-u", "-N", "127.0.0.1", str(udp.getsockname()[1])], data="datagram"), "")
    suite.check("system nc -u: received", udp.recv(100) == b"datagram")
    udp.close()
    suite.expect("system nslookup", suite.run(["nslookup", "localhost"]), re.compile(r"127\.0\.0\.1"))
    # In a network of its own (only a loopback device), where the kind of
    # socket that ping uses can be allowed without touching the machine.
    script = ("import fcntl, os, socket, struct, sys\n"
              "open('/proc/sys/net/ipv4/ping_group_range', 'w').write('0 0')\n"
              "up = struct.pack('16sH14x', b'lo', 1)\n"
              "fcntl.ioctl(socket.socket(socket.AF_INET, socket.SOCK_DGRAM), 0x8914, up)\n"
              "os.execv(sys.argv[1], ['ping', '-c', '2', '-i', '0.1', '127.0.0.1'])\n")
    if os.geteuid() or not shutil.which("unshare"):
        suite.skipped += 1
    else:
        r = suite.run(["unshare", "-n", sys.executable, "-c", script, suite.program("ping")], ours=False)
        suite.expect("system ping", r, re.compile(r"seq=0 time=.*\n.*seq=1 (.|\n)*2 packets sent, 2 received, 0% lost"))


def run(suite):
    if not suite.wanted("system"):
        return
    for part in (test_help, test_shows, test_calls, test_processes, test_accounts, test_login, test_shutdown, test_tar,
                 test_network):
        part(suite)
