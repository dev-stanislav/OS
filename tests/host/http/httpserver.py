#!/usr/bin/env python3
"""HTTP and HTTPS servers for tests/host/http and tests/test_network.py:
httpserver.py DIRECTORY

Prints "name port" lines, then "ready"; ends when standard input is closed."""
import gzip
import hashlib
import http.server
import os
import socket
import ssl
import sys
import threading
import time
import urllib.parse
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tls"))
import certs  # noqa: E402

DIRECTORY = sys.argv[1]
TEXT = "".join("Line %d: the quick brown fox jumps over the lazy dog.\n" % i for i in range(4000)).encode()
FILE = b"".join(hashlib.sha256(b"%d" % i).digest() for i in range(20000))        # 640000 bytes
OK = b"HTTP/1.1 200 OK\r\n"
RAW = {
    "empty": b"",
    "garbage": b"\x00\x01\x02 what is this\r\n\r\n",
    "ssh": b"SSH-2.0-OpenSSH_9.6\r\n",
    "status": b"HTTP/1.1 2x0 OK\r\n\r\n",
    "status-low": b"HTTP/1.1 099 Low\r\nContent-Length: 0\r\n\r\n",
    "http2": b"HTTP/2 200\r\n\r\n",
    "short-head": OK + b"Content-Le",
    "name": OK + b"Bad Name: x\r\n\r\n",
    "no-colon": OK + b"nonsense\r\n\r\n",
    "nul": OK + b"X: a\x00b\r\n\r\n",
    "fold-first": OK + b" x\r\n\r\n",
    "fold": OK + b"X-Long: one\r\n  two\r\nContent-Length: 2\r\n\r\nok",
    "bare-lf": b"HTTP/1.1 200 OK\nContent-Length: 2\n\nok",
    "no-reason": b"HTTP/1.1 200\r\nContent-Length: 2\r\n\r\nok",
    "huge-line": OK + b"X: " + b"a" * 100000 + b"\r\n\r\n",
    "many": OK + b"X: a\r\n" * 5000 + b"\r\n",
    "large-head": OK + (b"X: " + b"a" * 60000 + b"\r\n") * 6 + b"\r\n",
    "length-text": OK + b"Content-Length: ten\r\n\r\nok",
    "length-minus": OK + b"Content-Length: -1\r\n\r\nok",
    "length-overflow": OK + b"Content-Length: 18446744073709551617\r\n\r\nok",
    "length-differs": OK + b"Content-Length: 2\r\nContent-Length: 3\r\n\r\nokk",
    "length-list": OK + b"Content-Length: 2, 2\r\n\r\nok",
    "length-huge": OK + b"Content-Length: 18000000000000000000\r\n\r\nok",
    "truncated": OK + b"Content-Length: 10\r\n\r\nhello",
    "te-gzip": OK + b"Transfer-Encoding: gzip, chunked\r\n\r\n0\r\n\r\n",
    "te-both": OK + b"Content-Length: 100\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nok\r\n0\r\n\r\n",
    "chunk-ext": OK + b"Transfer-Encoding: chunked\r\n\r\n2;a=b\r\nok\r\n0;x\r\nTrailer: 1\r\n\r\n",
    "chunk-size": OK + b"Transfer-Encoding: chunked\r\n\r\nxyz\r\nok\r\n0\r\n\r\n",
    "chunk-empty": OK + b"Transfer-Encoding: chunked\r\n\r\n\r\nok\r\n0\r\n\r\n",
    "chunk-minus": OK + b"Transfer-Encoding: chunked\r\n\r\n-2\r\nok\r\n0\r\n\r\n",
    "chunk-overflow": OK + b"Transfer-Encoding: chunked\r\n\r\n10000000000000002\r\nok\r\n0\r\n\r\n",
    "chunk-large": OK + b"Transfer-Encoding: chunked\r\n\r\nffffffffffffffff\r\nok\r\n0\r\n\r\n",
    "chunk-end": OK + b"Transfer-Encoding: chunked\r\n\r\n2\r\nokXX\r\n0\r\n\r\n",
    "chunk-cut": OK + b"Transfer-Encoding: chunked\r\n\r\n5\r\nhel",
    "chunk-no-last": OK + b"Transfer-Encoding: chunked\r\n\r\n2\r\nok\r\n",
    "until-close": OK + b"\r\nuntil the end",
    "continue": b"HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 103 Early Hints\r\nLink: x\r\n\r\n" + OK + b"Content-Length: 2\r\n\r\nok",
    "endless-100": b"HTTP/1.1 100 Continue\r\n\r\n" * 20,
    "switch": b"HTTP/1.1 101 Switching Protocols\r\n\r\n",
    "location-bad": b"HTTP/1.1 302 Found\r\nLocation: http://\r\nContent-Length: 0\r\n\r\n",
    "location-ftp": b"HTTP/1.1 302 Found\r\nLocation: ftp://localhost/x\r\nContent-Length: 0\r\n\r\n",
    "no-location": b"HTTP/1.1 302 Found\r\nContent-Length: 2\r\n\r\nok",
    "no-body": b"HTTP/1.1 304 Not Modified\r\nContent-Length: 100\r\n\r\n",
}
seen = {}


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    disable_nagle_algorithm = True

    def log_message(self, *args):
        pass

    def reply(self, body, status=200, headers=(), length=True):
        self.send_response(status)
        for name, value in headers:
            self.send_header(name, value)
        if length:
            self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def chunks(self, parts):
        for part in parts:
            self.wfile.write(b"%x\r\n%s\r\n" % (len(part), part))
            self.wfile.flush()
        self.wfile.write(b"0\r\nX-Trailer: yes\r\n\r\n")

    def ranged(self, path, tag, data=FILE, cut=None, resume=True):
        """A file with range support; `cut` breaks the connection after so many bytes."""
        start, status = 0, 200
        headers = [("ETag", tag)] if resume else []
        value = self.headers.get("Range")
        seen.setdefault("ranges", []).append(value or "-")
        if value and resume and self.headers.get("If-Range") == tag:
            start, status = int(value[6:].split("-")[0]), 206
            headers.append(("Content-Range", "bytes %d-%d/%d" % (start, len(data) - 1, len(data))))
        self.send_response(status)
        for name, text in headers + [("Content-Length", str(len(data) - start))]:
            self.send_header(name, text)
        self.end_headers()
        if cut and start + cut < len(data):
            self.wfile.write(data[start:start + cut])
            self.close_connection = True
        else:
            self.wfile.write(data[start:])

    def do_GET(self):
        url = urllib.parse.urlsplit(self.path)
        query = urllib.parse.parse_qs(url.query, keep_blank_values=True)
        parts = url.path.strip("/").split("/")
        name = parts[0]
        count = seen[url.path] = seen.get(url.path, 0) + 1
        size = int(self.headers.get("Content-Length") or 0)
        if name == "early":                     # answers without reading the request
            self.close_connection = True
            return self.reply(b"too much", 413, [("Connection", "close")])
        body = self.rfile.read(size)
        if name == "hello":
            self.reply(b"Hello, world!\n", headers=[("Content-Type", "text/plain; charset=UTF-8")])
        elif name == "echo":
            text = "%s %s\n%s\n" % (self.command, self.path, "".join("%s: %s\n" % h for h in self.headers.items()))
            self.reply(text.encode() + body)
        elif name == "text":
            self.reply(TEXT)
        elif name == "big":                     # for the tests in QEMU
            self.reply(FILE * 13)
        elif name == "ca.pem":
            with open(os.path.join(DIRECTORY, "System/Library/Certificates/ca.pem"), "rb") as file:
                self.reply(file.read())
        elif name == "file":
            self.ranged(url.path, '"v1"')
        elif name == "status":
            self.reply(b"status page", int(parts[1]))
        elif name == "redirect":                # /redirect/CODE/COUNT
            left = int(parts[2])
            target = "/redirect/%s/%d" % (parts[1], left - 1) if left > 1 else "../../echo"
            self.reply(b"moved", int(parts[1]), [("Location", target)])
        elif name == "to":
            self.reply(b"moved", int(query.get("code", ["302"])[0]), [("Location", query["url"][0])])
        elif name == "peer":                    # identifies the connection
            self.reply(b"%d" % self.client_address[1], headers=[("Keep-Alive", v) for v in query.get("ka", [])])
        elif name == "chunked":
            self.send_response(200)
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            self.chunks([TEXT[i:i + 1777] for i in range(0, len(TEXT), 1777)])
        elif name in ("gzip", "zlib", "deflate", "two", "bad", "short", "br", "fixed", "stored", "bomb"):
            raw = zlib.compressobj(9, zlib.DEFLATED, -15)
            fixed = zlib.compressobj(9, zlib.DEFLATED, 31, 9, zlib.Z_FIXED)
            data = {"gzip": gzip.compress(TEXT), "zlib": zlib.compress(TEXT), "br": b"unknown",
                    "deflate": raw.compress(TEXT) + raw.flush(), "fixed": fixed.compress(TEXT) + fixed.flush(),
                    "stored": gzip.compress(TEXT, 0), "bomb": gzip.compress(bytes(3000000)),
                    "two": gzip.compress(TEXT[:1000]) + gzip.compress(TEXT[1000:]),
                    "bad": gzip.compress(TEXT)[:-8] + b"12345678", "short": gzip.compress(TEXT)[:-100]}[name]
            coding = name if name == "br" else "deflate" if name in ("zlib", "deflate") else "gzip"
            self.send_response(200)
            self.send_header("Content-Encoding", coding)
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            self.chunks([data[i:i + 500] for i in range(0, len(data), 500)])
        elif name == "set":                     # /set?c=COOKIE&c=COOKIE
            self.reply(b"set", headers=[("Set-Cookie", c) for c in query["c"]])
        elif name == "cookies":
            self.reply((self.headers.get("Cookie") or "-").encode())
        elif name == "drops":                   # closes without saying so
            self.reply(b"%d" % count)
            self.close_connection = True
        elif name == "slow":
            time.sleep(20)
        elif name == "drip":
            self.send_response(200)
            self.send_header("Content-Length", "10")
            self.end_headers()
            for _ in range(10):
                self.wfile.write(b".")
                self.wfile.flush()
                time.sleep(0.1)
        elif name == "stall":
            self.send_response(200)
            self.send_header("Content-Length", "100")
            self.end_headers()
            self.wfile.write(b"some")
            self.wfile.flush()
            time.sleep(20)
        elif name == "flaky":                   # breaks off again and again, can resume
            self.ranged(url.path, '"v1"', cut=250000)
        elif name == "flaky-plain":             # breaks off once, can not resume
            self.ranged(url.path, "", cut=250000 if count == 1 else None, resume=False)
        elif name == "flaky-changed":           # another file after the first attempt
            self.ranged(url.path, '"v%d"' % count, FILE if count == 1 else FILE[::-1], 250000 if count == 1 else None)
        elif name == "flaky-liar":              # resumes at the wrong place
            if self.headers.get("Range"):
                self.reply(b"x" * 10, 206, [("Content-Range", "bytes 0-9/10")])
            else:
                self.ranged(url.path, '"v1"', cut=250000 if count == 1 else None)
        elif name == "hopeless":
            self.ranged(url.path, "", cut=10, resume=False)
        elif name == "ranges":
            self.reply(" ".join(seen.pop("ranges", [])).encode())
        else:
            self.reply(b"nothing here", 404)
    do_HEAD = do_POST = do_PUT = do_DELETE = do_GET


