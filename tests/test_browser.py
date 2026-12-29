"""Ripple's JavaScript integration, driven through real navigation in QEMU."""
import base64
import contextlib
import http.server
import threading
import time

from tests.test_boot import power_off
from tests.test_gui import login, wait_app, wait_pixel

KIND = "gui"


@contextlib.contextmanager
def website(files):
    """The guest sees the loopback server as 10.0.2.2. No Internet required."""
    seen = []

    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_GET(self):
            seen.append(self.path)
            if self.path not in files:
                self.send_error(404)
                return
            data = files[self.path].encode("utf-8")
            mime = "text/html"
            if self.path.endswith(".js"):
                mime = "application/javascript"
            if self.path.endswith(".json"):
                mime = "application/json"
            self.send_response(200)
            self.send_header("Content-Type", mime + "; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            if self.path == "/policy":
                self.send_header("Content-Security-Policy", "script-src 'self'; connect-src 'none'")
            self.end_headers()
            self.wfile.write(data)

    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            yield "http://10.0.2.2:%d" % server.server_port, seen
        finally:
            server.shutdown()
            thread.join(5)


def open_url(vm, url):
    vm.key("meta_l", "r")
    wait_pixel(vm, 478, 400, lambda r, g, b: min(r, g, b) > 235)
    time.sleep(.35)
    vm.type_text(url + "\n")
    wait_app(vm, "browser")


def address(vm, url):
    vm.key("ctrl", "l")
    time.sleep(.25)
    vm.type_text(url + "\n")


def color(vm, rgb, x=655, y=416):
    wait_pixel(vm, x, y, lambda r, g, b: sum(abs(i-j) for i, j in zip((r, g, b), rgb)) < 10)


def local_file(vm, name, text):
    data = base64.b64encode(text.encode("utf-8")).decode()
    vm.run("echo " + data + " | base64 -d > /Users/Shared/" + name, check=True)


def test_javascript(context):
    files = {
        "/": """<!doctype html><meta charset="utf-8"><title>Ripple</title>
        <style>body{background:#dd6060}button{display:block;width:300px;height:90px}</style>
        <body><script>const state = { loaded: document.readyState === 'loading' };</script>
        <script defer src="/app.js"></script>""",
        "/app.js": """
        const body = document.body;
        const set = color => body.style.backgroundColor = color;
        let button = document.createElement('button');
        button.dataset.count = 40;
        button.classList.add('valid');
        button.innerHTML = '<b>Go</b>';
        body.append(button);
        button.remove();
        body.appendChild(button);
        if (document.querySelector('button.valid b').closest('button') !== button ||
            !state.loaded || typeof os !== 'undefined' || typeof std !== 'undefined') throw Error('DOM or runtime');
        document.addEventListener('DOMContentLoaded', async () => {
            let denied = 0;
            for (const url of ['file:///Users/Shared/local.js', 'http://10.0.2.2:1/test']) {
                try { await fetch(url); } catch (error) { denied++; }
            }
            const values = await (await fetch('/data.json')).json();
            const xhr = new XMLHttpRequest();
            xhr.open('GET', '/more.json');
            xhr.onload = () => {
                if (denied === 2 && values.ok && JSON.parse(xhr.responseText).number === 42 &&
                    button.getBoundingClientRect().width > 100) {
                    setTimeout(() => requestAnimationFrame(() => set('#285cce')), 80);
                }
            };
            xhr.send();
        });
        document.addEventListener('pointerdown', () => {
            body.dataset.pressed = 'true';
            button.style.color = '#084359';
        });
        body.addEventListener('click', event => {
            if (body.dataset.pressed && event.target.closest('button') && +button.dataset.count + 2 === 42) {
                event.preventDefault();
                set('#4aae64');
                window.addEventListener('keydown', e => { if (e.key === 'z') set('#e4a233'); }, {once:true});
            }
        });""",
        "/data.json": '{"ok":true}',
        "/more.json": '{"number":42}',
        "/policy": """<body><script>window.blocked = false;</script><script src="/self.js"></script>""",
        "/self.js": """if (typeof blocked === 'undefined')
            fetch('/must-not-load').catch(() => document.body.style.background = '#ab3ad4');""",
        "/loop": """<body style="background:#cb2943"><script>while (true) {}</script>""",
    }
    with website(files) as (url, seen), context.vm("javascript", initrd=context.initrd, memory=768,
                                                  cmdline="console=ttyS0", pointer="usb-tablet") as vm:
        login(vm)
        local_file(vm, "local.js", "document.body.classList.add('js');")
        local_file(vm, "local.css", "body.js{background:#188699}")
        local_file(vm, "local.html", '<link rel="stylesheet" href="local.css?v=1"><body><script src="local.js?v=2"></script>')
        open_url(vm, url + "/")
        color(vm, (40, 92, 206))
        assert seen[:4] == ["/", "/app.js", "/data.json", "/more.json"], seen
        vm.click(258, 180)
        color(vm, (74, 174, 100))
        vm.key("z")
        color(vm, (228, 162, 51))
        address(vm, url + "/policy")
        color(vm, (171, 58, 212))
        assert "/must-not-load" not in seen, seen
        address(vm, url + "/loop")
        color(vm, (203, 41, 67))
        address(vm, "/Users/Shared/local.html")
        color(vm, (24, 134, 153))
        vm.key("alt", "f4")
        wait_app(vm, "browser", False)
        power_off(vm)


def test_canvas(context):
    files = {
        "/": """<!doctype html><meta charset="utf-8"><style>body{margin:0;background:#141420}canvas{display:block}</style>
        <canvas width="900" height="380"></canvas>
        <script>
        const surface = document.querySelector('canvas');
        const pen = surface.getContext('2d');
        const sprite = document.createElement('canvas');
        sprite.width = sprite.height = 70;
        const ink = sprite.getContext('2d');
        ink.fillStyle = '#f03c84';
        ink.translate(35, 35);
        ink.beginPath();
        ink.ellipse(0, 0, 28, 28, 0, 0, Math.PI * 2);
        ink.fill();
        pen.save();
        pen.translate(70, 70);
        pen.rotate(Math.PI);
        pen.drawImage(sprite, -35, -35);
        pen.restore();
        const tile = pen.getImageData(45, 45, 50, 50);
        if (tile.data.slice((25*50+25)*4,(25*50+26)*4).join() !== '240,60,132,255') throw Error('pixels');
        pen.putImageData(tile, 250, 45);
        pen.fillStyle = '#e2ca42';
        pen.fillRect(0, 140, 900, 90);
        pen.clearRect(30, 165, 55, 55);
        const parts = [...new Intl.Segmenter().segment('A\\u0308🇺🇦')];
        const watch = new IntersectionObserver(([item]) => {
            if (item.isIntersecting && matchMedia('(min-width: 500px)').matches && parts.length === 2) {
                watch.disconnect();
                surface.animate([{opacity:0.5}, {opacity:1}], 100).finished.then(() => {
                    pen.fillStyle = '#5092dc';
                    pen.fillRect(0, 230, 900, 120);
                });
            }
        });
        watch.observe(surface);
        surface.onclick = event => {
            if (event.offsetX > 50 && event.offsetX < 90) {
                pen.fillStyle = '#37bf68';
                pen.fillRect(0, 230, 900, 120);
            }
        };
        </script>"""
    }
    with website(files) as (url, _), context.vm("canvas", initrd=context.initrd, memory=768,
                                               cmdline="console=ttyS0", pointer="usb-tablet") as vm:
        login(vm)
        open_url(vm, url + "/")
        color(vm, (80, 146, 220))
        color(vm, (240, 60, 132), 200, 201)
        color(vm, (240, 60, 132), 405, 201)
        color(vm, (226, 202, 66), 405, 321)
        color(vm, (20, 20, 32), 182, 321)
        vm.click(200, 201)
        color(vm, (55, 191, 104))
        power_off(vm)


def test_web_storage(context):
    files = {
        "/": """<body><script>
        let color = '#cb2943';
        if (localStorage.greeting === 'привіт') {
            color = sessionStorage.key(0) === 'tab' && sessionStorage.tab === 'one' ? '#25b63f' : '#de8b23';
        } else if (localStorage.length === 0 && sessionStorage.length === 0) {
            localStorage.setItem('greeting', 'привіт');
            sessionStorage.tab = 'one';
            localStorage.setItem('to-remove', '2');
            delete localStorage['to-remove'];
            try { localStorage.setItem('limit', 'x'.repeat(70000)); }
            catch (e) {
                if (e.name === 'QuotaExceededError' && Object.keys(localStorage).join() === 'greeting')
                    color = '#286cdc';
            }
        }
        document.body.style.background = color;
        </script>"""
    }
    with website(files) as (site, _), website(files) as (other, _), context.vm(
            "web-storage", initrd=context.initrd, memory=768, cmdline="console=ttyS0", pointer="usb-tablet") as vm:
        login(vm)
        open_url(vm, site + "/")
        color(vm, (40, 108, 220))
        vm.key("f5")
        color(vm, (37, 182, 63))
        vm.key("ctrl", "t")
        time.sleep(.6)
        address(vm, site + "/")
        color(vm, (222, 139, 35))
        address(vm, other + "/")
        color(vm, (40, 108, 220))
        vm.key("ctrl", "w")
        color(vm, (37, 182, 63))
        vm.key("alt", "f4")
        wait_app(vm, "browser", False)
        time.sleep(.45)
        open_url(vm, site + "/")
        color(vm, (222, 139, 35))
        power_off(vm)
