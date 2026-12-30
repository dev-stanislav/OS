"""Open the isolated Linux client when installed. Never interact with an account."""
import os
import shutil
import time

from tests.test_boot import power_off
from tests.test_gui import login, wait_app, wait_pixel
from tools import desktopview as desktop

KIND = "gui"


if desktop.available(desktop.KIT) and shutil.which("qemu-system-x86_64"):
    def test_telegram_desktop(context):
        driver = desktop.DesktopDriver(shutil.which("qemu-system-x86_64"), accelerated=os.name == "nt")
        try:
            with context.vm("telegram-desktop", initrd=context.initrd, memory=768, pointer="usb-tablet",
                            cmdline="console=ttyS0 " + driver.option) as vm:
                login(vm)
                assert "Linux kit installed" in vm.run("telegram --status", check=True)
                vm.key("meta_l", "r")
                wait_pixel(vm, 478, 400, lambda r, g, b: min(r, g, b) > 235)
                time.sleep(.4)
                vm.type_text("tg\n")
                wait_app(vm, "pcapps")
                # The blue wallpaper can match both Telegram color samples
                # while the window is being created. Require Luma's close dot.
                wait_pixel(vm, 180, 66, lambda r, g, b: r > 226 and g < 125 and b < 125)
                wait_pixel(vm, 266, 500, lambda r, g, b: min(r, g, b) > 234)

                def blue(r, g, b):
                    return r < 110 and 100 < g < 210 and b > 175

                # Linux 960x624 at 96 dpi, client-side caption hidden. Wait
                # for both the header and the installed client's welcome button.
                wait_pixel(vm, 251, 97, blue, timeout=105)
                wait_pixel(vm, 535, 501, blue)
                vm.screenshot(os.path.join(context.out, "telegram-desktop-%s.png" % context.arch))
                vm.key("ctrl", "shift", "f")
                wait_pixel(vm, 251, 97, lambda r, g, b: min(r, g, b) > 224)
                vm.key("ctrl", "shift", "f")
                wait_pixel(vm, 251, 97, blue)
                # Repeating the launch must restore this client, not open a
                # second display connection or a separate Windows process.
                vm.key("meta_l", "m")
                wait_pixel(vm, 180, 66, lambda r, g, b: r < 160 and b > 120)
                vm.key("meta_l", "r")
                wait_pixel(vm, 478, 400, lambda r, g, b: min(r, g, b) > 235)
                time.sleep(.4)
                vm.type_text("tg\n")
                wait_pixel(vm, 180, 66, lambda r, g, b: r > 226 and g < 125 and b < 125)
                wait_pixel(vm, 535, 501, blue)
                assert sum(row.split()[-1:] == ["pcapps"] for row in vm.run("ps -e").splitlines()) == 1
                vm.click(180, 66)
                wait_app(vm, "pcapps", False)
                power_off(vm)
        finally:
            driver.stop()
