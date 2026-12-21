# The Luma window server

`services/windowserver` owns the display and the input devices, composites the
windows of all programs and decides where they are, which one has the keyboard
and what the pointer does.  Clients speak the protocol of
[`include/luma/protocol.h`](../include/luma/protocol.h) over a Unix socket; the
desktop shell is a client with more rights.

    windowserver                                    /dev/fb0 and /dev/input
    windowserver --headless 1280x800 [--socket PATH] [--tokens PATH]
                 [--control PATH] [--manual-clock]  a picture in memory, for tests

## 1. Testing against it

The same server runs natively on the build machine, headless:

```sh
make -f tests/host/windowserver/native.mk       # build/host/native/windowserver, luma-demo
make -C tests/host SUITE=windowserver           # protocol and compositor tests (ASan, UBSan)
python3 tests/host/windowserver/scenarios.py    # scenarios with screenshots in tests/out/luma
```

### From Python: `tests/harness/luma.py`

```python
from tests.harness import luma

with luma.Server(size=(1280, 800)) as server:      # builds the server when needed
    server.demo("desktop", token="shell")           # wallpaper, menu bar, dock
    app = server.spawn(["build/host/native/myapp"]) # gets LUMA_DISPLAY, MINIOS_ROOT, HOME
    w = server.wait_window(title="My window")
    server.click(w.x + 40, w.y + 80)
    server.type("hello\n")
    server.chord("ctrl", "s")
    server.drag((w.x + 200, w.y + 15), (30, 200))   # move it by its title bar
    server.wait_idle()
    server.screenshot("tests/out/my.png")
    assert luma.Image("tests/out/my.png").pixel(10, 10) == (244, 243, 240)
```

`Server` creates a private directory that plays the MiniOS root: `MINIOS_ROOT`
(with `/System/Library` linked to `assets/dist`), `HOME`, sockets and the tokens
file.  `server.environment(token)` gives the environment for a client;
`token` is `None`, `"shell"`, `"login"` or `"capture"` and becomes `LUMA_TOKEN`.
`Server(manual_clock=True)` freezes time: it only moves through `advance(ms)`
and `wait_idle()`, so animations can be stepped and compared exactly.
`Server(prefs={"appearance": {"mode": "dark"}})` writes preferences first;
`server.pref("input", "layouts", "us,ua")` changes them live.

### The control socket

`--control PATH` opens an `AF_UNIX` stream socket (mode 0600).  One command per
line; the answer is one line, `ok`, `ok <data>` or `error <reason>`.

| Command | Effect |
|---|---|
| `move X Y` | pointer to a screen position |
| `rel DX DY` | relative movement in device units (goes through acceleration) |
| `down [B]`, `up [B]` | press or release a button: 1 left, 2 right, 3 middle, 4, 5 (or `left` `right` `middle`) |
| `click [B [COUNT]]` | press and release, COUNT times (2 = double click) |
| `scroll V [H]` | wheel clicks; positive V = away from the user |
| `key NAME [down\|up]` | a key; without a direction press and release.  Names: `a` `1` `enter` `esc` `tab` `space` `backspace` `delete` `left` `right` `up` `down` `home` `end` `pageup` `pagedown` `f1`..`f12` `shift` `ctrl` `alt` `altgr` `super` `capslock` `minus` `equal` `comma` `dot` `slash` `semicolon` `apostrophe` `grave` `backslash` `leftbrace` `rightbrace` ... or `#CODE` |
| `type TEXT` | the text as key presses in the active layout; `\n` is Enter, `\t` Tab |
| `screenshot FILE.png [nocursor]` | the screen as it is now |
| `windows` | JSON list, top first: `id` (global), `local`, `client`, `pid`, `app`, `title`, `kind`, `state` (`focused` `minimized` `zoomed` `fullscreen` `snapped` `resizing` `visible` `blocked` `shown` `unmapped`), `rect` `[x, y, w, h]`, `order`, `workspace` |
| `wait-idle [MS]` | answers when nothing is pending (damage, animations, unanswered resizes, unsent events) or `error timeout`.  With a manual clock it runs virtual time forward by up to MS |
| `time manual`, `advance MS` | freeze the clock; let it run for MS milliseconds (timers and frames happen on the way) |
| `state` | JSON: `focus`, `workspace`, `workspaces`, `layout`, `locked`, `overview`, `quality`, `dark`, `clients`, `cursor`, `caps` |
| `screen` | `W H` and the work area `X Y W H` |
| `pointer` | `X Y CURSOR` |
| `stats [reset]` | JSON with the composition times of the frames since the last reset: `frames` `mean_ms` `median_ms` `p95_ms` `max_ms` `last_area` |
| `verify` | composes everything again from scratch; `error` if the screen differs from what incremental updates produced |
| `mode W H` | change the size of the screen (as a display mode change) |
| `pref DOMAIN KEY VALUE` | set a preference of `appearance`, `input`, `display` or `desktop` |
| `quit` | leave |
