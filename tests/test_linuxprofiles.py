"""Two fresh boots per client to check persistence and separation of home disks."""
from contextlib import ExitStack
import os
from pathlib import Path
import shutil
import stat
import subprocess
import tempfile

from tools import codexconsole, desktopkit, desktopview, linuxkit, linuxprofiles

KIND = "gui"


def boot(emulator, kit, client):
    desktop = client == "telegram"
    drive = "apps.img" if desktop else "tools.img"
    source = desktopview.KIT if desktop else codexconsole.KIT
    if not kit.exists():
        kit.mkdir()
        try:
            os.link(source / drive, kit / drive)
        except OSError:
            shutil.copyfile(source / drive, kit / drive)
        if not desktop:
            codexconsole.prepare_workspace(kit)
        # Use the real init and mount code, substituting only a tiny test
        # program for the client. Never open a developer's profile image.
        command = b"""#!/bin/sh
set -e
if test -f "$HOME/check"; then
    printf 'SECOND_%s\n' "$(cat "$HOME/check")"
else
    printf 'FIRST_BOOT\n'
    printf '%s' CLIENT >"$HOME/check"
fi
""".replace(b"CLIENT", client.encode("ascii"))
        if desktop:
            command = b"exec >/dev/vport0p1\n" + command
        overlay = linuxkit.Ramdisk()
        overlay.add("session" if desktop else "projects", stat.S_IFREG | 0o644, command)
        (kit / "initrd.gz").write_bytes((source / "initrd.gz").read_bytes() + overlay.finish())
    channel = "virtserialport,chardev=test,name=org.minios.app,nr=1" if desktop else "virtconsole,chardev=test"
    output = kit / "result.txt"
    output.unlink(missing_ok=True)
    args = desktopkit.qemu(emulator, 768, os.name == "nt") + [
        "-kernel", "kernel", "-initrd", "initrd.gz", "-serial", "null",
        "-append", "console=ttyS0 quiet panic=-1 minios=projects rows=21 cols=90 console_id=check",
        "-netdev", "user,id=net,restrict=on", "-device", "e1000,netdev=net",
        "-device", "virtio-serial-pci", "-chardev", "file,id=test,path=result.txt", "-device", channel,
        "-drive", f"file={drive},if=virtio,format=raw,readonly=on"]
    if not desktop:
        args.extend(["-drive", "file=workspace.img,if=virtio,format=raw"])
    with ExitStack() as resources:
        linuxprofiles.attach(args, kit, resources)
        run = subprocess.run(args, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                             cwd=kit, timeout=75, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        assert run.returncode == 0, run.stderr[-600:]
    return output.read_bytes()


if (linuxprofiles.ready(linuxprofiles.SYSTEM) and desktopview.available(desktopview.KIT)
        and codexconsole.available(codexconsole.KIT) and shutil.which("qemu-system-x86_64")):
    def test_home_disks(context):
        with tempfile.TemporaryDirectory(dir=context.out) as directory:
            emulator = shutil.which("qemu-system-x86_64")
            for attempt in range(2):
                for client in linuxprofiles.APPS:
                    result = boot(emulator, Path(directory).resolve() / client, client)
                    expected = b"FIRST_BOOT" if not attempt else ("SECOND_" + client).encode("ascii")
                    assert expected in result, (client, attempt, result[-300:])
