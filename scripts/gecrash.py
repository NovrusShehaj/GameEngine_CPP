"""Parse and symbolicate GameEngine crash reports (*.gecrash, M8-02).

A report (engine/src/diagnostics/crash_handler.cpp) lists raw stack addresses
and the module map: each module's address range, load bias, GNU build ID and
path. Symbolication maps each address to (module, module-relative address),
finds that module's debug information by build ID, and asks llvm-symbolizer
(or binutils addr2line) for function, file and line:

1. a local symbol store (scripts/symbol_store.py layout), then
2. a symbol server (debuginfod protocol; scripts/symbol_server.py), then
3. the module file itself, only if it exists here with the same build ID
   (system libraries on the machine that crashed).

Nothing is executed from the report, and paths in it are never opened except
for that build-ID-checked local fallback.
"""
import json
import re
import shutil
import subprocess
import sys
import urllib.error
import urllib.request
from pathlib import Path

MAX_REPORT_BYTES = 256 * 1024
HEX = re.compile(r"^0x[0-9a-f]+$")
BUILD_ID = re.compile(r"^[0-9a-f]{8,128}$")


class ReportError(ValueError):
    pass


def unescape(text):
    """Undoes the writer's escaping of a free-text field (backslash, newline, CR)."""
    out = []
    i = 0
    while i < len(text):
        if text[i] == "\\" and i + 1 < len(text) and text[i + 1] in "\\nr":
            out.append({"\\": "\\", "n": "\n", "r": "\r"}[text[i + 1]])
            i += 2
        else:
            out.append(text[i])
            i += 1
    return "".join(out)


def parse(text):
    """Strictly parses report text into a dict; raises ReportError."""
    if len(text.encode("utf-8", "replace")) > MAX_REPORT_BYTES:
        raise ReportError("report too large")
    lines = text.splitlines()
    if not lines or lines[0] != "gecrash 1":
        raise ReportError("not a gecrash v1 report")
    if "end" not in lines:
        raise ReportError("truncated report (no end marker)")
    report = {"fields": {}, "frames": [], "modules": []}
    for line in lines[1:lines.index("end")]:
        key, _, rest = line.partition(" ")
        if key == "frame":
            address, _, kind = rest.partition(" ")
            if not HEX.match(address) or kind not in ("exact", "return"):
                raise ReportError(f"bad frame line: {line[:80]}")
            report["frames"].append((int(address, 16), kind))
        elif key == "module":
            parts = rest.split(" ", 4)
            if len(parts) != 5 or not all(HEX.match(x) for x in parts[:3]):
                raise ReportError(f"bad module line: {line[:80]}")
            build_id = parts[3] if parts[3] != "-" else None
            if build_id is not None and not BUILD_ID.match(build_id):
                raise ReportError("bad build ID")
            report["modules"].append({"start": int(parts[0], 16), "end": int(parts[1], 16),
                                      "bias": int(parts[2], 16), "build_id": build_id,
                                      "path": parts[4]})
        elif key in ("application", "version", "pid", "time", "signal", "code", "address",
                     "pc", "sp", "reason", "exception", "minidump"):
            # The reason is an exception message: the writer escapes its line breaks.
            report["fields"][key] = unescape(rest) if key == "reason" else rest
        else:
            raise ReportError(f"unknown report field: {key[:40]}")
    if len(report["frames"]) > 256 or len(report["modules"]) > 4096:
        raise ReportError("report has too many frames or modules")
    return report


def build_id_of(path):
    try:
        out = subprocess.run(["readelf", "-n", str(path)], capture_output=True, text=True,
                             timeout=30).stdout
    except (OSError, subprocess.TimeoutExpired):
        return None
    match = re.search(r"Build ID: ([0-9a-f]+)", out)
    return match[1] if match else None


class SymbolSource:
    def __init__(self, store=None, server=None, cache=None, local_modules=True):
        self.store = Path(store).resolve() if store else None
        self.server = server.rstrip("/") if server else None
        self.cache = Path(cache) if cache else None
        self.local_modules = local_modules

    def debug_file(self, module):
        """(path, origin) holding symbols for this module, or (None, None)."""
        build_id = module["build_id"]
        if build_id:
            if self.store:
                candidate = self.store / ".build-id" / build_id[:2] / (build_id[2:] + ".debug")
                if candidate.is_file():
                    return candidate, "symbol-store"
            if self.server and self.cache:
                cached = self.cache / (build_id + ".debug")
                if not cached.is_file():
                    try:
                        with urllib.request.urlopen(
                                f"{self.server}/buildid/{build_id}/debuginfo", timeout=30) as r:
                            data = r.read(512 * 1024 * 1024 + 1)
                        if len(data) > 512 * 1024 * 1024:
                            raise ReportError("debug file too large")
                        self.cache.mkdir(parents=True, exist_ok=True)
                        temporary = cached.with_suffix(".part")
                        temporary.write_bytes(data)
                        temporary.replace(cached)
                    except urllib.error.HTTPError:
                        cached = None
                    except urllib.error.URLError as error:
                        raise ReportError(f"symbol server unreachable: {error.reason}") from error
                if cached is not None and cached.is_file():
                    return cached, "symbol-server"
        if self.local_modules and module["path"].startswith("/"):
            local = Path(module["path"])
            if build_id and local.is_file() and build_id_of(local) == build_id:
                return local, "local-module"
        return None, None


