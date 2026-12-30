"""One local listener and one active VM at a time per optional kit."""
from pathlib import Path
import secrets
import socket
import socketserver
import threading
import time


def read_exact(sock, size, timeout=3):
    data = bytearray()
    deadline = time.monotonic() + timeout
    while len(data) < size:
        if time.monotonic() > deadline:
            raise socket.timeout
        part = sock.recv(size - len(data))
        if not part:
            raise EOFError
        data.extend(part)
    return data


class LocalSession(socketserver.BaseRequestHandler):
    @staticmethod
    def listen(resources):
        listener = resources.enter_context(socket.socket())
        listener.bind(('127.0.0.1', 0))
        listener.listen(1)
        listener.settimeout(5)
        return listener

    @staticmethod
    def accept(resources, listener):
        stream = resources.enter_context(listener.accept()[0])
        listener.close()
        stream.settimeout(2)
        stream.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        return stream


class VMDriver(socketserver.ThreadingTCPServer):
    def __init__(self, handler, name, magic, emulator, kit, accelerated):
        self.kit, self.emulator = Path(kit), Path(emulator).resolve(strict=True)
        self.accelerated = accelerated
        self.slot = threading.Lock()
        self.clients = threading.BoundedSemaphore(4)
        self.stopping = threading.Event()
        super().__init__(('127.0.0.1', 0), handler)
        key = secrets.token_hex(16)
        self.hello = magic + key.encode('ascii')
        self.option = f'{name}={self.server_address[1]},{key}'
        self.thread = threading.Thread(target=self.serve_forever, args=(0.1,), daemon=True)
        self.thread.start()

    def verify_request(self, request, client_address):
        return not self.stopping.is_set() and self.clients.acquire(blocking=False)

    def process_request_thread(self, request, client_address):
        try:
            super().process_request_thread(request, client_address)
        finally:
            self.clients.release()

    def stop(self):
        self.stopping.set()
        self.shutdown()
        self.thread.join()
        self.server_close()
