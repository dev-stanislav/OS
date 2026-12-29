"""Launch an installed Windows client next to the foreground MiniOS VM.

One fixed-size request per connection. The guest cannot supply an executable,
a path, a URL, arguments, environment, or any text to type into a client.
The server has no access to the client's windows, messages or login data.
"""

import ctypes
import os
from pathlib import Path
import re
import secrets
import socketserver
import struct
import subprocess
import threading
import time

# Index order is part of the PCA1 protocol. Append only (one-byte installed mask).
CLIENTS = (
    ("telegram", (("APPDATA", "Telegram Desktop/Telegram.exe"),
                  ("LOCALAPPDATA", "Programs/Telegram Desktop/Telegram.exe"),
                  ("ProgramFiles", "Telegram Desktop/Telegram.exe"))),
    ("codex", (("LOCALAPPDATA", "Programs/OpenAI/Codex/bin/codex.exe"),
               ("ProgramFiles", "OpenAI/Codex/bin/codex.exe"))),
    ("steam", (("ProgramFiles(x86)", "Steam/steam.exe"), ("ProgramFiles", "Steam/steam.exe"))),
    ("code", (("LOCALAPPDATA", "Programs/Microsoft VS Code/Code.exe"),
              ("ProgramFiles", "Microsoft VS Code/Code.exe"))),
    ("firefox", (("ProgramFiles", "Mozilla Firefox/firefox.exe"),
                 ("ProgramFiles(x86)", "Mozilla Firefox/firefox.exe"))),
    ("edge", (("ProgramFiles(x86)", "Microsoft/Edge/Application/msedge.exe"),
              ("ProgramFiles", "Microsoft/Edge/Application/msedge.exe"))),
)
LIST, OPEN, VERSION = range(3)
READY, STARTED, MISSING, INACTIVE, BUSY, FAILED, READ_ONLY, NO_VERSION = range(8)
RESPONSE = struct.Struct("<4sBBH32s")


def discover(env):
    paths = {}
    for i, (_, locations) in enumerate(CLIENTS):
        for root, relative in locations:
            parent = Path(env.get(root, ""))
            if not parent.is_absolute():
                continue
            path = parent / relative
            if path.is_file():
                paths[i] = path
                break
    return paths


def foreground(pid):
    if not pid or os.name != "nt":
        return False
    user = ctypes.WinDLL("user32")
    user.GetForegroundWindow.restype = ctypes.c_void_p
    window = user.GetForegroundWindow()
    if not window:
        return False
    owner = ctypes.c_ulong()
    user.GetWindowThreadProcessId(ctypes.c_void_p(window), ctypes.byref(owner))
    return owner.value == pid


def file_version(path):
    """Read the fixed version resource, without starting the application."""
    if os.name != "nt":
        return ""
    api = ctypes.WinDLL("version")
    name = str(path)
    size = api.GetFileVersionInfoSizeW(name, None)
    if not 0 < size <= 1024 * 1024:
        return ""
    data = ctypes.create_string_buffer(size)
    if not api.GetFileVersionInfoW(name, 0, size, data):
        return ""
    address, length = ctypes.c_void_p(), ctypes.c_uint()
    if not api.VerQueryValueW(data, "\\", ctypes.byref(address), ctypes.byref(length)):
        return ""
    if not address.value or length.value < 16:
        return ""
    offset = address.value - ctypes.addressof(data)
    if not 0 <= offset <= size - 16:
        return ""
    signature, _, hi, lo = struct.unpack_from("<4I", data, offset)
    if signature != 0xfeef04bd or not (hi or lo):
        return ""
    return f"{hi >> 16}.{hi & 65535}.{lo >> 16}.{lo & 65535}"


class Desktop:
    def __init__(self, read_only=False):
        self.pid = None
        self.read_only = read_only
        self.children = []
        self.next_start = 0
        self.cli_version = None

    def version(self, index, path):
        if CLIENTS[index][0] != "codex":
            return file_version(path)
        # Never probe the CLI during discovery, in a background VM or a launcher check.
        if self.read_only or not foreground(self.pid):
            return ""
        if self.cli_version is None:
            result = subprocess.run([str(path), "--version"], cwd=path.parent, timeout=4,
                                    stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                    stderr=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW)
            match = re.fullmatch(rb"codex-cli ([0-9][0-9A-Za-z.+-]{0,30})", result.stdout.strip())
            if not result.returncode and match:
                self.cli_version = match[1].decode("ascii")
        return self.cli_version or ""

    def start(self, index, path):
        if self.read_only:
            return READ_ONLY
        if not foreground(self.pid):
            return INACTIVE
        now = time.monotonic()
        self.children = [child for child in self.children if child.poll() is None]
        if now < self.next_start or len(self.children) >= 16:
            return BUSY
        self.next_start = now + 1
        flags = 0
        directory = path.parent
        if CLIENTS[index][0] == "codex":
            # A real interactive console with ordinary CLI permissions. Never
            # attach the console or the user's project tree to the guest.
            directory = Path.home() / "MiniOS Projects"
            directory.mkdir(exist_ok=True)
            flags = subprocess.CREATE_NEW_CONSOLE
        child = subprocess.Popen([str(path)], cwd=directory, creationflags=flags, close_fds=True)
        self.children.append(child)
        return STARTED if child.poll() in (None, 0) else FAILED

    def dispatch(self, op, index):
        paths = discover(os.environ)
        mask = sum(1 << i for i in paths)
        code, version = READY, ""
        try:
            if op != LIST:
                if index not in paths:
                    code = MISSING
                elif op == OPEN:
                    code = self.start(index, paths[index])
                elif op == VERSION:
                    version = self.version(index, paths[index])
                    if not version:
                        code = NO_VERSION
        except (OSError, subprocess.SubprocessError):
            code = FAILED
        return RESPONSE.pack(b"PCA1", code, mask, int(self.read_only), version.encode("ascii"))


class Request(socketserver.BaseRequestHandler):
    def handle(self):
        self.request.settimeout(1)
        try:
            data = bytearray()
            while len(data) < 38:
                chunk = self.request.recv(38 - len(data))
                if not chunk:
                    return
                data.extend(chunk)
            if not secrets.compare_digest(data[:36], self.server.hello):
                return
            op, index = data[36:]
            if op not in (LIST, OPEN, VERSION) or index >= len(CLIENTS) or (op == LIST and index):
                return
            self.request.sendall(self.server.desktop.dispatch(op, index))
        except OSError:
            pass


class AppDriver(socketserver.TCPServer):
    def __init__(self, read_only=False):
        self.desktop = Desktop(read_only)
        super().__init__(("127.0.0.1", 0), Request)
        key = secrets.token_hex(16)
        self.hello = b"PCA1" + key.encode("ascii")
        self.option = f"pcapps={self.server_address[1]},{key}"
        self.thread = threading.Thread(target=self.serve_forever, args=(0.1,), daemon=True)
        self.thread.start()

    def stop(self):
        self.desktop.pid = None
        self.shutdown()
        self.thread.join()
        self.server_close()
