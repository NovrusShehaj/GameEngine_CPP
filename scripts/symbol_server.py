#!/usr/bin/env python3
"""Serve a build-ID symbol store over HTTP with the debuginfod protocol.

Read-only. GET /buildid/<hex>/debuginfo returns the published split debug file
(scripts/symbol_store.py layout: .build-id/xx/rest.debug). GDB, elfutils and
llvm-symbolizer fetch from it through DEBUGINFOD_URLS; crash_report.py and
crash_intake.py use it with --symbol-server. Nothing is written, listed or
executed; unknown paths and malformed build IDs are 404/400.

Binds 127.0.0.1 by default. Put it behind an authenticating TLS proxy before
exposing it beyond one machine; debug files reveal source paths and code.
"""
import argparse
import http.server
from pathlib import Path
import re
import sys

BUILD_ID = re.compile(r"^[0-9a-f]{8,128}$")


def make_handler(store):
    store = Path(store).resolve(strict=True)

    class Handler(http.server.BaseHTTPRequestHandler):
        server_version = "GameEngineSymbols/1"

        def log_message(self, fmt, *args):  # quiet by default; --verbose re-enables
            if self.server.verbose:
                super().log_message(fmt, *args)

        def do_GET(self):
            parts = self.path.split("?", 1)[0].strip("/").split("/")
            if len(parts) != 3 or parts[0] != "buildid" or parts[2] != "debuginfo":
                self.send_error(404)
                return
            build_id = parts[1].lower()
            if not BUILD_ID.match(build_id):
                self.send_error(400, "malformed build ID")
                return
            path = (store / ".build-id" / build_id[:2] / (build_id[2:] + ".debug")).resolve()
            if store not in path.parents or not path.is_file():
                self.send_error(404)
                return
            data = path.read_bytes()
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def do_HEAD(self):
            self.do_GET()

    return Handler


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--store", required=True, type=Path)
    p.add_argument("--bind", default="127.0.0.1")
    p.add_argument("--port", type=int, default=8002, help="0 picks a free port")
    p.add_argument("--verbose", action="store_true")
    a = p.parse_args()
    server = http.server.ThreadingHTTPServer((a.bind, a.port), make_handler(a.store))
    server.verbose = a.verbose
    host, port = server.server_address[:2]
    print(f"serving {a.store} at http://{host}:{port}", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
