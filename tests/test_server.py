import socket
import subprocess
import sys
import tempfile
import time
import unittest
import re
from pathlib import Path


SERVER = sys.argv.pop(1)
ADDRESS = None


def exchange(request, finish_writing=False):
    with socket.create_connection(ADDRESS, timeout=5) as client:
        client.settimeout(5)
        client.sendall(request)
        if finish_writing:
            client.shutdown(socket.SHUT_WR)
        response = bytearray()
        while True:
            try:
                chunk = client.recv(4096)
            except ConnectionResetError:
                break
            if not chunk:
                break
            response.extend(chunk)
        return bytes(response)


def expected_response(status, body, extra=b""):
    return (b"HTTP/1.1 " + status + b"\r\n"
            b"Content-Type: text/plain; charset=utf-8\r\n"
            b"Content-Length: " + str(len(body)).encode() + b"\r\n"
            b"Connection: close\r\n" + extra + b"\r\n" + body)


class ServerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        global ADDRESS
        cls.temp = tempfile.TemporaryDirectory()
        cls.log_path = Path(cls.temp.name) / "server.log"
        cls.log = open(cls.log_path, "wb")
        cls.server = subprocess.Popen([SERVER], stdout=cls.log, stderr=subprocess.STDOUT)
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            if cls.server.poll() is not None:
                cls.log.close()
                raise RuntimeError("Server failed to start: "
                                   + cls.log_path.read_text(errors="replace"))
            match = re.search(rb"Listening on http://127\.0\.0\.1:(\d+)", cls.log_path.read_bytes())
            if match:
                ADDRESS = ("127.0.0.1", int(match.group(1)))
                return
            time.sleep(0.02)
        cls.server.terminate()
        cls.server.wait(timeout=5)
        cls.log.close()
        raise RuntimeError("Server did not start")

    @classmethod
    def tearDownClass(cls):
        cls.server.terminate()
        cls.server.wait(timeout=5)
        cls.log.close()
        cls.temp.cleanup()

    def test_methods_paths_and_payload(self):
        for method in (b"GET", b"POST", b"PUT", b"DELETE"):
            for target in (b"/", b"/nested/path?query=value"):
                with self.subTest(method=method, target=target):
                    request = method + b" " + target + b" HTTP/1.1\r\nContent-Length: 7\r\n\r\npayload"
                    self.assertEqual(exchange(request), expected_response(b"200 OK", b"OK\n"))
        self.assertEqual(exchange(b"GET / HTTP/1.0\r\n\r\n"), expected_response(b"200 OK", b"OK\n"))

    def test_rejections(self):
        cases = [
            (b"PATCH / HTTP/1.1\r\n\r\n", b"405 Method Not Allowed", b"Method Not Allowed\n", b"Allow: GET, POST, PUT, DELETE\r\n", False),
            (b"POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n", b"501 Not Implemented", b"Transfer-Encoding not supported\n", b"", False),
            (b"POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\nContent-Length: 1\r\n\r\n", b"400 Bad Request", b"Bad Request\n", b"", False),
            (b"POST / HTTP/1.1\r\nExpect: 100-continue\r\n\r\n", b"417 Expectation Failed", b"Expectation Failed\n", b"", False),
            (b"POST / HTTP/1.1\r\nContent-Length: 1048577\r\n\r\n", b"413 Payload Too Large", b"Payload Too Large\n", b"", False),
            (b"POST / HTTP/1.1\r\nContent-Length: 1\r\ncontent-length: 1\r\n\r\nx", b"400 Bad Request", b"Bad Request\n", b"", False),
            (b"POST / HTTP/1.1\r\nContent-Length: 2\r\n\r\nx", b"400 Bad Request", b"Bad Request\n", b"", True),
            (b"GET / HTTP/1.1\r\nX-Invalid: bad\rvalue\r\n\r\n", b"400 Bad Request", b"Bad Request\n", b"", False),
            (b"GET / HTTP/1.1\r\nX-Invalid: \xff\r\n\r\n", b"400 Bad Request", b"Bad Request\n", b"", False),
            (b"GET / HTTP/1.1\n\n", b"400 Bad Request", b"Bad Request\n", b"", True),
            (b"GET / HTTP/1.1 extra\r\n\r\n", b"400 Bad Request", b"Bad Request\n", b"", False),
            (b"GET /\xc3\xa9 HTTP/1.1\r\n\r\n", b"400 Bad Request", b"Bad Request\n", b"", False),
            (b"POST / HTTP/1.1\r\nContent-Length: 99999999999999999999999999999999999\r\n\r\n", b"400 Bad Request", b"Bad Request\n", b"", False),
            (b"GET / HTTP/1.1\r\nBad Name: value\r\n\r\n", b"400 Bad Request", b"Bad Request\n", b"", False),
            (b"GET / HTTP/1.1\r\nX: value\x00bad\r\n\r\n", b"400 Bad Request", b"Bad Request\n", b"", False),
        ]
        for request, status, body, extra, finish in cases:
            with self.subTest(request=request):
                self.assertEqual(exchange(request, finish), expected_response(status, body, extra))

    def test_header_limit(self):
        prefix = b"GET / HTTP/1.1\r\nX-Large: "
        suffix = b"\r\n\r\n"
        within = prefix + b"x" * (16384 - len(prefix) - len(suffix)) + suffix
        self.assertEqual(exchange(within), expected_response(b"200 OK", b"OK\n"))
        over = prefix + b"x" * (16385 - len(prefix) - len(suffix)) + suffix
        self.assertEqual(exchange(over), expected_response(b"431 Request Header Fields Too Large", b"Request Header Fields Too Large\n"))

    def test_body_limit_and_header_values(self):
        body = b"a" * (1024 * 1024)
        request = (b"PUT /limit HTTP/1.1\r\ncOnTeNt-LeNgTh: \t1048576 \t\r\n"
                   b"X-Text: \xc3\xa9\r\n\r\n" + body)
        self.assertEqual(exchange(request), expected_response(b"200 OK", b"OK\n"))

    def test_binary_body_and_logging(self):
        body = b"hello\nworld\t\r\\\"'\x00\xff"
        request = b"POST /binary?ignored=yes HTTP/1.1\r\nContent-Length: " + str(len(body)).encode() + b"\r\n\r\n" + body
        self.assertEqual(exchange(request), expected_response(b"200 OK", b"OK\n"))
        self.assertIn(b"POST /binary\nPayload: hello\\nworld\\t\\r\\\\\\\"\\'\\x00\\xff\n", self.log_path.read_bytes())

    def test_slow_client_does_not_block_another(self):
        with socket.create_connection(ADDRESS, timeout=5) as slow:
            slow.sendall(b"POST /slow HTTP/1.1\r\nContent-Length: 1\r\n\r\n")
            self.assertEqual(exchange(b"GET / HTTP/1.1\r\n\r\n"), expected_response(b"200 OK", b"OK\n"))
            slow.sendall(b"x")
            self.assertTrue(slow.recv(4096).startswith(b"HTTP/1.1 200 OK\r\n"))


if __name__ == "__main__":
    unittest.main()
