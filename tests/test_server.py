#!/usr/bin/env python3
"""Start the server and send it the requests the app sends, plus broken ones.

usage: test_server.py <wifiman-speedtest binary> [runner...]
A runner, such as qemu-aarch64, is put in front of the binary.
"""
import json
import os
import re
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest

BINARY, RUNNER = None, []


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Client:
    def __init__(self, port):
        self.s = socket.create_connection(("127.0.0.1", port), 10)
        self.f = self.s.makefile("rb")

    def send(self, data):
        self.s.sendall(data)

    def answer(self, body=True):
        line = self.f.readline()
        if not line:
            return None, {}, b""
        status, head = int(line.split()[1]), {}
        while (h := self.f.readline().strip()):
            k, v = h.decode().split(":", 1)
            head[k.lower()] = v.strip()
        return status, head, self.f.read(int(head.get("content-length", 0))) if body and status != 100 else b""

    def get(self, path, extra=""):
        self.send(f"GET {path} HTTP/1.1\r\nHost: x\r\nAccept-Encoding: identity\r\n{extra}\r\n".encode())
        return self.answer()

    def closed(self):
        try:
            return self.f.read(1) == b""
        except ConnectionResetError:
            return True

    def close(self):
        self.f.close()
        self.s.close()


class Server(unittest.TestCase):
    options = []

    def setUp(self):
        self.port = free_port()
        self.dir = tempfile.TemporaryDirectory()
        self.status_file = os.path.join(self.dir.name, "status.json")
        self.p = subprocess.Popen(RUNNER + [BINARY, "-a", "127.0.0.1", "-p", str(self.port),
                                            "-s", self.status_file, *self.options],
                                  stderr=subprocess.PIPE, text=True)
        self.assertIn("ready on port", self.p.stderr.readline())
        self.clients = []

    def tearDown(self):
        for c in self.clients:
            c.close()
        self.p.send_signal(signal.SIGTERM)
        self.assertEqual(self.p.wait(10), 0)
        err = self.p.stderr.read()
        self.p.stderr.close()
        self.dir.cleanup()
        self.assertNotRegex(err, "Sanitizer|runtime error")

    def client(self):
        self.clients.append(Client(self.port))
        return self.clients[-1]

    def status(self):
        with open(self.status_file) as f:
            return json.load(f)