def find_llvm_symbolizer():
    """llvm-symbolizer, or the newest versioned one: Ubuntu's llvm-NN packages
    install only llvm-symbolizer-NN. It matters for shipping builds: binutils
    addr2line cannot read the line tables GCC writes for LTO, so the fallback
    names functions but gives no file or line."""
    tool = shutil.which("llvm-symbolizer")
    if tool:
        return tool
    for version in range(40, 9, -1):
        tool = shutil.which(f"llvm-symbolizer-{version}")
        if tool:
            return tool
    return None


_warned_addr2line = False


def _symbolize(debug_file, addresses):
    """[(function, file, line, inline_chain)] per address, via llvm-symbolizer
    (with inlined frames: LTO inlines aggressively) or binutils addr2line."""
    global _warned_addr2line
    if not addresses:
        return []
    tool = find_llvm_symbolizer()
    if tool:
        result = subprocess.run([tool, f"--obj={debug_file}", "--output-style=JSON",
                                 "--demangle", "--inlines", "--functions=linkage"]
                                + [hex(a) for a in addresses],
                                capture_output=True, text=True, timeout=120, check=True)
        # One JSON array for several addresses (one object per line in
        # older releases).
        text = result.stdout.strip()
        try:
            parsed = json.loads(text)
            entries = parsed if isinstance(parsed, list) else [parsed]
        except json.JSONDecodeError:
            entries = [json.loads(line) for line in text.splitlines() if line.strip()]
        out = []
        for entry in entries:
            symbols = entry.get("Symbol") or [{}]
            symbol = symbols[0]  # innermost (inlined) frame first
            function = symbol.get("FunctionName") or None
            chain = [s.get("FunctionName") for s in symbols
                     if s.get("FunctionName") and s.get("FunctionName") != "??"]
            out.append((None if function == "??" else function,
                        symbol.get("FileName") or None, symbol.get("Line") or None, chain))
        if len(out) == len(addresses):
            return out
    if not _warned_addr2line:
        _warned_addr2line = True
        print("gecrash: llvm-symbolizer not found; using addr2line, which gives no file "
              "or line for LTO (shipping) builds", file=sys.stderr)
    result = subprocess.run(["addr2line", "-f", "-C", "-e", str(debug_file)]
                            + [hex(a) for a in addresses],
                            capture_output=True, text=True, timeout=120, check=True)
    lines = result.stdout.splitlines()
    out = []
    for i in range(len(addresses)):
        function = lines[2 * i] if 2 * i < len(lines) else "??"
        location = lines[2 * i + 1] if 2 * i + 1 < len(lines) else "??:0"
        file, _, line = location.rpartition(":")
        line = line.split(" ")[0]
        out.append((None if function == "??" else function,
                    None if file in ("", "??") else file,
                    int(line) if line.isdigit() and int(line) > 0 else None,
                    [] if function == "??" else [function]))
    return out


def symbolicate(report, source):
    modules = sorted(report["modules"], key=lambda m: m["start"])
    pc = report["fields"].get("pc")
    pc = int(pc, 16) if pc and HEX.match(pc) else None
    frames = report["frames"]
    # The handler's own frames (signal trampoline, crash handler) precede the
    # faulting instruction; drop them when the fault PC is known.
    first = 0
    for i, (address, kind) in enumerate(frames):
        if kind == "exact" and (pc is None or address == pc):
            first = i
            break
    resolved = []
    by_file = {}
    for index, (address, kind) in enumerate(frames[first:]):
        module = next((m for m in modules if m["start"] <= address < m["end"]), None)
        frame = {"index": index, "address": hex(address), "module": None, "build_id": None,
                 "offset": None, "function": None, "file": None, "line": None,
                 "inline_chain": [], "symbols_from": None}
        if module is not None:
            relative = address - module["bias"]
            # A return address is the instruction after the call.
            lookup = relative - 1 if kind == "return" and relative > 0 else relative
            frame.update(module=Path(module["path"]).name, build_id=module["build_id"],
                         offset=hex(relative))
            debug, origin = source.debug_file(module)
            if debug is not None:
                frame["symbols_from"] = origin
                by_file.setdefault(debug, []).append((frame, lookup))
        resolved.append(frame)
    for debug, entries in by_file.items():
        symbols = _symbolize(debug, [x for _, x in entries])
        for (frame, _), (function, file, line, chain) in zip(entries, symbols):
            frame.update(function=function, file=file, line=line, inline_chain=chain)
    fields = report["fields"]
    return {"schema": 1, "application": fields.get("application"),
            "version": fields.get("version"), "signal": fields.get("signal"),
            "exception": fields.get("exception"), "reason": fields.get("reason"),
            "fault_address": fields.get("address"), "frames": resolved,
            "symbolicated_frames": sum(1 for f in resolved if f["function"]),
            "modules": len(report["modules"])}
