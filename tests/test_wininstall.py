"""Exercise the Windows package manager on a disposable MNFS volume."""
from pathlib import Path
import tempfile
import zipfile

from tests.test_boot import power_off, shell, tool

KIND = 'boot'


def test_wininstall(context):
    with tempfile.TemporaryDirectory(dir=context.out) as directory:
        scratch = Path(directory).resolve()
        image = scratch / 'install.img'
        source = Path(context.build) / 'rootfs' / 'Library' / 'Windows'
        manifest = (Path(context.build) / 'rootfs.manifest').read_text(encoding='utf-8')
        for name, unsafe in [('Classic.zip', False), ('Bad.zip', True), ('Extract.exe', False)]:
            path = scratch / name
            if name.endswith('.exe'):
                path.write_bytes((source / 'Welcome32.exe').read_bytes())
            with zipfile.ZipFile(path, 'a' if path.exists() else 'w', compression=zipfile.ZIP_DEFLATED) as archive:
                archive.write(source / 'Hello32.exe', 'game/Run32.exe')
                archive.write(source / 'Echo64.exe', 'game/Run64.exe')
                archive.writestr('game/data/level.dat', b'floor' * 4096)
                if unsafe:
                    archive.writestr('../invalid.dat', b'must not be installed')
            manifest += f'file\t/Library/Windows/{name}\t0644\t0\t0\t{path}\n'
        custom = scratch / 'install.manifest'
        custom.write_text(manifest, encoding='utf-8')
        tool('tools/mkdisk.py', 'create', '--image', str(image), '--size-mb', '256',
             '--manifest', str(custom), '--kernel', context.kernel)
        options = dict(disks=[str(image)], snapshot=False, memory=512, cmdline='root=auto console=ttyS0', net=None)
        with context.vm('install', **options) as vm:
            shell(vm)
            bad = vm.run('winrun --install Bad.zip')
            assert 'winrun:' in bad and not vm.run('winrun --installed').strip(), bad
            output = vm.run('winrun --install Classic.zip', check=True)
            assert 'Classic/game/Run32.exe' in output and 'Classic/game/Run64.exe' in output, output
            assert 'Sum = 42' in vm.run('echo 15 27 | winrun run32.exe --sum', check=True)
            output = vm.run('winrun --install Extract.exe', check=True)
            assert 'Extract/game/Run32.exe' in output, output
            power_off(vm)
        with context.vm('installed', **options) as vm:
            shell(vm)
            assert 'Hello, test!' in vm.run('echo test | winrun Run64.exe', check=True)
            listing = vm.run('winrun --installed')
            assert listing.count('/Run32.exe') == 2 and listing.count('/Run64.exe') == 2, listing
            vm.run('winrun --uninstall Run32.exe', check=True)
            listing = vm.run('winrun --installed')
            assert listing.count('/Run32.exe') == 1 and listing.count('/Run64.exe') == 1, listing
            vm.run('winrun --uninstall run64.EXE', check=True)
            assert not vm.run('winrun --installed').strip()
            power_off(vm)
        tool('tools/mnfs.py', '--partition', '2', 'fsck', str(image))
