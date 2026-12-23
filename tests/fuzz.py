#!/usr/bin/env python3
"""Send damaged requests to the server for a while and see that it still answers.

    fuzz.py <binary> [seconds]

Build the binary with -fsanitize=address,undefined to catch memory errors.
"""
import random
import re
import socket
import subprocess
import sys
import tempfile
import time

SEEDS = [
    b"GET /speedtest/lan/download?size=100 HTTP/1.1\r\nHost: a\r\n\r\n",
    b"GET /hello HTTP/1.1\r\n\r\n",
    b"POST /upload HTTP/1.1\r\nContent-Length: 5\r\n\r\nhello",
    b"POST /speedtest/lan/upload HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\nA: b\r\n\r\n",
    b"POST /upload HTTP/1.1\r\nExpect: 100-continue\r\nContent-Length: 3\r\n\r\nabc",
    b"GET /" + b"a" * 300 + b"?" + b"b" * 300 + b" HTTP/1.1\r\n\r\n",
]
BITS = [
    b"\r\n", b"\r", b"\n", b"\0", b" ", b"?", b":", b"&", b"-1", b"size=", b"99999999999999999999", b"ffffffffffffffff",
    b"/speedtest/lan", b"/speedtest/lan/", b"A" * 9000, b"HTTP/1.0", b"Content-Length: 1\r\n", b"\xff\xfe",
]


def damaged():
    b = bytearray(random.choice(SEEDS) * random.randint(1, 3))
    for _ in range(random.randint(0, 6)):
        i = random.randrange(len(b) + 1)
        kind = random.random()
        if kind < 0.4:
            b[i:i] = random.choice(BITS)
        elif kind < 0.7:
            del b[i:i + random.randint(1, 20)]
        elif i < len(b):
            b[i] = random.randrange(256)
    return bytes(b) or b"x"


def send(port, data):
    with socket.create_connection(("127.0.0.1", port), timeout=5) as s:
        answer = b""
        try:
            s.sendall(data)
            s.shutdown(socket.SHUT_WR)
            while len(answer) < 200000 and (part := s.recv(65536)):
                answer += part
        except OSError:
            pass    # the server may hang up on nonsense
        return answer


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    seconds = float(sys.argv[2]) if len(sys.argv) > 2 else 30
    random.seed(7)
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    with tempfile.TemporaryFile("w+", errors="replace") as log:
        p = subprocess.Popen([sys.argv[1], "-a", "127.0.0.1", "-p", str(port), "-c", "64"], stderr=log)
        time.sleep(1)
        count, end = 0, time.time() + seconds
        while time.time() < end:
            send(port, damaged())
            count += 1
        alive = b"version" in send(port, b"GET /hello HTTP/1.0\r\n\r\n")
        p.terminate()
        p.wait()
        log.seek(0)
        errors = re.findall(r".*(?:Sanitizer|runtime error).*", log.read())
    print(f"{count} requests, {'still answers' if alive else 'NO ANSWER'}, {len(errors)} memory errors")
    print("\n".join(errors[:10]))
    sys.exit(0 if alive and not errors else 1)


main()
