#!/usr/bin/env python3
"""SDK API surface: record it, and check a build against the recorded one (M8-01).

The surface is the list of installed public headers (CMakeLists.txt
GAMEENGINE_PUBLIC_HEADERS) plus every strong, externally visible `ge::`
symbol libengine.a defines (functions and data defined in .cpp files). Weak
symbols (inline functions, template instantiations) are left out: they vary
with compiler and optimization level.

  api_surface.py record --library libengine.a --output docs/api/surface-0.4.txt
  api_surface.py check  --library libengine.a --baseline docs/api/surface-0.4.txt

`check` fails when anything in the baseline is gone (a header or a symbol): a
patch release must not remove API (docs/SDK_POLICY.md). Additions are listed
and pass; record a new baseline when a minor release ships. Use a build
without LTO (LTO objects carry compiler IR, not symbols).
"""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def public_headers():
    text = (ROOT / "CMakeLists.txt").read_text()
    block = re.search(r"set\(GAMEENGINE_PUBLIC_HEADERS(.*?)\)", text, re.S)
    if not block:
        raise SystemExit("GAMEENGINE_PUBLIC_HEADERS not found in CMakeLists.txt")
    headers = {h for h in block.group(1).split() if h.endswith((".h", ".inl"))}
    headers.add("core/version.h")  # generated, installed separately
    return sorted(headers)


def symbols(library):
    nm = shutil.which("nm") or shutil.which("llvm-nm")
    out = subprocess.run([nm, "-C", "--defined-only", "-g", str(library)], check=True,
                         capture_output=True, text=True).stdout
    found = set()
    for line in out.splitlines():
        parts = line.split(" ", 2)
        if len(parts) == 3 and parts[1] in ("T", "D", "B", "R"):
            name = parts[2]
            if name.startswith("ge::") and "(anonymous namespace)" not in name:
                found.add(name)
    if not found:
        raise SystemExit(f"no ge:: symbols in {library} (an LTO build? use one without LTO)")
    return sorted(found)


def surface(library):
    return ["# headers"] + public_headers() + ["# symbols"] + symbols(library)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("mode", choices=["record", "check"])
    p.add_argument("--library", required=True, type=Path)
    p.add_argument("--output", type=Path)
    p.add_argument("--baseline", type=Path)
    a = p.parse_args()
    current = surface(a.library)
    if a.mode == "record":
        if not a.output:
            p.error("record needs --output")
        a.output.parent.mkdir(parents=True, exist_ok=True)
        a.output.write_text("\n".join(current) + "\n")
        print(f"recorded {len(current) - 2} entries in {a.output}")
        return 0
    if not a.baseline:
        p.error("check needs --baseline")
    baseline = [l for l in a.baseline.read_text().splitlines() if l]
    removed = sorted(set(baseline) - set(current))
    added = sorted(set(current) - set(baseline))
    for line in added:
        print(f"added: {line}")
    for line in removed:
        print(f"REMOVED: {line}")
    print(f"{len(removed)} removed, {len(added)} added against {a.baseline.name}")
    return 1 if removed else 0


if __name__ == "__main__":
    sys.exit(main())
