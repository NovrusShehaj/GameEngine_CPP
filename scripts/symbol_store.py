#!/usr/bin/env python3
"""Publish ELF debug symbols by GNU build ID; optionally strip a staged package.

Never run --strip on the build tree. The store is a standard GDB debug directory;
it can also be served by elfutils debuginfod (see docs/SHIPPING.md).
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile


def run(*args):
    return subprocess.check_output(args, text=True, stderr=subprocess.STDOUT)


def build_id(path):
    match = re.search(r"Build ID: ([0-9a-f]+)", run("readelf", "-n", str(path)))
    if not match:
        raise ValueError(f"missing ELF build ID: {path}")
    return match[1]


def publish(binary, store, strip=False):
    binary, store = Path(binary).resolve(), Path(store).resolve()
    identity = build_id(binary)
    dest = store / ".build-id" / identity[:2] / (identity[2:] + ".debug")
    dest.parent.mkdir(parents=True, exist_ok=True)
    # Atomic publish, without replacing a different artifact for the same ID.
    with tempfile.TemporaryDirectory(dir=dest.parent) as temporary:
        debug = Path(temporary) / "symbols.debug"
        run("objcopy", "--only-keep-debug", str(binary), str(debug))
        digest = hashlib.sha256(debug.read_bytes()).hexdigest()
        if dest.exists() and hashlib.sha256(dest.read_bytes()).hexdigest() != digest:
            raise ValueError("build ID collision or already stripped input")
        if not dest.exists():
            os.replace(debug, dest)
    if strip:
        run("objcopy", "--strip-debug", str(binary))
    return {"name": binary.name, "build_id": identity, "symbol_sha256": digest,
            "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
            "symbols": str(dest.relative_to(store))}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--store", required=True, type=Path)
    parser.add_argument("--strip", action="store_true")
    parser.add_argument("binaries", nargs="+", type=Path)
    args = parser.parse_args()
    records = [publish(binary, args.store, args.strip) for binary in args.binaries]
    print(json.dumps({"schema": 1, "symbols": records}, indent=2))


if __name__ == "__main__":
    main()
