#!/usr/bin/env python3
"""M8-07: geserver runs sandboxed Lua mods through a real (bots-only) match.

The sample announcer mod sees every round and the match end; a hostile mod
that spins forever on every kill is cut off by its instruction budget, then
disabled, and the match still finishes. A mod that reaches for io/os is
refused at load and the server reports why.

Usage: m8_server_mods_test.py --server build/.../geserver
"""
import argparse
import json
import os
from pathlib import Path
import secrets
import socket
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def run_server(server, accounts, mods, timeout=240):
    env = dict(os.environ, GE_SERVER_KEY=secrets.token_hex(32))
    command = [str(server), "--accounts", str(accounts), "--port", str(free_port()), "--bots",
               "--rounds", "1",
               "--round-seconds", "25", "--buy-seconds", "1", "--exit-after-match",
               "--no-crash-handler"]
    for mod in mods:
        command += ["--mod", str(mod)]
    return subprocess.run(command, env=env, stdin=subprocess.DEVNULL, capture_output=True,
                          text=True, timeout=timeout)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--server", required=True, type=Path)
    args = parser.parse_args()
    failures = []
    with tempfile.TemporaryDirectory(prefix="ge-m8-mods-") as temp:
        work = Path(temp)
        accounts = work / "accounts.txt"
        accounts.write_text("".join(f"{i} {secrets.token_hex(32)}\n" for i in range(1, 11)))
        hostile = work / "hostile.lua"
        hostile.write_text("function on_kill() while true do end end\n")
        escape = work / "escape.lua"
        escape.write_text("function on_load() io.open('/etc/passwd') end\n")

        result = run_server(args.server, accounts,
                            [ROOT / "games/capstone_fps/mods/announcer.lua", hostile])
        out = result.stdout
        if result.returncode != 0:
            failures.append(f"server exit {result.returncode}: {result.stderr[-800:]}")
        for needle in ("mod announcer: announcer ready", "mod loaded: hostile.lua",
                       "mod announcer: round 1 to the", "mod announcer: match over",
                       "mod hostile: on_kill failed:",
                       "match finished:"):
            if needle not in out:
                failures.append(f"missing output: {needle!r}")
        # Instruction or wall-clock budget: under a sanitizer the 5 ms deadline
        # is reached first.
        if not any(f"mod hostile: on_kill failed: {kind} budget exceeded" in out
                   for kind in ("instruction", "time")):
            failures.append("the hostile mod was not stopped by a budget")
        stats = [json.loads(line)["server"] for line in out.splitlines()
                 if line.startswith('{"server"')]
        if not stats or not stats[0]["finished"]:
            failures.append("the match did not finish")

        refused = run_server(args.server, accounts, [escape], timeout=60)
        if refused.returncode == 0 or "cannot load mod" not in refused.stderr + refused.stdout:
            failures.append("a mod calling io.open was not refused")
        if "attempt to index a nil value (global 'io')" not in refused.stderr + refused.stdout:
            failures.append("the refusal did not name the missing io library")

    if failures:
        print("\n".join(failures))
        return 1
    print("server mods: sample and hostile mods behaved; io access refused")
    return 0


if __name__ == "__main__":
    sys.exit(main())
