#!/usr/bin/env python3
"""TLS servers for tests/host/tls: testserver.py DIRECTORY

Prints "name port" for every server, then "ready", and runs until its standard
input is closed.  After the handshake the servers obey simple commands."""
import os
import socket
import ssl
import subprocess
import sys
import threading
import time
import warnings

import certs

warnings.simplefilter("ignore", DeprecationWarning)
DIRECTORY = sys.argv[1]
SUITES = ["ECDHE-ECDSA-CHACHA20-POLY1305", "ECDHE-RSA-CHACHA20-POLY1305",
          "ECDHE-ECDSA-AES128-GCM-SHA256", "ECDHE-RSA-AES128-GCM-SHA256",
          "ECDHE-ECDSA-AES256-GCM-SHA384", "ECDHE-RSA-AES256-GCM-SHA384"]


def pattern(size):
    return (bytes(range(251)) * (size // 251 + 1))[:size]


def commands(conn):
    file = conn.makefile("rb")
    while True:
        words = file.readline().split()
        if not words:
            return
        if words[0] == b"ECHO":
            conn.sendall(file.read(int(words[1])))
        elif words[0] == b"SEND":
            conn.sendall(pattern(int(words[1])))
        elif words[0] == b"SNI":
            conn.sendall((conn.context_name or "-").encode() + b"\n")
        elif words[0] == b"BYE":            # orderly end: close_notify
            conn.sendall(b"last words")
            try:
                conn.unwrap()
            except (ssl.SSLError, OSError):
                pass
            return
        elif words[0] == b"CUT":            # the line goes dead
            conn.sendall(b"last wo")
            socket.socket(fileno=conn.detach()).close()
            return


def context(name, ciphers=None, only=None):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.set_ciphers(ciphers or "ALL:@SECLEVEL=0")
    ctx.load_cert_chain(os.path.join(DIRECTORY, name + ".pem"))
    if only:
        ctx.minimum_version = ctx.maximum_version = only
    ctx.sni_callback = lambda sock, server_name, _: setattr(sock, "context_name", server_name)
    return ctx


class Socket(ssl.SSLSocket):
    context_name = None


def serve(name, handler):
    listener = socket.create_server(("127.0.0.1", 0), backlog=64)
    print(name, listener.getsockname()[1])

    def one(conn):
        try:
            with conn:
                handler(conn)
        except (OSError, ValueError):       # includes ssl.SSLError
            pass

    def loop():
        while True:
            conn, _ = listener.accept()
            conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            threading.Thread(target=one, args=(conn,), daemon=True).start()
    threading.Thread(target=loop, daemon=True).start()


def serve_tls(name, ctx):
    ctx.sslsocket_class = Socket

    def handler(raw):
        raw.settimeout(20)
        with ctx.wrap_socket(raw, server_side=True) as conn:
            commands(conn)
    serve(name, handler)


def renegotiating_server():
    """openssl s_server; a connection to "reneg-now" makes it renegotiate."""
    with socket.create_server(("127.0.0.1", 0)) as probe:
        port = probe.getsockname()[1]
    process = subprocess.Popen(
        ["openssl", "s_server", "-accept", "127.0.0.1:%d" % port, "-tls1_2",
         "-cert", os.path.join(DIRECTORY, "good-ec.pem")],
        stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def trigger(conn):
        for text in (b"R\n", b"still here\n"):        # a command must be alone in a read
            process.stdin.write(text)
            process.stdin.flush()
            time.sleep(0.3)
    for _ in range(100):
        try:
            socket.create_connection(("127.0.0.1", port), 1).close()
            break
        except OSError:
            time.sleep(0.02)
    print("reneg", port)
    serve("reneg-now", trigger)
    return process


def main():
    certs.create(DIRECTORY)
    for name in certs.CERTIFICATES:
        serve_tls(name, context(name))
    for suite in SUITES:
        serve_tls(suite, context("good-ec" if "ECDSA" in suite else "good", suite))
    serve_tls("cbc", context("good", "ECDHE-RSA-AES128-SHA256:ECDHE-RSA-AES128-SHA"))
    serve_tls("rsa-kx", context("good", "AES128-GCM-SHA256"))
    serve_tls("tls13", context("good", only=ssl.TLSVersion.TLSv1_3))
    serve_tls("tls11", context("good", "ALL:@SECLEVEL=0", ssl.TLSVersion.TLSv1_1))
    serve("silent", lambda conn: time.sleep(20))
    serve("garbage", lambda conn: conn.sendall(os.urandom(4096)))
    serve("http", lambda conn: (conn.recv(4096), conn.sendall(b"HTTP/1.1 400 Bad Request\r\n\r\n")))
    serve("hangup", lambda conn: conn.recv(10))
    reneg = renegotiating_server()
    print("ready", flush=True)
    sys.stdin.read()
    reneg.kill()


if __name__ == "__main__":
    main()
