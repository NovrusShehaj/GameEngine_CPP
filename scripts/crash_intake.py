#!/usr/bin/env python3
"""Crash intake: receive submitted *.gecrash reports and symbolicate them.

  POST /v1/crash          body: one report (text, <= 256 KiB) -> 201 {"id": ...}
  GET  /v1/crash/<id>     the symbolicated report (JSON)

Each accepted report is stored as <dir>/<id>.gecrash and its symbolication as
<dir>/<id>.json, using a symbol store and/or a symbol server (debuginfod
protocol). Reports are parsed strictly (scripts/gecrash.py) and never
executed; module files named in a report are never read here.

This is the pipeline's reference intake for operators and tests. It binds
127.0.0.1 by default and has no authentication or retention policy: put it
behind an authenticating TLS proxy and set retention before accepting reports
from players, and publish a privacy notice (reports contain module paths and
crash times).
"""
import argparse
import http.server
import json
from pathlib import Path
import re
import secrets
import sys
import threading

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gecrash  # noqa: E402

REPORT_ID = re.compile(r"^[0-9a-f]{32}$")


def make_handler(directory, source, lock):
    class Handler(http.server.BaseHTTPRequestHandler):
        server_version = "GameEngineCrashIntake/1"

        def log_message(self, fmt, *args):
            if self.server.verbose:
                super().log_message(fmt, *args)

        def reply(self, status, body):
            data = json.dumps(body, indent=2).encode()
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def do_POST(self):
            if self.path != "/v1/crash":
                self.reply(404, {"error": "not found"})
                return
            try:
                length = int(self.headers.get("Content-Length", "-1"))
            except ValueError:
                length = -1
            if length <= 0 or length > gecrash.MAX_REPORT_BYTES:
                self.reply(413 if length > 0 else 411, {"error": "report size"})
                return
            text = self.rfile.read(length).decode("utf-8", errors="replace")
            try:
                report = gecrash.parse(text)
            except gecrash.ReportError as error:
                self.reply(400, {"error": str(error)})
                return
            report_id = secrets.token_hex(16)
            (directory / f"{report_id}.gecrash").write_text(text, encoding="utf-8")
            try:
                with lock:  # one symbolication at a time shares the download cache
                    result = gecrash.symbolicate(report, source)
            except Exception as error:  # noqa: BLE001 - keep the report, record why
                result = {"schema": 1, "error": f"symbolication failed: {error!r}"}
            result["id"] = report_id
            (directory / f"{report_id}.json").write_text(json.dumps(result, indent=2) + "\n",
                                                        encoding="utf-8")
            self.reply(201, {"id": report_id,
                             "symbolicated_frames": result.get("symbolicated_frames", 0)})

        def do_GET(self):
            parts = self.path.strip("/").split("/")
            if len(parts) != 3 or parts[:2] != ["v1", "crash"] or not REPORT_ID.match(parts[2]):
                self.reply(404, {"error": "not found"})
                return
            path = directory / f"{parts[2]}.json"
            if not path.is_file():
                self.reply(404, {"error": "not found"})
                return
            self.reply(200, json.loads(path.read_text(encoding="utf-8")))

    return Handler


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--directory", required=True, type=Path, help="where reports are kept")
    p.add_argument("--symbols", type=Path, help="local build-ID symbol store")
    p.add_argument("--symbol-server", help="debuginfod-protocol URL")
    p.add_argument("--bind", default="127.0.0.1")
    p.add_argument("--port", type=int, default=8003, help="0 picks a free port")
    p.add_argument("--verbose", action="store_true")
    a = p.parse_args()
    if not a.symbols and not a.symbol_server:
        p.error("give --symbols and/or --symbol-server")
    a.directory.mkdir(parents=True, exist_ok=True)
    source = gecrash.SymbolSource(a.symbols, a.symbol_server, a.directory / "symbol-cache",
                                  local_modules=False)
    server = http.server.ThreadingHTTPServer(
        (a.bind, a.port), make_handler(a.directory.resolve(), source, threading.Lock()))
    server.verbose = a.verbose
    host, port = server.server_address[:2]
    print(f"crash intake at http://{host}:{port}/v1/crash", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
