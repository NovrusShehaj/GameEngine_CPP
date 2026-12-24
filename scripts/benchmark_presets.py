#!/usr/bin/env python3
"""Benchmark gefps on every graphics quality preset (M8-03).

For each --gpu and each preset: a bots-only geserver, then gefps --autoplay in
a live match with --benchmark (frame times after a warmup) and a screenshot.
Window presets render the 3D scene at 1920x1080 (--render-size); `deck` uses
its own 1280x800. Results: <out>/<gpu>-<preset>.json and .png, plus summary.json.

  benchmark_presets.py --build build/shipping --out docs/evidence/m8/presets \
      --gpu intel --gpu nvidia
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
import time

PRESETS = ["competitive", "low", "medium", "high", "deck"]
GPU_ENV = {
    "intel": {},
    "nvidia": {"__NV_PRIME_RENDER_OFFLOAD": "1", "__GLX_VENDOR_LIBRARY_NAME": "nvidia",
               "__EGL_VENDOR_LIBRARY_FILENAMES": "/usr/share/glvnd/egl_vendor.d/10_nvidia.json"},
}


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def run_one(build, out, gpu, preset, seconds, work):
    games = build / "games/capstone_fps"
    accounts = work / "accounts.txt"
    accounts.write_text("".join(f"{i} {secrets.token_hex(32)}\n" for i in range(1, 3)))
    port = free_port()
    env = dict(os.environ, GE_SERVER_KEY=secrets.token_hex(32))
    log = work / f"server-{gpu}-{preset}.log"
    with log.open("w") as server_out:
        server = subprocess.Popen([games / "geserver", "--accounts", accounts, "--port", str(port),
                                   "--bots", "--round-seconds", "105", "--no-crash-handler"],
                                  env=env, stdin=subprocess.PIPE, stdout=server_out,
                                  stderr=subprocess.STDOUT)
    try:
        identity = None
        for _ in range(200):
            for line in log.read_text().splitlines():
                if line.startswith("listening ") and "identity=" in line:
                    identity = line.split("identity=")[1].strip()
            if identity:
                break
            time.sleep(0.05)
        if not identity:
            raise RuntimeError("server did not start")
        command = [games / "gefps", "--connect", f"127.0.0.1:{port}", "--accounts", accounts,
                   "--account", "1", "--server-key", identity, "--autoplay", "--no-settings",
                   "--quality", preset, "--benchmark", str(seconds), "--warmup", "5",
                   "--json", out / f"{gpu}-{preset}.json", "--screenshot", out / f"{gpu}-{preset}.png",
                   "--screenshot-at", str(5 + seconds / 2), "--timeout", str(seconds + 60),
                   "--no-crash-handler"]
        if preset != "deck":
            command += ["--render-size", "1920x1080"]
        result = subprocess.run(command, env=dict(os.environ, **GPU_ENV[gpu]), capture_output=True,
                                text=True, timeout=seconds + 120)
        if result.returncode != 0:
            raise RuntimeError(f"gefps {gpu} {preset} exit {result.returncode}: {result.stderr[-600:]}")
    finally:
        server.terminate()
        server.wait(timeout=10)
    return json.loads((out / f"{gpu}-{preset}.json").read_text())


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--build", required=True, type=Path)
    p.add_argument("--out", required=True, type=Path)
    p.add_argument("--gpu", action="append", choices=list(GPU_ENV), required=True)
    p.add_argument("--seconds", type=float, default=20)
    a = p.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    summary = []
    with tempfile.TemporaryDirectory(prefix="ge-presets-") as temp:
        for gpu in a.gpu:
            for preset in PRESETS:
                d = run_one(a.build.resolve(), a.out.resolve(), gpu, preset, a.seconds, Path(temp))
                row = {"gpu": gpu, "preset": preset, "renderer": d.get("gl_renderer"),
                       "render": f"{d.get('render_width')}x{d.get('render_height')}",
                       "mean_fps": d.get("mean_fps"), "one_percent_low_fps": d.get("one_percent_low_fps"),
                       "p99_frame_ms": d.get("p99_frame_ms"), "gpu_ms_last_frame": d.get("gpu_ms_last_frame")}
                summary.append(row)
                print(json.dumps(row), flush=True)
    (a.out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
