"""Opt-in home disks for Telegram Desktop and Codex in separate Linux VMs."""
import argparse
from pathlib import Path
import os
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile

if __package__:
    from . import desktopkit, linuxkit, ubuntukit
else:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import desktopkit
    import linuxkit
    import ubuntukit

ROOT = linuxkit.ROOT
SYSTEM = ROOT / 'images/profiles'
CACHE = ROOT / 'build/ubuntu-cache'
APPS = ('telegram', 'codex')
SIZE = 4 << 30
SEED = 'empty.qcow2'
EXT4 = ('crc16', 'mbcache', 'jbd2', 'ext4')
MODULES = tuple(sorted(set(desktopkit.MODULES + linuxkit.MODULES + EXT4)))


def ready(directory):
    return ((directory / 'kernel').is_file() and (directory / 'drivers.gz').is_file()
            and ubuntukit.valid_disk(directory / SEED, SIZE))


def selected(directory=SYSTEM):
    path = directory / 'enabled'
    if path.is_symlink() or not path.is_file() or path.stat().st_size > 32:
        return set()
    flags = path.read_bytes().splitlines()
    return {name for name in APPS if name.encode('ascii') in flags}


def active(app, disposable, directory=SYSTEM):
    return not disposable and app in selected(directory)


def settings(apps, directory=SYSTEM):
    apps = set(apps)
    if not apps.issubset(APPS) or (apps and not ready(directory)):
        raise ValueError('Prepare the profile disks first')
    directory.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=directory) as folder:
        temp = Path(folder) / 'enabled'
        temp.write_bytes(b''.join(app.encode('ascii') + b'\n' for app in sorted(apps)))
        os.replace(temp, directory / temp.name)


def attach(args, kit, resources, directory=SYSTEM):
    """Only the launcher chooses a kit. The guest never names a host path."""
    if not ready(directory):
        raise OSError('Install the profile kit before using a saved profile')
    disk = kit / 'profile.qcow2'
    if not disk.exists():
        with tempfile.TemporaryDirectory(dir=kit) as tmp:
            blank = Path(tmp) / disk.name
            shutil.copyfile(directory / SEED, blank)
            try:
                if os.name == 'nt':
                    os.rename(blank, disk)
                else:
                    os.link(blank, disk)
            except FileExistsError:
                pass
    if not ubuntukit.valid_disk(disk, SIZE):
        raise OSError('Invalid profile image')
    # Linux unpacks consecutive compressed cpio archives in order. This
    # supplies a matching kernel and additional modules to the current client
    # without copying user data or keeping a stale copy of the startup code.
    tmp = Path(resources.enter_context(tempfile.TemporaryDirectory(dir=kit)))
    boot = tmp / 'boot.gz'
    with boot.open('xb') as stream:
        for source in (kit / 'initrd.gz', directory / 'drivers.gz'):
            with source.open('rb') as data:
                shutil.copyfileobj(data, stream, 1 << 20)
    args[args.index('-kernel') + 1] = str(directory / 'kernel')
    args[args.index('-initrd') + 1] = str(boot)
    args.extend(['-drive', 'file=profile.qcow2,if=virtio,format=qcow2'])


def build(cache, directory, emulator, accelerated, offline):
    sources = desktopkit.packages(ubuntukit.SOURCE / 'alpine.lock')
    linuxkit.acquire(cache, {'rootfs.tgz': linuxkit.BASE['rootfs.tgz'], **sources}, offline)
    directory.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=directory) as tmp:
        stage = Path(tmp)
        kernel = ubuntukit.extract_kernel(cache, stage, MODULES)
        driver = linuxkit.Ramdisk()
        for name in MODULES:
            driver.add('modules/' + name + '.ko', stat.S_IFREG | 0o644, kernel[name])
        driver.add('minios-profile', stat.S_IFREG | 0o444, b'1')
        (stage / 'drivers.gz').write_bytes(driver.finish())
        files = {'packages': None}
        for item in sources:
            if item != ubuntukit.KERNEL:
                files['packages/' + item] = (cache / item).read_bytes()
        for name in ('virtio_blk', *EXT4):
            files['modules/' + name + '.ko'] = kernel[name]
        startup = (ROOT / 'tools/profilevm/build').read_bytes()
        (stage / 'setup.gz').write_bytes(linuxkit.rootfs(cache, startup, modules=(), files=files))
        image = emulator.with_name('qemu-img' + emulator.suffix)

        def disk_tool(*args):
            subprocess.run([str(image), *args], check=True, cwd=stage, stdin=subprocess.DEVNULL,
                           creationflags=ubuntukit.HIDDEN, timeout=90)

        disk_tool('create', '-q', '-f', 'qcow2', SEED, str(SIZE))
        args = desktopkit.qemu(emulator, 384, accelerated) + [
            '-serial', 'stdio', '-append', 'console=ttyS0 quiet panic=-1', '-nic', 'none',
            '-kernel', 'kernel', '-initrd', 'setup.gz', '-drive', f'file={SEED},if=none,id=blank,format=qcow2',
            '-device', 'virtio-blk-pci,drive=blank,serial=MiniOS-Blank']
        run = subprocess.run(args, cwd=stage, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, timeout=120, creationflags=ubuntukit.HIDDEN)
        if run.returncode or b'HOME_READY' not in run.stdout.splitlines():
            raise ValueError('Cannot prepare a profile disk\n' + run.stdout[-1400:].decode('utf-8', 'replace'))
        disk_tool('check', '-q', '-f', 'qcow2', SEED)
        if not ready(stage):
            raise ValueError('Invalid blank disk')
        for name in ('kernel', 'drivers.gz', SEED):
            os.replace(stage / name, directory / name)


