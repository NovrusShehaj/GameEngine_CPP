#!/usr/bin/env python3
"""Symbolicate GameEngine crash reports and core dumps; submit only on request.

  crash_report.py symbolicate --report R.gecrash [--symbols STORE]
                              [--symbol-server URL] --output R.json
      In-process reports (engine crash handler, M8-02). Debug files are found
      by GNU build ID in a symbol store or on a debuginfod-protocol server.
  crash_report.py submit --report R.gecrash --url URL
      Explicitly uploads one report to a crash intake (scripts/crash_intake.py).
      Nothing is ever uploaded automatically; reports contain module paths.
  crash_report.py core --dump core --executable BIN --symbols STORE
                       --expected-sha256 HASH --output R.json
      OS core dumps / minidumps through GDB or cdb (the flags without `core`
      still work).

Linux core mode: GDB and a matching executable + .build-id symbol directory.
Windows core mode: cdb from Debugging Tools for Windows and a local SymStore.
No debugger init scripts, auto-load scripts, network symbol downloads, or locals.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import urllib.request

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gecrash  # noqa: E402  (sibling module)


def symbolicate_main(argv):
    p = argparse.ArgumentParser(prog="crash_report.py symbolicate")
    p.add_argument("--report", required=True, type=Path)
    p.add_argument("--symbols", type=Path, help="local build-ID symbol store")
    p.add_argument("--symbol-server", help="debuginfod-protocol URL (scripts/symbol_server.py)")
    p.add_argument("--cache", type=Path, help="download cache for --symbol-server")
    p.add_argument("--no-local-modules", action="store_true",
                   help="never read module files named in the report")
    p.add_argument("--output", required=True, type=Path)
    a = p.parse_args(argv)
    if not a.symbols and not a.symbol_server:
        p.error("give --symbols and/or --symbol-server")
    report = gecrash.parse(a.report.read_text(encoding="utf-8", errors="replace"))
    with tempfile.TemporaryDirectory(prefix="ge-symbols-") as temporary:
        source = gecrash.SymbolSource(a.symbols, a.symbol_server, a.cache or Path(temporary),
                                      local_modules=not a.no_local_modules)
        result = gecrash.symbolicate(report, source)
    a.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"{result['symbolicated_frames']}/{len(result['frames'])} frames symbolicated")
    return 0


def submit_main(argv):
    p = argparse.ArgumentParser(prog="crash_report.py submit")
    p.add_argument("--report", required=True, type=Path)
    p.add_argument("--url", required=True, help="crash intake endpoint, e.g. http://host:8003/v1/crash")
    a = p.parse_args(argv)
    data = a.report.read_bytes()
    gecrash.parse(data.decode("utf-8", errors="replace"))  # never send what the intake would reject
    request = urllib.request.Request(a.url, data=data, method="POST",
                                     headers={"Content-Type": "text/plain; charset=utf-8"})
    with urllib.request.urlopen(request, timeout=60) as response:
        print(response.read().decode("utf-8"))
    return 0


def core_main(argv):
    p = argparse.ArgumentParser(prog="crash_report.py core", description=__doc__)
    p.add_argument("--dump", required=True, type=Path)
    p.add_argument("--executable", required=True, type=Path)
    p.add_argument("--symbols", required=True, type=Path)
    p.add_argument("--output", required=True, type=Path)
    p.add_argument("--expected-sha256", required=True, help="Executable hash from the release manifest")
    a = p.parse_args(argv)
    binary = a.executable.resolve(strict=True)
    dump = a.dump.resolve(strict=True)
    symbols = a.symbols.resolve(strict=True)
    if hashlib.sha256(binary.read_bytes()).hexdigest() != a.expected_sha256.lower():
        p.error("executable does not match the release manifest")
    if os.name != "nt":
        with dump.open("rb") as stream:
            header = stream.read(18)
        if len(header) != 18 or header[:4] != b"\x7fELF" or header[5] not in (1, 2):
            p.error("not an ELF core dump")
        byte_order = "little" if header[5] == 1 else "big"
        if int.from_bytes(header[16:18], byte_order) != 4:
            p.error("ELF file is not a core dump")
    # Paths are passed as argv or in a private working directory, never interpolated
    # into debugger commands. Quotes/newlines would otherwise be command injection.
    if any(c in str(symbols) for c in '\n\r";'):
        p.error("unsafe symbol directory name")
    environment = os.environ.copy()
    environment["DEBUGINFOD_URLS"] = ""
    environment["_NT_SYMBOL_PATH"] = str(symbols)
    environment["_NT_ALT_SYMBOL_PATH"] = ""
    with tempfile.TemporaryDirectory(prefix="ge-crash-") as temp:
        if os.name == "nt":
            command = ["cdb", "-sins", "-y", str(symbols), "-z", str(dump),
                       "-c", ".ecxr; k; q"]
        else:
            command = ["gdb", "--nx", "--nh", "--batch", "-iex", "set auto-load off",
                       "-iex", "set debuginfod enabled off",
                       "-iex", f"set debug-file-directory {symbols}",
                       "-ex", "set print frame-arguments none", "-ex", "thread apply all bt",
                       str(binary), str(dump)]
        result = subprocess.run(command, cwd=temp, env=environment, capture_output=True,
                                text=True, timeout=120, check=True)
    if os.name != "nt" and ("#0" not in result.stdout or
            "may not match" in result.stdout + result.stderr):
        raise RuntimeError("core cannot be symbolicated with the supplied executable")
    # Keep the local report explicit: dumps themselves may contain secrets. This
    # file is never sent anywhere automatically, even when telemetry is enabled.
    a.output.write_text(json.dumps({"schema": 1, "executable_sha256": a.expected_sha256,
                                    "trace": result.stdout, "diagnostics": result.stderr}, indent=2)
                        + "\n", encoding="utf-8")
    return 0


def main():
    argv = sys.argv[1:]
    commands = {"symbolicate": symbolicate_main, "submit": submit_main, "core": core_main}
    if argv and argv[0] in commands:
        return commands[argv[0]](argv[1:])
    return core_main(argv)  # the original flag-only interface


if __name__ == "__main__":
    sys.exit(main())
