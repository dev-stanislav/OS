"""Everyday work at the shell: commands, pipes, jobs, signals and users on the
real kernel.  The details of each command are tested natively in
tests/host/shell; this checks that the whole system plays together."""
import os
import re
import time

KIND = "boot"
PROMPT = r"[#$] $"

# (command, pattern the complete output must match)
FILES = [
    ("mkdir -p t/a/b && echo one > t/a/x && echo two >> t/a/x && cat t/a/x", r"one\ntwo"),
    ("cp -r t/a t/c && cmp t/a/x t/c/x && ls -1 t/c", r"b\nx"),
    ("mv t/c t/d && ls -1 t", r"a\nd"),
    ("ln t/a/x t/hard && echo three >> t/hard && wc -l < t/a/x", r"\s*3"),
    ("ln -s a/x t/soft && readlink t/soft && head -n 1 t/soft", r"a/x\none"),
    ("rm t/a/x && cat t/soft", r"cat: .*t/soft.*[Nn]o such file.*"),
    ("find t -type d | sort", r"t\nt/a\nt/a/b\nt/d\nt/d/b"),
    ("rmdir t/a", r"rmdir: .*(not empty|Not empty).*"),
    ("touch t/old && chmod 640 t/old && ls -l t/old", r"-rw-r-----\s+1 root .*t/old"),
    ("cd t/a && pwd; cd ../..", r"/Users/root/t/a"),
    ("echo привіт > 't/назва з пробілами' && cat t/наз*", r"привіт"),
    ("printf 'b 2\\na 1\\nc 3\\n' | sort | cut -d' ' -f2 | tr '\\n' ,", r"1,2,3,"),
    ("rm -r t && ls t", r"ls: .*t.*[Nn]o such file.*"),
]

PROGRAMS = [
    ("seq 1 100000 | wc -l", r"\s*100000"),
    ("seq 1 5000 | sort -rn | head -n 2", r"5000\n4999"),
    ("yes | head -n 3", r"y\ny\ny"),
    ("head -c 3000000 /dev/zero | wc -c", r"\s*3000000"),
    ("head -c 100000 /dev/urandom > r && sha256sum < r > s1 && cat r | sha256sum > s2 && cmp s1 s2 && echo same; rm r s1 s2",
     r"same"),
    ("sh -c 'exit 7'; echo $?", r"7"),
    ("sh -c 'kill -TERM $$'; echo $?", r"(Terminated\n)?143"),
    ("(sleep 0.3; echo late) & echo early; wait", r"(\[\d+\] \d+\n)?early\nlate(\n\[\d+\].*)?"),
    ("sleep 100 & kill $!; wait $!; echo $?", r"(?s)(.*\n)?143"),
    ("x=$(echo a; echo b); echo \"$x\" | grep -c .", r"2"),
    # The end mark needs a line of its own, so the list goes on after it.
    ("(cat <<END\nfirst\nsecond\nEND\n) | tr a-z A-Z", r"FIRST\nSECOND"),
    ("trap 'echo caught' USR1; kill -USR1 $$; trap - USR1", r"caught"),
    ("for i in 1 2 3; do echo $((i * i)); done | tail -n 1", r"9"),
    ("nosuchcommand; echo $?", r".*nosuchcommand.*not found.*\n127"),
    ("/System/Config/passwd; echo $?", r".*[Pp]ermission denied.*\n126"),
    ("seq 1 200 | while read n; do true; done; echo fine", r"fine"),
    ("i=0; while [ $i -lt 60 ]; do /System/Commands/true & i=$((i+1)); done > /dev/null; wait; echo reaped", r"(?s).*reaped"),
]

SYSTEM = [
    ("uname -s", r"MiniOS"),
    ("whoami; id -u", r"root\n0"),
    ("hostname", r"\w+"),
    ("date +%Y", r"20\d\d"),
    ("uptime", r".*\d.*"),
    ("ps -e", r"(?s).*\b1\b.*init.*sh.*"),
    ("ps", r"(?s).*\bsh\b.*\bps\b.*"),
    ("df /", r"(?s).*/.*"),
    ("mount", r"(?s).* /dev .*"),
    ("dmesg | grep -c .", r"\d+"),
    ("free", r"(?si).*mem.*\d+.*"),
    ("lspci | grep -ci ethernet", r"[1-9]"),
    ("test -c /dev/null && test -d /System && echo yes", r"yes"),
    ("cat /dev/null | wc -c", r"\s*0"),
]


