"""The PC launcher accepts only fixed client IDs and never runs guest code."""
import os
from pathlib import Path
import socket
import subprocess
import unittest
from unittest import mock

from common import ToolTest
import pcapps as pc


class DesktopTest(ToolTest):
    def setUp(self):
        super().setUp()
        self.home = Path(self.path("host"))
        self.env = {key: str(self.home / key) for key in ("APPDATA", "LOCALAPPDATA", "ProgramFiles(x86)")}
        self.paths = {}
        for i, (_, choices) in enumerate(pc.CLIENTS[:4]):
            root, relative = choices[0]
            path = Path(self.env[root]) / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch()
            self.paths[i] = path
        env = mock.patch.dict(os.environ, self.env, clear=True)
        env.start()
        self.addCleanup(env.stop)
        self.server = pc.AppDriver()
        self.addCleanup(self.server.stop)

    def send(self, data):
        with socket.create_connection(self.server.server_address, timeout=3) as client:
            client.sendall(data[:12])
            client.sendall(data[12:])
            client.shutdown(socket.SHUT_WR)
            return client.makefile("rb").read()

    def request(self, op, index=0):
        raw = self.send(self.server.hello + bytes((op, index)))
        self.assertEqual(len(raw), pc.RESPONSE.size)
        magic, result, mask, flags, version = pc.RESPONSE.unpack(raw)
        self.assertEqual(magic, b"PCA1")
        return result, mask, flags, version.rstrip(b"\0")

    @mock.patch("pcapps.subprocess.Popen")
    def test_discovery_does_not_start_clients(self, popen):
        self.assertEqual(pc.discover(self.env), self.paths)
        self.assertEqual(pc.discover({"APPDATA": "."}), {})
        self.assertEqual(self.request(pc.LIST), (pc.READY, 15, 0, b""))
        self.assertEqual(self.request(pc.OPEN, 5)[0], pc.MISSING)
        self.paths[2].unlink()
        self.assertEqual(self.request(pc.LIST)[1], 11)
        popen.assert_not_called()

    @mock.patch("pcapps.subprocess.Popen")
    def test_auth_and_shape(self, popen):
        hello = self.server.hello
        for packet in (hello[:-1], hello + b"\1", b"WRNG" + hello[4:] + b"\1\0",
                       b"PCA1" + b"x" * 32 + b"\1\0", hello + b"\3\1", hello + b"\1\xff", hello + b"\0\1"):
            self.assertEqual(self.send(packet), b"")
        self.assertEqual(self.server.server_address[0], "127.0.0.1")
        self.assertEqual(len(hello), 36)
        popen.assert_not_called()

    @mock.patch("pcapps.subprocess.Popen")
    def test_snapshot_and_background_vm(self, popen):
        self.assertEqual(self.request(pc.OPEN, 0)[0], pc.INACTIVE)
        self.server.desktop.read_only = True
        with mock.patch("pcapps.foreground", return_value=True):
            self.assertEqual(self.request(pc.OPEN, 0), (pc.READ_ONLY, 15, 1, b""))
            self.assertEqual(self.request(pc.VERSION, 1)[0], pc.NO_VERSION)
        popen.assert_not_called()

    @mock.patch("pcapps.foreground", return_value=True)
    @mock.patch("pcapps.subprocess.Popen")
    def test_fixed_launch_and_rate_limit(self, popen, _):
        popen.return_value.poll.return_value = None
        for index in (0, 2, 3):
            self.server.desktop.next_start = 0
            self.assertEqual(self.request(pc.OPEN, index)[0], pc.STARTED)
            path = self.paths[index]
            popen.assert_called_once_with([str(path)], cwd=path.parent, creationflags=0, close_fds=True)
            self.assertEqual(self.request(pc.OPEN, index)[0], pc.BUSY)
            popen.reset_mock()
        self.server.desktop.next_start = 0
        popen.side_effect = OSError("Not available")
        self.assertEqual(self.request(pc.OPEN, 0)[0], pc.FAILED)

    @mock.patch("pcapps.foreground", return_value=True)
    def test_codex_console_and_version(self, _):
        path = str(self.paths[1])
        with mock.patch.object(subprocess, "CREATE_NEW_CONSOLE", 16, create=True), \
                mock.patch.object(Path, "home", return_value=self.home), \
                mock.patch.object(subprocess, "Popen") as popen:
            popen.return_value.poll.return_value = None
            self.assertEqual(self.request(pc.OPEN, 1)[0], pc.STARTED)
            directory = self.home / "MiniOS Projects"
            popen.assert_called_once_with([path], cwd=directory, creationflags=16, close_fds=True)
            self.assertTrue(directory.is_dir())
        with mock.patch.object(subprocess, "CREATE_NO_WINDOW", 8, create=True), \
                mock.patch.object(subprocess, "run") as run:
            run.return_value.returncode = 0
            run.return_value.stdout = b"unrelated verbose output\n"
            self.assertEqual(self.request(pc.VERSION, 1)[0], pc.NO_VERSION)
            run.return_value.stdout = b"codex-cli 0.162.1\r\n"
            self.assertEqual(self.request(pc.VERSION, 1)[3], b"0.162.1")
            self.assertEqual(self.request(pc.VERSION, 1)[3], b"0.162.1")
            self.assertEqual(run.call_count, 2)
            self.assertEqual(run.call_args.args, ([path, "--version"],))


if __name__ == "__main__":
    unittest.main()