class Requests(Server):
    def test_detection(self):
        status, head, body = self.client().get("/hello")
        self.assertEqual((status, head["content-type"]), (200, "application/json"))
        self.assertTrue(json.loads(body)["version"])

    def test_ping(self):
        c = self.client()
        for _ in range(20):     # one connection, as the app does it
            self.assertEqual(json.loads(c.get("/ping")[2]), {"pong": True})

    def test_download_sizes(self):
        c = self.client()
        for n in (0, 1, 1000, 512 * 1024, 1024 * 1024, 3 * 1024 * 1024 + 7):
            status, head, body = c.get(f"/download?size={n}")
            self.assertEqual((status, len(body)), (200, n))
            self.assertEqual(head["content-type"], "application/octet-stream")
            self.assertEqual(head["cache-control"], "no-cache")

    def test_paths_of_the_app(self):
        c = self.client()
        status, head, body = c.get("/speedtest/lan/download?size=100000")
        self.assertEqual((status, len(body)), (200, 100000))
        self.assertEqual(json.loads(c.get("/speedtest/lan/ping")[2]), {"pong": True})
        c.send(b"POST /speedtest/lan/upload HTTP/1.1\r\nContent-Length: 5\r\n\r\nhello")
        self.assertEqual(c.answer()[0], 200)
        for path in ("/speedtest/lan", "/speedtest/lan/", "/speedtest/landownload?size=1", "/speedtest/download?size=1"):
            self.assertEqual(self.client().get(path)[0], 404, path)

    def test_download_is_not_compressible(self):
        import zlib
        body = self.client().get("/download?size=1048576")[2]
        self.assertGreater(len(zlib.compress(body)), 1000000)

    def test_download_bad_size(self):
        for q in ("", "?size=", "?size=-1", "?size=abc", "?size=1x", "?size=99999999999999999999", "?other=1"):
            self.assertEqual(self.client().get("/download" + q)[0], 400, q)

    def test_download_cancelled(self):
        c = self.client()
        c.send(b"GET /download?size=1000000000000 HTTP/1.1\r\n\r\n")
        c.s.recv(100000)
        c.s.close()
        c.f.close()
        self.assertEqual(self.client().get("/hello")[0], 200)

    def test_upload_raw(self):
        c = self.client()
        for n in (0, 5, 2 * 1024 * 1024 + 3):
            c.send(f"POST /upload HTTP/1.1\r\nContent-Type: application/octet-stream\r\nContent-Length: {n}\r\n\r\n".encode())
            c.send(b"x" * n)
            self.assertEqual(c.answer()[0], 200)
        self.assertEqual(c.get("/hello")[0], 200)

    def test_upload_chunked(self):
        c = self.client()
        c.send(b"POST /upload HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n")
        for n in (1, 70000, 300000):
            c.send(b"%x;ext=1\r\n" % n + b"y" * n + b"\r\n")
        c.send(b"0\r\nTrailer: 1\r\n\r\n")
        self.assertEqual(c.answer()[0], 200)
        self.assertEqual(c.get("/ping")[0], 200)

    def test_upload_until_close(self):
        c = self.client()
        c.send(b"POST /upload HTTP/1.1\r\nTransfer-Encoding: identity\r\n\r\n" + b"z" * 100000)
        c.s.shutdown(socket.SHUT_WR)
        self.assertEqual(c.answer()[0], 200)

    def test_upload_expect(self):
        c = self.client()
        c.send(b"POST /upload HTTP/1.1\r\nExpect: 100-continue\r\nContent-Length: 3\r\n\r\n")
        self.assertEqual(c.answer()[0], 100)
        c.send(b"abc")
        self.assertEqual(c.answer()[0], 200)

    def test_split_and_pipelined(self):
        c = self.client()
        for b in b"GET /ping HTTP/1.1\r\n\r\n":
            c.send(bytes([b]))
        self.assertEqual(c.answer()[0], 200)
        c.send(b"GET /ping HTTP/1.1\r\n\r\nGET /download?size=10 HTTP/1.1\r\n\r\nGET /hello HTTP/1.1\r\n\r\n")
        self.assertEqual([len(c.answer()[2]) > 0 for _ in range(3)], [True] * 3)

    def test_close(self):
        for req in (b"GET /ping HTTP/1.0\r\n\r\n", b"GET /ping HTTP/1.1\r\nConnection: close\r\n\r\n"):
            c = self.client()
            c.send(req)
            self.assertEqual(c.answer()[0], 200)
            self.assertTrue(c.closed())

    def test_wrong_method_or_path(self):
        self.assertEqual(self.client().get("/")[0], 404)
        self.assertEqual(self.client().get("/../etc/passwd")[0], 404)
        self.assertEqual(self.client().get("/upload")[0], 405)
        c = self.client()
        c.send(b"POST /download?size=1 HTTP/1.1\r\nContent-Length: 0\r\n\r\n")
        self.assertEqual(c.answer()[0], 405)

    def test_garbage(self):
        for bad in (b"\r\n\r\n", b"GET\r\n\r\n", b"GET /ping\r\n\r\n", b"\x00\xff" * 50 + b"\r\n\r\n" + b"a" * 9000,
                    b"GET /ping HTTP/1.1\r\nno colon\r\n\r\n", b"GET /" + b"a" * 9000 + b" HTTP/1.1\r\n\r\n",
                    b"GET /" + b"a" * 100 + b" HTTP/1.1\r\n\r\n", b"GET /download?" + b"s" * 400 + b" HTTP/1.1\r\n\r\n",
                    b"POST /upload HTTP/1.1\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\n",
                    b"POST /upload HTTP/1.1\r\nContent-Length: 1\r\nTransfer-Encoding: chunked\r\n\r\n",
                    b"POST /upload HTTP/1.1\r\nTransfer-Encoding: gzip\r\n\r\n"):
            c = self.client()
            try:
                c.send(bad)
                self.assertIn(c.answer()[0], (400, 431), bad[:60])
            except ConnectionResetError:
                pass
        for chunk in (b"-5\r\n", b"zz\r\n", b"ffffffffffffffffffff\r\n", b"1\r\nabc\r\n"):
            c = self.client()
            c.send(b"POST /upload HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n" + chunk)
            self.assertTrue(c.closed(), chunk)
        self.assertEqual(self.client().get("/hello")[0], 200)

    def test_status_and_streams(self):
        """Six endless downloads, as the Signal tab does, then the speed must fall to 0."""
        self.assertEqual(self.status()["connections"], 0)
        stop, got = time.time() + 3.5, []

        def stream():
            c, n = Client(self.port), 0
            while time.time() < stop:
                n += len(c.get("/download?size=5000000")[2])
            c.close()
            got.append(n)
        threads = [threading.Thread(target=stream) for _ in range(6)]
        [t.start() for t in threads]
        time.sleep(2.7)
        during = self.status()
        [t.join() for t in threads]
        self.assertEqual(during["connections"], 6)
        self.assertGreater(during["down_kbps"], 0)
        time.sleep(3.5)
        after = self.status()
        self.assertEqual((after["connections"], after["down_kbps"], after["up_kbps"]), (0, 0, 0))
        self.assertEqual(after["sent"], sum(got))


