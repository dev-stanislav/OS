"""Install a real PE with embedded games, play both and check the saved board after reboot."""
import os
import tempfile
import time

from tests.test_boot import power_off, tool
from tests.test_gui import login, wait_app, wait_desktop, wait_pixel
from tests.test_winexe import open_program, region

KIND = 'gui'


def wait_color(vm, color, row=1, minimum=1):
    """Find an actual game surface even when windows cascade at different positions."""
    deadline = time.monotonic() + 18
    needle = bytes.fromhex(color) * row
    while time.monotonic() < deadline:
        data = region(vm, 0, 40, 1280, 670)
        where = data.find(needle)
        if where >= 0 and data.count(needle) >= minimum:
            return (where // 3) % 1280, 40 + where // (1280 * 3)
        time.sleep(.2)
    raise AssertionError(f'missing color {color} in the guest display')


def close(vm):
    vm.key('alt', 'f4')
    wait_app(vm, 'winexe', False)
    wait_desktop(vm)


def test_wingames(context):
    with tempfile.TemporaryDirectory(dir=context.out) as scratch:
        image = os.path.join(scratch, 'arcade.img')
        tool('tools/mkdisk.py', 'create', '--image', image, '--size-mb', '256',
             '--manifest', os.path.join(context.build, 'rootfs.manifest'), '--kernel', context.kernel)
        options = dict(disks=[image], snapshot=False, memory=768, cmdline='root=auto console=ttyS0',
                       pointer='usb-tablet', net=None)
        with context.vm('arcade', **options) as vm:
            login(vm)
            vm.move(1120, 620)
            open_program(vm, 'arcadesetup.exe')
            # The process can exist before the first PE window is drawn.
            # Wait for the setup title bar and the enabled Install button.
            wait_pixel(vm, 408, 185, lambda r, g, b: r > 225 and g < 120 and b < 130)
            wait_pixel(vm, 827, 473, lambda r, g, b: r < 35 and 90 < g < 150 and b > 220)
            vm.screenshot(os.path.join(context.out, 'winsetup-' + context.arch + '.png'))
            vm.key('ret')
            wait_color(vm, '4168df', minimum=900)
            vm.key('ret')
            wait_color(vm, '119175', minimum=900)
            # The serial shell and the desktop have different home directories.
            assert not vm.run('winrun --installed', check=True).strip()
            listing = vm.run("su user -c 'winrun --installed'", check=True)
            assert 'Mini Arcade/DuskRun.exe' in listing and 'Mini Arcade/TideYard.exe' in listing, listing
            vm.key('ret')
            x, y = wait_color(vm, '111632', row=640)
            time.sleep(.4)
            before = region(vm, x + 160, y + 148, 314, 90)
            vm.key('spc')
            time.sleep(.75)
            assert before != region(vm, x + 160, y + 148, 314, 90), 'the game did not start'
            a = region(vm, x + 160, y + 62, 458, 270)
            time.sleep(.4)
            assert a != region(vm, x + 160, y + 62, 458, 270), 'no flight animation'
            vm.screenshot(os.path.join(context.out, 'duskrun-' + context.arch + '.png'))
            close(vm)
            open_program(vm, 'tideyard.exe')
            x, y = wait_color(vm, '0e2c44', row=640)
            before = region(vm, x + 20, y + 76, 432, 288)
            for _ in range(3):
                vm.key('right')
                time.sleep(.15)
            wait_color(vm, '78ffe9', minimum=65)
            vm.key('ret')
            time.sleep(.55)
            after = region(vm, x + 20, y + 76, 432, 288)
            assert after != before and bytes.fromhex('78ffe9') not in after, 'next dock did not load'
            close(vm)
            power_off(vm)
        with context.vm('arcade-reboot', **options) as vm:
            login(vm)
            vm.move(1120, 620)
            open_program(vm, 'tideyard.exe')
            x, y = wait_color(vm, '0e2c44', row=640)
            time.sleep(.45)
            assert region(vm, x + 20, y + 76, 432, 288) == after, 'saved dock differs after reboot'
            vm.screenshot(os.path.join(context.out, 'tideyard-' + context.arch + '.png'))
            close(vm)
            power_off(vm)
        tool('tools/mnfs.py', '--partition', '2', 'fsck', image)