def configure(apps, cache, offline, accelerated):
    if apps and not ready(SYSTEM):
        emulator = shutil.which('qemu-system-x86_64')
        if not emulator:
            raise ValueError('Install QEMU for x86_64 first')
        build(cache, SYSTEM, Path(emulator).resolve(), accelerated, offline)
    settings(apps)
    print('Saved profiles: ' + (', '.join(sorted(apps)) or 'none') + '. Restart MiniOS.')


def gui():
    from tkinter import BooleanVar, Tk, ttk
    window = Tk()
    window.title('MiniOS — Linux profiles')
    window.resizable(False, False)
    panel = ttk.Frame(window, padding=18)
    panel.pack()
    ttk.Label(panel, text='Keep profiles on this PC', font=('Segoe UI', 12, 'bold')).pack(anchor='w')
    ttk.Label(panel, wraplength=400, justify='left', text=(
        'Selected apps keep logins and settings on separate unencrypted disks. Anyone using this copy of MiniOS '
        'can access them. Only enable this on a private PC.')).pack(anchor='w', pady=(6, 12))
    saved = selected()
    options = {}
    for key, title in (('telegram', 'Telegram Desktop'), ('codex', 'Codex CLI')):
        options[key] = BooleanVar(value=key in saved)
        ttk.Checkbutton(panel, text=title, variable=options[key]).pack(anchor='w', pady=2)
    ttk.Label(panel, wraplength=400, justify='left', text=(
        'Unchecking a box switches to a temporary profile on the next start. Existing disks stay on the PC. '
        'Close MiniOS before applying changes.')).pack(anchor='w', pady=(12, 16))
    buttons = ttk.Frame(panel)
    buttons.pack(fill='x')
    result = None

    def save():
        nonlocal result
        result = {key for key, option in options.items() if option.get()}
        window.destroy()

    ttk.Button(buttons, text='Apply', command=save).pack(side='right')
    ttk.Button(buttons, text='Cancel', command=window.destroy).pack(side='right', padx=8)
    window.bind('<Escape>', lambda _: window.destroy())
    window.mainloop()
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cache', type=Path, default=CACHE)
    parser.add_argument('--offline', action='store_true')
    parser.add_argument('--tcg', action='store_true')
    group = parser.add_mutually_exclusive_group()
    group.add_argument('--prepare', action='store_true', help='Prepare the empty template only')
    group.add_argument('--keep', nargs='*', choices=APPS, help='Save only these profiles, or none if empty')
    group.add_argument('--status', action='store_true')
    args = parser.parse_args()
    accelerated = os.name == 'nt' and not args.tcg
    try:
        if args.status:
            print('Saved profiles: ' + (', '.join(sorted(selected())) or 'none'))
            return
        if args.prepare:
            emulator = shutil.which('qemu-system-x86_64')
            if not emulator:
                raise ValueError('Install QEMU for x86_64 first')
            build(args.cache, SYSTEM, Path(emulator).resolve(), accelerated, args.offline)
            print('Blank disk ready. Profile settings unchanged.')
            return
        apps = gui() if args.keep is None else set(args.keep)
        if apps is not None:
            configure(apps, args.cache, args.offline, accelerated)
    except (ImportError, OSError, ValueError, tarfile.TarError, subprocess.SubprocessError) as exc:
        raise SystemExit('Linux profiles: ' + str(exc)) from exc


if __name__ == '__main__':
    main()
