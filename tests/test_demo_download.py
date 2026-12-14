"""Run the firmware download generator through a loopback HTTP fixture."""

import argparse
import ctypes
import hashlib
import http.client
import tempfile
import threading
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from queue import Queue
from urllib.parse import urlsplit


FILENAME = "s3-bridge-demo.bin"
DEMO_LENGTH = 64 * 1024
CHUNK_SIZE = 256
DOWNLOAD_PATH = "/demo-download"
PAGE = Path(__file__).resolve().parents[1] / "firmware/components/http_server/status.html"
SINK = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t)


def create_server(library, interruption_enabled):
    send_demo = ctypes.CDLL(str(library.resolve())).demo_download_send
    send_demo.argtypes = [SINK, ctypes.c_void_p]
    send_demo.restype = ctypes.c_bool
    results = Queue()

    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, format, *args):
            pass

        def send_body(self, body, content_type):
            self.send_response(200)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            target = urlsplit(self.path)
            if target.path == "/":
                self.send_body(PAGE.read_bytes(), "text/html; charset=utf-8")
                return
            if target.path == "/api/status":
                self.send_body(b'{"ap_clients":0,"free_heap_bytes":0,"min_free_heap_bytes":0}',
                               "application/json")
                return
            if target.path != DOWNLOAD_PATH:
                self.send_error(404)
                return

            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Disposition", f'attachment; filename="{FILENAME}"')
            self.send_header("Cache-Control", "no-store")
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            bytes_sent = 0
            callbacks = 0
            interrupt = interruption_enabled and target.query == "interrupt"

            @SINK
            def send_chunk(_context, data, size):
                nonlocal bytes_sent, callbacks
                callbacks += 1
                if interrupt and callbacks == 3:
                    return False
                try:
                    self.wfile.write(f"{size:x}\r\n".encode()
                                     + ctypes.string_at(data, size) + b"\r\n")
                except OSError:
                    return False
                bytes_sent += size
                return True

            complete = send_demo(send_chunk, None)
            if complete:
                self.wfile.write(b"0\r\n\r\n")
            else:
                self.close_connection = True
            results.put((complete, bytes_sent, callbacks))

    return ThreadingHTTPServer(("127.0.0.1", 0), Handler), results


class DownloadTest(unittest.TestCase):
    library = None

    def test_download_interruption_and_retry(self):
        server, results = create_server(self.library, interruption_enabled=True)
        with server:
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            client = http.client.HTTPConnection(*server.server_address, timeout=5)
            try:
                client.request("GET", "/")
                with client.getresponse() as response:
                    self.assertEqual(response.status, 200)
                    self.assertIn(b'href="/demo-download"', response.read())

                client.request("GET", DOWNLOAD_PATH + "?interrupt")
                with client.getresponse() as response:
                    self.assertEqual(response.status, 200)
                    with self.assertRaises(http.client.IncompleteRead) as failure:
                        response.read()
                    self.assertEqual(len(failure.exception.partial), 2 * CHUNK_SIZE)
                self.assertEqual(results.get(timeout=5), (False, 2 * CHUNK_SIZE, 3))
                client.close()

                client.request("GET", DOWNLOAD_PATH)
                with client.getresponse() as response, tempfile.TemporaryDirectory() as folder:
                    self.assertEqual(response.status, 200)
                    self.assertEqual(response.getheader("Content-Type"), "application/octet-stream")
                    self.assertEqual(response.getheader("Content-Disposition"),
                                     f'attachment; filename="{FILENAME}"')
                    self.assertEqual(response.getheader("Cache-Control"), "no-store")
                    self.assertEqual(response.getheader("Transfer-Encoding"), "chunked")
                    saved = Path(folder) / FILENAME
                    digest = hashlib.sha256()
                    with saved.open("wb") as file:
                        while block := response.read(413):
                            file.write(block)
                            digest.update(block)
                    self.assertEqual(saved.stat().st_size, DEMO_LENGTH)
                    expected = bytes((index ^ (index >> 8)) & 255 for index in range(DEMO_LENGTH))
                    self.assertEqual(digest.digest(), hashlib.sha256(expected).digest())
                self.assertEqual(results.get(timeout=5), (True, DEMO_LENGTH, DEMO_LENGTH // CHUNK_SIZE))
            finally:
                client.close()
                server.shutdown()
                thread.join(timeout=5)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("library", type=Path, help="built demo_download_host shared library")
    parser.add_argument("--serve", action="store_true", help="serve the status page on loopback")
    args = parser.parse_args()
    if args.serve:
        server, _ = create_server(args.library, interruption_enabled=True)
        with server:
            print(f"http://{server.server_address[0]}:{server.server_address[1]}/", flush=True)
            try:
                server.serve_forever()
            except KeyboardInterrupt:
                pass
    else:
        DownloadTest.library = args.library
        unittest.main(argv=[__file__])
