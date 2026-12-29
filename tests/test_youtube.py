"""Offline RPV1 protocol test through the real Ripple window and QEMU network."""
import json
from pathlib import Path
import re
import secrets
import socketserver
import struct
import threading

from tests.test_boot import power_off
from tests.test_browser import color, open_url
from tests.test_gui import login, wait_app

KIND = "gui"


def test_youtube_tab(context):
    # Reuse the 48x32 four-colour JPEG from the graphics decoder tests.
    table = (Path(__file__).parent / "host/gfx/fixtures.h").read_text(encoding="utf8")
    array = table.split("fx_jpeg_444[] = {", 1)[1].split("}", 1)[0]
    jpeg = bytes(map(int, re.findall(r"\d+", array)))
    key = secrets.token_hex(16)
    seen = []
    clicked = threading.Event()
    hidden = threading.Event()
    visible = threading.Event()
    closed = threading.Event()

    class Fixture(socketserver.StreamRequestHandler):
        def handle(self):
            self.request.settimeout(10)
            if self.rfile.read(36) != b"RPV1" + key.encode("ascii"):
                return
            source = ""
            try:
                while header := self.rfile.read(4):
                    size, = struct.unpack("<I", header)
                    if not 0 < size <= 32768:
                        return
                    msg = json.loads(self.rfile.read(size))
                    seen.append(msg)
                    for event in msg["events"]:
                        if event["kind"] == "up" and abs(event["x"] - 520) < 8:
                            clicked.set()
                    if not msg["active"]:
                        hidden.set()
                    elif hidden.is_set():
                        visible.set()
                    if "url" in msg:
                        source = msg["url"]
                    meta = json.dumps(dict(url=source, title="RPV1 test",
                                           audio=False, muted=True, loading=False)).encode()
                    picture = jpeg if "url" in msg else b""
                    self.wfile.write(struct.pack("<II", len(meta), len(picture)) + meta + picture)
            except (BrokenPipeError, ConnectionResetError):
                pass
            finally:
                closed.set()

    with socketserver.ThreadingTCPServer(("127.0.0.1", 0), Fixture) as server:
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        line = "console=ttyS0 rippleview=%d,%s" % (server.server_address[1], key)
        try:
            with context.vm("youtube", initrd=context.initrd, memory=768, cmdline=line,
                            pointer="usb-tablet") as vm:
                login(vm)
                open_url(vm, "http://www.youtube.com/")
                color(vm, (220, 40, 40), 640, 260)
                color(vm, (230, 210, 50), 985, 510)
                assert seen[0]["url"] == "https://www.youtube.com/"
                vm.click(650, 320)
                assert clicked.wait(5), "no mouse release at the expected bitmap coordinate"
                vm.key("ctrl", "t")
                assert hidden.wait(5), "background tab still active"
                vm.key("ctrl", "tab")
                assert visible.wait(5), "return to first tab did not resume updates"
                color(vm, (220, 40, 40), 640, 260)
                vm.key("ctrl", "w")
                assert closed.wait(5), "tab kept its connection after closing"
                assert all(m["sound"] is False for m in seen)
                assert all("url" not in m for m in seen[1:])
                for command, expected in (("tgweb", "https://web.telegram.org/k/"),
                                          ("steamweb", "https://store.steampowered.com/")):
                    # The blank tab from Ctrl+T keeps this window alive.
                    wait_app(vm, "browser")
                    closed.clear()
                    open_url(vm, command)
                    color(vm, (220, 40, 40), 640, 260)
                    last = [packet for packet in seen if "url" in packet][-1]
                    assert last["url"] == expected, last
                    if command == "tgweb":
                        assert last["zoom"] == 80, last
                    vm.key("ctrl", "w")
                    assert closed.wait(5), "hosted tab kept its connection after closing"
                assert all(m["sound"] is False for m in seen)
                power_off(vm)
        finally:
            server.shutdown()
            thread.join(5)
