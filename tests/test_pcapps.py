"""CLI, Win+R and card activation through the real protocol, without opening Windows apps."""
from queue import Queue
import time
from unittest import mock

from tests.test_boot import power_off
from tests.test_gui import login, wait_app, wait_pixel
from tools import pcapps as pc

KIND = "gui"


def test_pcapps(context):
    opened = Queue()
    service = pc.AppDriver(read_only=True)
    paths = {i: name for i, (name, _) in enumerate(pc.CLIENTS[:3])}

    class Desktop(pc.Desktop):
        def start(self, index, path):
            opened.put(path)
            return pc.STARTED

        def version(self, index, path):
            return "1.2.3" if path == "codex" else ""

    service.desktop = Desktop()
    try:
        with mock.patch.object(pc, "discover", return_value=paths), \
             context.vm("pcapps", initrd=context.initrd, memory=768, pointer="usb-tablet",
                        cmdline="console=ttyS0 " + service.option) as vm:
            login(vm)
            listing = vm.run("pc --list", check=True)
            for name in ("Telegram Desktop", "Codex CLI", "Steam"):
                assert name in listing, listing
            assert listing.count("installed") == 3 and listing.count("missing") == 3, listing
            assert "codex-cli 1.2.3" in vm.run("codex --version", check=True)
            assert "installed" in vm.run("steam --status", check=True)
            assert "missing" in vm.run("pc firefox --status")
            assert "No host commands" in vm.run("codex bad-option")
            assert "No host commands" in vm.run("pc steam --status unexpected")
            assert opened.empty()

            def run(text):
                vm.key("meta_l", "r")
                wait_pixel(vm, 478, 400, lambda r, g, b: min(r, g, b) > 235)
                time.sleep(.35)
                vm.type_text(text + "\n")

            run("tg")
            assert opened.get(timeout=10) == "telegram"
            wait_app(vm, "pcapps", present=False)
            run("pc")
            wait_app(vm, "pcapps")
            # The blue Telegram tile matches parts of the wallpaper. Identify
            # the dark CLI tile and its white card after the window animation.
            wait_pixel(vm, 669, 300, lambda r, g, b: r < g < b < 110)
            wait_pixel(vm, 966, 315, lambda r, g, b: min(r, g, b) > 248)
            time.sleep(.35)
            vm.click(795, 301)
            assert opened.get(timeout=5) == "codex"
            vm.click(475, 410)
            assert opened.get(timeout=5) == "steam"
            vm.click(796, 409)  # VS Code is absent.
            vm.click(466, 300)
            assert opened.get(timeout=5) == "telegram"
            assert opened.empty()
            power_off(vm)
    finally:
        service.stop()
