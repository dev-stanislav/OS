"""HTTP and HTTPS from inside MiniOS: curl against servers on this machine.

QEMU's user network shows the host's loopback interface as 10.0.2.2, so the
servers of the native tests (tests/host/http/httpserver.py) can be used as they
are.  Nothing here needs the Internet.
"""
import contextlib
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import time

from tests.harness.qemu import VMError

KIND = "boot"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROMPT = r"[#$] $"
HOST = "10.0.2.2"
STORE = "/System/Library/Certificates/ca.pem"


class Servers:
    """The Python test servers with their temporary certificates."""

    def __enter__(self):
        self.directory = tempfile.mkdtemp(prefix="minios-net-")
        script = os.path.join(ROOT, "tests", "host", "http", "httpserver.py")
        self.process = subprocess.Popen([sys.executable, "-B", script, self.directory], text=True,
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.ports = {}
        for line in self.process.stdout:
            if line.strip() == "ready":
                return self
            name, port = line.split()
            self.ports[name] = int(port)
        self.__exit__(None, None, None)
        raise VMError("the HTTP test servers did not start (is openssl installed?)")

    def __exit__(self, *exception):
        self.process.stdin.close()
        try:
            self.process.wait(5)
        except subprocess.TimeoutExpired:
            self.process.kill()
        shutil.rmtree(self.directory, ignore_errors=True)

    def url(self, server, path):
        scheme = "https" if server.startswith("https") else "http"
        return "%s://%s:%d%s" % (scheme, HOST, self.ports[server], path)

    def file(self, name):
        with open(os.path.join(self.directory, name), "rb") as file:
            return file.read()


def curl(vm, arguments, code=0, timeout=60):
    """Run curl in the guest, check its exit code, return its output."""
    text = vm.run("curl %s; echo \"[code=$?]\"" % arguments, timeout)
    output, found, rest = text.rpartition("[code=")
    assert found, "no exit code in: " + text
    assert rest.startswith("%d]" % code), "curl %s: expected exit code %d, got %s" % (arguments, code, text)
    return output


@contextlib.contextmanager
def machine(context, name, servers):
    """A live system with a working network."""
    with context.vm(name, initrd=context.initrd, cmdline="console=ttyS0", memory=512) as vm:
        vm.wait_serial(PROMPT, 90)
        vm.run("PS1='# '")
        deadline = time.monotonic() + 60        # DHCP takes a moment
        while "Hello, world!" not in vm.run("curl -s -m 5 " + servers.url("http", "/hello"), 30):
            if time.monotonic() > deadline:
                raise VMError("the guest does not reach the server on the host")
            time.sleep(1)
        yield vm


def test_http(context):
    with Servers() as servers, machine(context, "network-http", servers) as vm:
        url = lambda path: servers.url("http", path)        # noqa: E731
        output = curl(vm, "-i " + url("/hello"))
        assert "HTTP/1.1 200 OK" in output and "Hello, world!" in output, output
        assert "HTTP/1.1 200 OK" in curl(vm, "-sI " + url("/hello"))
        assert "moved" in curl(vm, "-s " + url("/redirect/302/2"))
        output = curl(vm, "-sL " + url("/redirect/302/2"))
        assert "GET /echo" in output and "User-Agent: MiniOS/" in output, output
        output = curl(vm, "-s -d name=value -H 'X-Test: 42' " + url("/echo"))
        assert "POST /echo" in output and "X-Test: 42" in output and "name=value" in output, output
        # Errors and their exit codes
        curl(vm, "-sf " + url("/status/404"), 22)
        # Windows user networking can silently drop the SYN to a closed
        # host port. Test ECONNREFUSED on the guest loopback in that case.
        closed = servers.url("closed", "/")
        if os.name == "nt":
            closed = closed.replace(HOST, "127.0.0.1")
        curl(vm, "-s " + closed, 7)
        curl(vm, "-s http://does-not-exist.invalid/", 6)
        curl(vm, "-s " + servers.url("raw", "/truncated"), 18)
        curl(vm, "-s " + servers.url("raw", "/garbage"), 8)
        curl(vm, "-s --max-time 2 " + url("/slow"), 28)
        assert "unknown" in curl(vm, "--insecure " + url("/hello"), 2)


def test_download(context):
    """8 MB must arrive unchanged; then many short connections."""
    with Servers() as servers, machine(context, "network-download", servers) as vm:
        expected = hashlib.sha256(servers.file("file") * 13).hexdigest()
        curl(vm, "-o /Temporary/big " + servers.url("http", "/big"), timeout=180)
        assert expected in vm.run("sha256sum /Temporary/big", 60)
        vm.run("rm /Temporary/big")
        output = vm.run("i=0; while [ $i -lt 40 ]; do curl -s %s || echo broken; i=$((i+1)); done"
                        % servers.url("http", "/hello"), 120)
        assert output.count("Hello, world!") == 40 and "broken" not in output, output


def test_https(context):
    """Certificates are checked, and a store with the right authority works."""
    with Servers() as servers, machine(context, "network-https", servers) as vm:
        good = servers.url("https", "/hello")
        # The test authority is not one of Mozilla's.
        output = curl(vm, good, 60)
        assert "unknown authority" in output, output
        curl(vm, "-o %s %s" % (STORE, servers.url("http", "/ca.pem")))
        output = curl(vm, "-v " + good)
        assert "Hello, world!" in output and "TLS 1.2, ECDHE-" in output, output
        assert "expired" in curl(vm, servers.url("https-expired", "/hello"), 60)
        curl(vm, "-s https://%s:%d/" % (HOST, servers.ports["http"]), 35)
        # Refused: from an encrypted to an unencrypted page
        curl(vm, "-sL '%s'" % servers.url("https", "/to?url=" + servers.url("http", "/hello")), 47)
        expected = hashlib.sha256(servers.file("file") * 13).hexdigest()
        curl(vm, "-so /Temporary/big " + servers.url("https", "/big"), timeout=240)
        assert expected in vm.run("sha256sum /Temporary/big", 60)
