"""Processes, signals, memory and the system call interface, tested from user
mode: the programs tests/user/kernel_*.c run as init on a RAM root.

They are built here, without the C library (see tests/user/kernel_test.h), so
the kernel can be tested before any userspace exists."""
import os
import re
import subprocess
import sys

KIND = "boot"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# name -> (source, position independent)
PROGRAMS = {
    "suite": ("kernel_suite.c", False),
    "helper": ("kernel_helper.c", False),
    "helper-pie": ("kernel_helper.c", True),
    "fuzz": ("kernel_fuzz.c", False),
}
# (path in the image, program, mode)
FILES = [
    ("/suite", "suite", 0o755), ("/helper", "helper", 0o755),
    ("/helper-pie", "helper-pie", 0o755), ("/fuzz", "fuzz", 0o755),
    ("/init-exits", "helper", 0o755), ("/init-crashes", "helper", 0o755),
    ("/not-executable", "helper", 0o644), ("/root-only", "helper", 0o700),
]


def run(args):
    result = subprocess.run(args, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode:
        raise RuntimeError("%s failed:\n%s" % (" ".join(args), result.stdout.decode(errors="replace")))


def build(context):
    """Compile the test programs and pack them into an init ramdisk."""
    out = os.path.join(context.build, "ktest-user")
    os.makedirs(out, exist_ok=True)
    x64 = context.arch == "x86_64"
    resource = subprocess.check_output(["clang", "-print-resource-dir"]).decode().strip()
    cflags = ["--target=" + ("x86_64-none-elf" if x64 else "i686-none-elf"), "-std=gnu11", "-O1",
              "-g", "-ffreestanding", "-fno-builtin", "-nostdinc", "-isystem",
              os.path.join(resource, "include"), "-Iinclude", "-Wall", "-Wextra", "-Werror",
              "-fno-stack-protector", "-fno-omit-frame-pointer",
              "-fno-asynchronous-unwind-tables", "-DKT_STANDALONE"]
    if not x64:
        cflags += ["-march=i686", "-msse2", "-mfpmath=sse"]
    ldflags = ["-m", "elf_x86_64" if x64 else "elf_i386", "-nostdlib", "-e", "_start",
               "-z", "max-page-size=4096", "-z", "noexecstack", "--build-id=none"]
    header = os.path.join(ROOT, "tests", "user", "kernel_test.h")
    for name, (source, pie) in PROGRAMS.items():
        source = os.path.join("tests", "user", source)
        program = os.path.join(out, name)
        newest = max(os.path.getmtime(os.path.join(ROOT, source)), os.path.getmtime(header),
                     os.path.getmtime(__file__))
        if os.path.exists(program) and os.path.getmtime(program) > newest:
            continue
        obj = program + ".o"
        if pie:
            run(["clang"] + cflags + ["-fpie", "-fvisibility=hidden", "-DKT_PIE", "-c", source, "-o", obj])
            run(["ld.lld"] + ldflags + ["-pie", "--no-dynamic-linker", "-o", program, obj])
        else:
            run(["clang"] + cflags + ["-fno-pic", "-fno-pie", "-c", source, "-o", obj])
            run(["ld.lld"] + ldflags + ["-static", "--image-base=0x400000", "-z", "separate-code",
                                        "-o", program, obj])
    manifest = os.path.join(out, "manifest")
    with open(manifest, "w", encoding="utf-8", newline="\n") as lines:
        lines.write("dir\t/dev\t755\t0\t0\n")
        lines.write("dir\t/t\t1777\t0\t0\n")
        for path, name, mode in FILES:
            lines.write("file\t%s\t%o\t0\t0\t%s\n" % (path, mode, os.path.join(out, name)))
    initrd = os.path.join(out, "initrd.tar")
    run([sys.executable, os.path.join("tools", "mkinitrd.py"), "--manifest", manifest,
         "--output", initrd])
    return initrd


def boot(context, name, init, extra=""):
    # "max": the default 32-bit CPU model has no NX bit, and without it no
    # kernel can keep data from being executed.  It also brings SMEP and SMAP.
    return context.vm(name, initrd=build(context), memory=256, extra=["-cpu", "max"],
                      cmdline="init=%s panic=exit %s" % (init, extra))


def run_suite(context, name, select, timeout):
    """Boot with the suite as init; every test it runs must pass and the
    machine must switch itself off afterwards (reboot(2))."""
    with boot(context, name, "/suite", "utest=" + select) as vm:
        done = vm.wait_serial(r"\[UTEST\] DONE passed=(\d+) failed=(\d+)", timeout)
        failed = [line for line in vm.serial.splitlines()
                  if "[UTEST] FAIL" in line or "[UTEST] CHECK" in line]
        assert not failed and int(done.group(2)) == 0, "\n".join(failed)
        assert int(done.group(1)) > 0, "no test ran"
        assert vm.wait_exit(30) == 0, "the machine did not power off"
        return vm.serial


def test_processes(context):
    serial = run_suite(context, "process", "proc_", 240)
    # A crashing program leaves one line with name, pid, signal, address and ip.
    crash = re.search(r"suite\[\d+\]: SIGSEGV \(nothing mapped\) at address 0*8, ip 0*4[0-9a-f]+",
                      serial)
    assert crash, "no crash report for the NULL pointer test"


def test_signals(context):
    run_suite(context, "signal", "sig_", 180)


def test_memory_and_threads(context):
    run_suite(context, "memory", "mem_", 180)


def test_fuzzers(context):
    run_suite(context, "fuzz", "fuzz_", 300)


def test_init_exit_is_a_panic(context):
    with boot(context, "init-exit", "/init-exits") as vm:
        vm.wait_serial(r"PANIC: init \(pid 1, init-exits\) exited with status 3", 60,
                       allow_panic=True)
        assert vm.wait_exit(30) == 7        # panic=exit


def test_init_crash_is_a_panic(context):
    with boot(context, "init-crash", "/init-crashes") as vm:
        vm.wait_serial(r"init-crashes\[1\]: SIGSEGV \(nothing mapped\) at address 0*8, ip 0*4[0-9a-f]+", 60,
                       allow_panic=True)
        vm.wait_serial(r"PANIC: init \(pid 1, init-crashes\) was killed by signal 11 \(SIGSEGV\)",
                       30, allow_panic=True)
        assert vm.wait_exit(30) == 7


def test_missing_init_is_a_panic(context):
    with boot(context, "init-missing", "/no-such-program") as vm:
        vm.wait_serial(r"PANIC: cannot start /no-such-program \(error -2\)", 60, allow_panic=True)