class Limit(Server):
    options = ["-c", "2"]

    def test_limit(self):
        a, b = self.client(), self.client()
        self.assertEqual((a.get("/ping")[0], b.get("/ping")[0]), (200, 200))
        self.assertEqual(self.client().answer()[0], 503)
        a.close()
        self.clients.remove(a)
        time.sleep(0.3)
        self.assertEqual(self.client().get("/ping")[0], 200)


class Options(unittest.TestCase):
    def run_it(self, *args):
        return subprocess.run(RUNNER + [BINARY, *args], capture_output=True, text=True, timeout=10)

    def test_options(self):
        self.assertRegex(self.run_it("-V").stdout, r"^\S+\n$")
        self.assertEqual(self.run_it("-h").returncode, 0)
        for bad in (["-p", "0"], ["-p", "70000"], ["-p", "x"], ["-c", "0"], ["-i", "a" * 40], ["extra"], ["-z"]):
            self.assertEqual(self.run_it(*bad).returncode, 2, bad)
        self.assertEqual(self.run_it("-a", "nonsense").returncode, 1)

    @unittest.skipIf(os.getuid(), "needs root")
    def test_same_device_twice(self):
        p = subprocess.Popen(RUNNER + [BINARY, "-i", "lo", "-i", "lo", "-p", str(free_port())], stderr=subprocess.PIPE, text=True)
        self.assertIn("ready on port", p.stderr.readline())
        p.terminate()
        p.wait()
        p.stderr.close()

    @unittest.skipIf(os.getuid(), "needs root")
    def test_runs_as_nobody(self):
        self.assertEqual(self.run_it("-u", "no-such-user-x", "-p", str(free_port())).returncode, 1)
        port = free_port()
        p = subprocess.Popen(RUNNER + [BINARY, "-a", "127.0.0.1", "-p", str(port)], stderr=subprocess.PIPE, text=True)
        p.stderr.readline()
        with open(f"/proc/{p.pid}/status") as f:
            uid = re.search(r"Uid:\s+(\d+)", f.read())[1]
        p.terminate()
        p.wait()
        p.stderr.close()
        self.assertEqual(uid, "65534")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    BINARY, RUNNER = os.path.abspath(sys.argv[1]), sys.argv[2:]
    unittest.main(argv=sys.argv[:1], verbosity=2)
