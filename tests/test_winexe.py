"""Launch EXEs from the MiniOS desktop and verify the rendered controls."""
import os
import shutil
import tempfile
import time

from tests.test_boot import power_off, tool
from tests.test_gui import login, wait_app, wait_desktop, wait_pixel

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
        login(vm)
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
        tiles = region(vm, 285, 270, 700, 345)
        assert tiles.count(bytes.fromhex('299f92')) > 200, 'Notes tile missing'
        assert tiles.count(bytes.fromhex('7554dd')) > 200, 'Task list tile missing'
        assert tiles.count(bytes.fromhex('3279e9')) > 200, 'Counter tile missing'
        assert tiles.count(bytes.fromhex('ed872d')) > 200, 'Stopwatch tile missing'
        vm.screenshot(os.path.join(context.out, 'winexe-library-' + context.arch + '.png'))
        vm.key('alt', 'f4')
        wait_app(vm, 'winexe', False)
        power_off(vm)


def test_winexe_persistence(context):
    """Import a real PE, save through Win32, power off and reload the same disk."""
    with tempfile.TemporaryDirectory(dir=context.out) as scratch:
        image = os.path.join(scratch, 'mini.img')
        source = os.path.join(scratch, 'My Note.exe')
        shutil.copyfile(os.path.join(context.build, 'rootfs', 'Library', 'Windows', 'Notes.exe'), source)
        tool('tools/mkdisk.py', 'create', '--image', image, '--size-mb', '256',
             '--manifest', os.path.join(context.build, 'rootfs.manifest'), '--kernel', context.kernel)
        tool('tools/importexe.py', '--image', image, source)
        options = dict(disks=[image], snapshot=False, memory=512, cmdline='root=auto console=ttyS0',
                       pointer='usb-tablet', net=None)
        for index in range(2):
            with context.vm('winexe-notes-%d' % index, **options) as vm:
                login(vm)
                open_program(vm, 'my note.exe')
                wait_pixel(vm, 789, 226, lambda r, g, b: r < 80 and g < 170 and b > 210)
                vm.move(960, 400)
                time.sleep(.55)
                if index == 0:
                    empty = region(vm, 405, 266, 61, 49)
                    vm.click(510, 305)
                    vm.type_text('mini note\nsecond line')
                    time.sleep(.4)
                    vm.click(831, 231)
                    time.sleep(.65)
                    # Compare the beginnings of both lines, away from the caret.
                    written = region(vm, 405, 266, 61, 49)
                    assert written != empty, 'typing did not reach the Windows edit control'
                else:
                    note = region(vm, 405, 266, 61, 49)
                    vm.screenshot(os.path.join(context.out, 'winexe-notes-' + context.arch + '.png'))
                    assert note == written, 'saved text differs after restarting MiniOS'
                vm.key('alt', 'f4')
                wait_app(vm, 'winexe', False)
                power_off(vm)
        tool('tools/mnfs.py', '--partition', '2', 'fsck', image)