def shell(vm, timeout=60):
    vm.wait_serial(PROMPT, timeout)
    vm.run("PS1='# '; cd")
    return vm


def system(context, name, **options):
    options.setdefault("cmdline", "console=ttyS0")
    return context.vm(name, initrd=context.initrd, memory=512, **options)


def answer(vm, command, password, times):
    """Run a command that asks for a password; returns where its output begins."""
    begin = start = len(vm.serial)
    vm.send_serial(command + "\n")
    for _ in range(times):
        vm.wait_serial(r"(?i)(password|repeat)[^\n]*: ?$", 20, start)
        start = len(vm.serial)
        vm.send_serial(password + "\n")
    vm.wait_serial(PROMPT, 30, start)
    return begin


def check(vm, table):
    problems = []
    for command, pattern in table:
        output = vm.run(command, 60)
        if not re.fullmatch(pattern, output):
            problems.append("%s\n   expected %s\n   got      %r" % (command, pattern, output[:500]))
    assert not problems, "%d of %d commands:\n%s" % (len(problems), len(table), "\n".join(problems))


def test_files(context):
    with system(context, "shell-files") as vm:
        check(shell(vm), FILES)


def test_programs(context):
    with system(context, "shell-programs") as vm:
        check(shell(vm), PROGRAMS)


def test_system(context):
    with system(context, "shell-system") as vm:
        check(shell(vm), SYSTEM)


def test_terminal_signals(context):
    """Ctrl+C and Ctrl+Z reach the program in the foreground, not the shell."""
    with system(context, "shell-signals") as vm:
        shell(vm)
        start = len(vm.serial)
        vm.send_serial("sleep 1000\n")
        time.sleep(1)
        vm.send_serial("\x03")
        vm.wait_serial(r"\^C\n?# $", 10, start)
        assert vm.run("echo $?") in ("130", "0")
        start = len(vm.serial)
        vm.send_serial("sleep 1000\n")
        time.sleep(1)
        vm.send_serial("\x1a")
        vm.wait_serial(r"(?i)stopped", 10, start)
        assert re.search(r"(?i)stopped\s+sleep 1000", vm.run("jobs"))
        vm.run("bg > /dev/null")
        assert re.search(r"(?i)running\s+sleep 1000", vm.run("jobs"))
        vm.run("kill %1; wait")
        assert "sleep" not in vm.run("jobs")
        # A program that ignores the end of its input still ends with the line.
        assert vm.run("cat < /dev/null; echo $?") == "0"


def test_users(context):
    """Rights of ordinary users, and accounts made and removed."""
    with system(context, "shell-users") as vm:
        shell(vm)
        assert vm.run("su user -c 'id -un; id -gn'") == "user\nusers"
        for command in ("cat /System/Config/shadow", "ls /Users/root", "echo x > /System/x",
                        "kill -9 1", "rm -f /System/Commands/sh", "mount none /Volumes -t tmpfs",
                        "chown user /System/Config/passwd", "date -s '2001-01-01'"):
            output = vm.run("su user -c '%s'" % command.replace("'", "'\\''"))
            assert re.search(r"(?i)permission denied|not permitted|only root|must be root", output), \
                "%s: %r" % (command, output)
        # A set-uid program: an ordinary user changes to another account.
        start = answer(vm, "su user -c 'su user -c whoami'", "user", 1)
        assert "\nuser\n" in vm.serial[start:], vm.serial[start:]
        assert vm.run("su user -c 'cd; echo mine > note; cat note; ls -l note'").startswith("mine\n-rw-")
        vm.run("useradd -c 'Alice Example' alice", check=True)
        start = answer(vm, "passwd alice", "correct horse 7", 2)
        assert "correct horse" not in vm.serial[start:], "the password was echoed"
        assert vm.run("su alice -c 'cat /Users/user/note' 2>&1; echo $?") != "mine\n0"
        assert vm.run("su - alice -c 'pwd'") == "/Users/alice"
        vm.run("userdel -r alice", check=True)
        assert vm.run("ls /Users | grep -c alice") == "0"
        assert "correct" not in vm.run("cat /System/Config/passwd /System/Config/shadow | grep -c alice; true")


