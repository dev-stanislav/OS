"""Everyday work at the shell: commands, pipes, jobs, signals and users on the
real kernel.  The details of each command are tested natively in
tests/host/shell; this checks that the whole system plays together."""
import re
import time

KIND = "boot"
PROMPT = r"[#$] $"

# (command, pattern the complete output must match)
FILES = [
    ("mkdir -p t/a/b && echo one > t/a/x && echo two >> t/a/x && cat t/a/x", r"one\ntwo"),
    ("cp -r t/a t/c && cmp t/a/x t/c/x && ls t/c", r"b\nx"),
    ("mv t/c t/d && ls t", r"a\nd"),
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
    ("cat <<END | tr a-z A-Z\nfirst\nsecond\nEND", r"(> )*FIRST\nSECOND"),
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
    ("ps", r"(?s).*\b1\b.*init.*sh.*"),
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
                        "kill -9 1", "rm /System/Commands/sh", "mount none /Volumes -t tmpfs",
                        "chown user /System/Config/passwd", "date -s '2001-01-01'"):
            output = vm.run("su user -c '%s'" % command.replace("'", "'\\''"))
            assert re.search(r"(?i)permission denied|not permitted|only root|must be root", output), \
                "%s: %r" % (command, output)
        assert vm.run("su user -c 'cd; echo mine > note; cat note; ls -l note'").startswith("mine\n-rw-")
        vm.run("useradd -c 'Alice Example' alice", check=True)
        start = len(vm.serial)
        vm.send_serial("passwd alice\n")
        for _ in range(2):
            vm.wait_serial(r"(?i)password[^\n]*: ?$", 20, start)
            start = len(vm.serial)
            vm.send_serial("correct horse 7\n")
        vm.wait_serial(PROMPT, 30, start)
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
        assert "user" not in vm.run("ps -o user,command 2>/dev/null | grep '[ ]-sh\\|[ ]sh' | grep user"), "wrong password accepted"
        vm.type_text("user\n")
        time.sleep(1)
        vm.type_text("user\n")
        time.sleep(5)
        vm.type_text("id -un > /Users/Shared/who\n")
        time.sleep(2)
        assert vm.run("cat /Users/Shared/who") == "user"
        vm.screenshot("tests/out/text-login-%s.png" % context.arch)
