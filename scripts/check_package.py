#!/usr/bin/env python3
"""Consume and run a relocated installed SDK from a separate build directory."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys


def run(command, **kwargs):
    print("+", " ".join(map(str, command)), flush=True)
    subprocess.run(list(map(str, command)), check=True, timeout=300, **kwargs)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--prefix", type=Path, required=True)
    p.add_argument("--work", type=Path, required=True)
    p.add_argument("--dependency-prefix", action="append", default=[], type=Path,
                   help="where the SDK's dependencies (GLFW, GLM, FreeType) live if not on the system")
    p.add_argument("--require-tutorial", action="store_true",
                   help="fail rather than skip playing the installed tutorial without a display")
    a = p.parse_args()
    prefix = a.prefix.resolve(strict=True)
    work = a.work.resolve()
    work.mkdir(parents=True, exist_ok=True)
    suffix = ".exe" if os.name == "nt" else ""
    required = ["bin/geserver" + suffix, "bin/geclients" + suffix, "bin/gedemo" + suffix,
                "bin/m7_capture" + suffix, "bin/capstone.gepak",
                "share/GameEngine/THIRD_PARTY_NOTICES.md", "include/gameplay/save_system.h",
                "include/core/version.h", "include/scripting/lua_sandbox.h",
                "share/GameEngine/mods/announcer.lua", "share/GameEngine/docs/FIRST_GAME.md",
                "share/GameEngine/docs/images/first-game.png"]
    for name in required:
        if not (prefix / name).is_file():
            raise ValueError(f"package missing {name}")
    example = prefix / "share/GameEngine/examples/first_game"
    build = work / "first-game"
    run(["cmake", "-S", example, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
         "-DCMAKE_PREFIX_PATH=" + ";".join(str(x) for x in [prefix, *a.dependency_prefix])])
    run(["cmake", "--build", build, "--parallel", "2"])
    # The tutorial is a windowed game: play it to the end where there is a
    # display (CI uses xvfb-run), otherwise building it is the check.
    if os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY") or os.name == "nt":
        run([build / ("first_game" + suffix), "--autoplay", "--frames", "3000"], cwd=work)
    elif a.require_tutorial:
        raise RuntimeError("relocated tutorial must be played: configure a display (e.g. xvfb-run)")
    else:
        print("no display: tutorial built but not run", flush=True)
    # Every bundled shared library carries its notice.
    run([sys.executable, Path(__file__).resolve().parent / "audit_dependencies.py",
         "--package", prefix, "--json", work / "license-audit.json"])
    run([prefix / "bin" / ("m7_capture" + suffix), "--mode", "both", "--seconds", "0.5",
         "--warmup", "0.5", "--strict", "--output", work / "capture"], cwd=work)
    # Manifest contains all staged files and hashes, including runtime DLLs/so's.
    files = [{"path": f.relative_to(prefix).as_posix(),
              "sha256": hashlib.sha256(f.read_bytes()).hexdigest()}
             for f in sorted(prefix.rglob("*")) if f.is_file()]
    (work / "package-manifest.json").write_text(json.dumps({"schema": 1, "files": files}, indent=2) + "\n")
    print("Relocated SDK and headless capture passed; graphical clean-machine gates remain separate.")


if __name__ == "__main__":
    main()