def test_text_login(context):
    """The text console: name and password from the keyboard."""
    with system(context, "shell-login", cmdline="text console=ttyS0") as vm:
        shell(vm)
        time.sleep(2)
        vm.type_text("user\n")
        time.sleep(1)
        vm.type_text("wrong\n")
        time.sleep(5)
        assert vm.run("ps -u user | grep -c sh") == "0", "wrong password accepted"
        vm.type_text("user\n")
        time.sleep(1)
        vm.type_text("user\n")
        time.sleep(5)
        vm.type_text("id -un > /Users/Shared/who\n")
        time.sleep(2)
        assert vm.run("cat /Users/Shared/who") == "user"
        vm.screenshot("tests/out/text-login-%s.png" % context.arch)


def test_services(context):
    """init keeps services running, obeys administrators only and writes a log."""
    with system(context, "shell-services", cmdline="text console=ttyS0") as vm:
        shell(vm)
        assert re.search(r"(?m)^networkd +running", vm.run("service")), vm.run("service")
        first = vm.run("pidof networkd", check=True)
        vm.run("kill -9 " + first)
        time.sleep(3)
        second = vm.run("pidof networkd", check=True)
        assert second != first, "networkd was not started again"
        vm.run("service stop networkd", check=True)
        assert vm.run("pidof networkd; echo $?") == "1"
        vm.run("service start networkd", check=True)
        assert vm.run("pidof networkd", check=True) not in (first, second)
        vm.run("su user -c 'service stop networkd'")
        assert vm.status != 0, "an ordinary user stopped a service"
        vm.run("service stop nosuchservice")
        assert vm.status != 0
        log = vm.run("cat /Library/Logs/system.log", check=True)
        assert re.search(r"init.*system start", log) and re.search(r"networkd started, process %s\b" % second, log), log
        # Orphans are adopted and reaped by init.
        vm.run("(sleep 1 &) ; sleep 2")
        assert vm.run("ps -e | grep -c '<ended>'") == "0"


def test_start_options(context):
    """Safe mode and recovery start less, single user mode nothing at all."""
    with system(context, "shell-safe", cmdline="safe text console=ttyS0") as vm:
        shell(vm)
        assert vm.run("pidof networkd; echo $?") == "1"
        assert vm.run("mount | grep -c ' /Temporary '") == "1"
    with system(context, "shell-recovery", cmdline="recovery console=ttyS0") as vm:
        shell(vm)
        assert vm.run("pidof networkd; pidof windowserver; echo $?") == "1"
        assert vm.run("whoami") == "root"


def test_power(context):
    """Programs get a chance to end before the machine goes off."""
    with system(context, "shell-poweroff", cmdline="text console=ttyS0") as vm:
        shell(vm)
        start = len(vm.serial)
        vm.send_serial("sh -c 'trap \"echo saved the work; exit\" TERM; while :; do sleep 0.1; done' &\n")
        time.sleep(1)
        vm.send_serial("poweroff\n")
        vm.wait_serial(r"(?m)saved the work$", 30, start)
        vm.wait_exit(60)
    with system(context, "shell-reboot", cmdline="text console=ttyS0") as vm:
        shell(vm)
        vm.send_serial("su user -c reboot\n")          # the first user is an administrator
        vm.wait_exit(60)                                # QEMU runs with -no-reboot


def test_disk_settings(context):
    """Host name, accounts and passwords are still there after a restart."""
    disk = context.copy_disk("shell-settings")
    options = dict(disks=[disk], snapshot=False, cmdline="text root=auto console=ttyS0", memory=512)
    try:
        with context.vm("shell-settings-1", **options) as vm:
            shell(vm)
            vm.run("hostname kitchen && useradd -G wheel bob", check=True)
            answer(vm, "passwd bob", "pass word", 2)
            vm.send_serial("poweroff\n")
            vm.wait_exit(60)
        with context.vm("shell-settings-2", **options) as vm:
            shell(vm)
            assert vm.run("hostname") == "kitchen"
            assert vm.run("id -Gn bob") == "users wheel"
            start = answer(vm, "su user -c 'su bob -c whoami'", "pass word", 1)
            assert "\nbob\n" in vm.serial[start:], vm.serial[start:]
            vm.send_serial("poweroff\n")
            vm.wait_exit(60)
    finally:
        os.remove(disk)
