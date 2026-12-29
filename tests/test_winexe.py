"""Launch EXEs from the MiniOS desktop and verify the rendered controls."""
import os
import time

from tests.test_boot import shell, power_off
from tests.test_gui import wait_app, wait_desktop, wait_pixel

KIND = 'gui'


def open_program(vm, name):
    vm.key('meta_l', 'r')
    wait_pixel(vm, 478, 400, lambda r, g, b: min(r, g, b) > 235)
    time.sleep(.35)
    vm.type_text(name + '\n')
    wait_app(vm, 'winexe')


def region(vm, x, y, w, h):
    """Keep the cursor and other windows outside the comparison."""
    path = os.path.abspath(os.path.join(vm.tmp, 'counter.ppm'))
    vm.command('screendump', filename=path, format='ppm')
    with open(path, 'rb') as frame:
        assert frame.readline().strip() == b'P6'
        width, height = map(int, frame.readline().split())
        assert width >= x + w and height >= y + h
        assert frame.readline().strip() == b'255'
        offset = frame.tell()
        result = []
        for line in range(y, y + h):
            frame.seek(offset + 3 * (line * width + x))
            result.append(frame.read(3 * w))
        return b''.join(result)


def test_winexe(context):
    with context.vm('winexe', initrd=context.initrd, memory=768, cmdline='console=ttyS0',
                    pointer='usb-tablet', net=None) as vm:
        shell(vm)
        wait_app(vm, 'loginwindow')
        wait_pixel(vm, 586, 523, lambda r, g, b: min(r, g, b) > 227)
        vm.type_text('user\n')
        wait_app(vm, 'luma')
        wait_desktop(vm)
        # Full path uses the same .exe document association as a double click in Files.
        open_program(vm, '/Library/Windows/Counter.exe')
        vm.move(1080, 400)
        wait_pixel(vm, 499, 345, lambda r, g, b: min(r, g, b) > 230)
        time.sleep(.7)
        vm.screenshot(os.path.join(context.out, 'winexe-counter-' + context.arch + '.png'))
        before = region(vm, 615, 332, 50, 32)
        vm.click(755, 408)
        time.sleep(.6)
        after = region(vm, 615, 332, 50, 32)
        assert before != after, 'the Windows program did not update its counter'
        vm.click(638, 408)
        time.sleep(.6)
        assert region(vm, 615, 332, 50, 32) == before, 'the reset command did not restore the counter'
        vm.key('alt', 'f4')
        wait_app(vm, 'winexe', False)
        wait_desktop(vm)
        open_program(vm, 'exe')
        wait_pixel(vm, 410, 344, lambda r, g, b: min(r, g, b) > 230)
        time.sleep(.65)
        tiles = region(vm, 285, 299, 700, 300)
        assert tiles.count(bytes.fromhex('3279e9')) > 200, 'Counter tile missing'
        assert tiles.count(bytes.fromhex('ed872d')) > 200, 'Stopwatch tile missing'
        vm.screenshot(os.path.join(context.out, 'winexe-library-' + context.arch + '.png'))
        vm.key('alt', 'f4')
        wait_app(vm, 'winexe', False)
        power_off(vm)