def serve_http(name, certificate=None):
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler, bind_and_activate=True)
    server.daemon_threads = True
    server.handle_error = lambda *args: None
    if certificate:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(os.path.join(DIRECTORY, certificate + ".pem"))
        server.socket = ctx.wrap_socket(server.socket, server_side=True, do_handshake_on_connect=False)
    print(name, server.server_address[1])
    threading.Thread(target=server.serve_forever, daemon=True).start()


def serve_raw():
    listener = socket.create_server(("127.0.0.1", 0), backlog=64)
    print("raw", listener.getsockname()[1])

    def one(conn):
        with conn:
            request = b""
            while b"\r\n\r\n" not in request:
                data = conn.recv(4096)
                if not data:
                    return
                request += data
            name = request.split()[1].decode()[1:].split("?")[0]
            if name in RAW:
                conn.sendall(RAW[name])
            elif name == "slow-head":
                for c in OK + b"Content-Length: 2\r\n\r\nok":
                    conn.sendall(bytes([c]))
                    time.sleep(0.005)
            conn.shutdown(socket.SHUT_WR)
            conn.settimeout(5)
            while conn.recv(4096):
                pass

    def safely(conn):
        try:
            one(conn)
        except OSError:
            pass

    def loop():
        while True:
            conn, _ = listener.accept()
            threading.Thread(target=safely, args=(conn,), daemon=True).start()
    threading.Thread(target=loop, daemon=True).start()


def main():
    certs.create(DIRECTORY, ["good", "expired"])
    with open(os.path.join(DIRECTORY, "text"), "wb") as file:
        file.write(TEXT)
    with open(os.path.join(DIRECTORY, "file"), "wb") as file:
        file.write(FILE)
    serve_http("http")
    serve_http("https", "good")
    serve_http("https-expired", "expired")
    serve_raw()
    with socket.create_server(("127.0.0.1", 0)) as closed:
        print("closed", closed.getsockname()[1])
    print("ready", flush=True)
    sys.stdin.read()


if __name__ == "__main__":
    main()
