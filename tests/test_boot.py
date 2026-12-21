"""Starting, stopping and surviving: every way to boot, files that outlive a
restart, and a power failure in the middle of writing."""
import os
import subprocess
import sys
import time

from tests.harness.qemu import VMError, uefi_firmware

KIND = "boot"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROMPT = r"[#$] $"


def shell(vm, timeout=60):
    """Wait for the root shell that init starts with console=ttyS0."""
    vm.wait_serial(PROMPT, timeout)
    vm.run("PS1='# '")
    return vm


def tool(*arguments):
    result = subprocess.run([sys.executable] + list(arguments), cwd=ROOT,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    output = result.stdout.decode(errors="replace")
    assert result.returncode == 0, "%s failed:\n%s" % (arguments[0], output)
    return output


def power_off(vm):
    vm.send_serial("poweroff\n")
    vm.wait_exit(60)


def test_ramdisk(context):
    """Kernel and init ramdisk only, as on the live image."""
    with context.vm("ramdisk", initrd=context.initrd, cmdline="console=ttyS0", memory=512) as vm:
        shell(vm)
        assert "MiniOS" in vm.run("uname -a")
        listing = vm.run("ls /")
        for name in ("System", "Applications", "Users", "Library"):
            assert name in listing, listing
        assert "hello" in vm.run("echo hello > /Users/Shared/a && cat /Users/Shared/a")
        power_off(vm)


def test_disk_keeps_files(context):
    """A file, a directory and a permission change survive a clean restart."""
    disk = context.copy_disk("persist")
    options = dict(disks=[disk], snapshot=False, cmdline="root=auto console=ttyS0")
    with context.vm("persist-1", **options) as vm:
        shell(vm)
        vm.run("mkdir -p /Users/Shared/box && echo 'kept text' > /Users/Shared/box/note.txt")
        vm.run("chmod 640 /Users/Shared/box/note.txt")
        vm.run("seq 1 20000 > /Users/Shared/box/numbers", 60)
        total = vm.run("sha256sum /Users/Shared/box/numbers").split()[0]
        power_off(vm)
    tool("tools/mnfs.py", "--partition", "2", "fsck", disk)
    with context.vm("persist-2", **options) as vm:
        shell(vm)
        assert "kept text" in vm.run("cat /Users/Shared/box/note.txt")
        assert "rw-r-----" in vm.run("ls -l /Users/Shared/box/note.txt")
        assert vm.run("sha256sum /Users/Shared/box/numbers").split()[0] == total
        power_off(vm)
    os.remove(disk)


def test_power_failure(context):
    """Pull the plug while files are written: the journal must bring the file
    system back, and everything synced before must be intact."""
    disk = context.copy_disk("crash")
    options = dict(disks=[disk], snapshot=False, cmdline="root=auto console=ttyS0")
    for round_number in range(3):
        with context.vm("crash-%d" % round_number, **options) as vm:
            shell(vm)
            if round_number:
                assert "round %d" % (round_number - 1) in vm.run("cat /Users/Shared/synced")
            vm.run("echo 'round %d' > /Users/Shared/synced; sync" % round_number)
            vm.send_serial("i=0; while true; do i=$((i+1)); mkdir -p /Users/Shared/d$((i%7)); "
                           "seq 1 $((i%900+100)) > /Users/Shared/d$((i%7))/f$((i%31)); "
                           "rm -f /Users/Shared/d$((i%5))/f$((i%29)); done\n")
            time.sleep(3 + round_number)
            vm.process.kill()
            vm.process.wait()
    with context.vm("crash-check", **options) as vm:
        shell(vm)
        assert "round 2" in vm.run("cat /Users/Shared/synced")
        vm.run("ls -R /Users/Shared > /dev/null && echo readable")
        power_off(vm)
    tool("tools/mnfs.py", "--partition", "2", "fsck", disk)
    os.remove(disk)


def iso_image(context):
    path = os.path.join(context.out, "console-%s.iso" % context.arch)
    if not os.path.exists(path) or os.path.getmtime(path) < os.path.getmtime(context.initrd):
        tool("tools/mkiso.py", "--kernel", context.kernel, "--initrd", context.initrd,
             "--output", path, "--cmdline", "console=ttyS0")
    return path


def test_iso_bios(context):
    with context.vm("iso-bios", kernel=None, cdrom=iso_image(context)) as vm:
        shell(vm, 90)
        assert "MiniOS" in vm.run("uname -a")
        power_off(vm)


def test_iso_uefi(context):
    if not uefi_firmware():
        raise VMError("package ovmf is needed for this test")
    with context.vm("iso-uefi", kernel=None, cdrom=iso_image(context), uefi=True,
                    binary="qemu-system-x86_64") as vm:
        shell(vm, 120)
        assert "MiniOS" in vm.run("uname -a")
        power_off(vm)


def test_disk_boots_itself(context):
    """The boot loader on the disk image starts the installed system."""
    with context.vm("disk-boot", kernel=None, disks=[context.disk]) as vm:
        vm.wait_serial(r"MiniOS", 60)
        vm.wait_serial(r"root|mounted", 60)
