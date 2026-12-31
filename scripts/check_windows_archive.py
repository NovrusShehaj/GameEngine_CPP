#!/usr/bin/env python3
"""Validate an actual shipping ZIP; on Windows run it without a developer PATH."""

import argparse
import hashlib
import json
import ntpath
import os
import secrets
import socket
from pathlib import Path
import stat
import subprocess
import tempfile
import zipfile


REQUIRED = {
    "bin/geserver.exe", "bin/geclients.exe", "bin/gedemo.exe", "bin/gefps.exe",
    "bin/gecook.exe", "bin/geeditor.exe", "bin/m7_capture.exe", "bin/capstone.gepak",
    # The x64 shipping preset uses vcpkg DLLs and an app-local MSVC runtime.
    "bin/glfw3.dll", "bin/libcrypto-3-x64.dll", "bin/msvcp140.dll", "bin/vcruntime140.dll",
    "lib/engine.lib", "lib/cmake/GameEngine/GameEngineConfig.cmake",
    "lib/cmake/GameEngine/GameEngineTargets.cmake", "include/core/version.h",
    "share/GameEngine/THIRD_PARTY_NOTICES.md", "share/GameEngine/docs/FIRST_GAME.md",
    "share/GameEngine/examples/first_game/CMakeLists.txt",
    "share/GameEngine/examples/first_game/main.cpp",
}
HELP_PROBES = (
    ("geserver", ["--no-crash-handler", "--help"], 0, "geserver - capstone a dedicated server"),
    ("gefps", ["--no-crash-handler", "--no-settings", "--help"], 0, "gefps - capstone a client"),
    ("geclients", ["--no-crash-handler"], 1, "usage: geclients"),
    ("gedemo", ["--no-crash-handler"], 1, "usage: gedemo"),
    ("gecook", ["--help"], 0, "usage: gecook"),
    ("geeditor", ["--help"], 0, "geeditor - gameengine editor"),
)


def archive_inventory(archive):
    """Return the one package root and relative file names; reject aliases."""
    names = {}
    components_by_key = {}
    files = set()
    for member in archive.infolist():
        # Windows ignores case, trailing dots and spaces, while ZIP does not.
        path = member.filename.rstrip("/")
        parts = path.split("/")
        if (not path or "\\" in path or
                any(part in ("", ".", "..") or any(c in part for c in '<>:"|?*')
                    or part.endswith((" ", "."))
                    or part.split(".", 1)[0].upper() in ("CON", "PRN", "AUX", "NUL",
                        *(f"COM{i}" for i in range(1, 10)), *(f"LPT{i}" for i in range(1, 10)))
                    for part in parts)):
            raise ValueError(f"unsafe ZIP path: {member.filename!r}")
        if stat.S_ISLNK(member.external_attr >> 16):
            raise ValueError(f"ZIP symlink: {member.filename!r}")
        key = path.casefold()
        if key in names:
            raise ValueError(f"duplicate ZIP path: {member.filename!r}")
        names[key] = path
        for i in range(1, len(parts) + 1):
            component_path = "/".join(parts[:i])
            other = components_by_key.setdefault(component_path.casefold(), component_path)
            if other != component_path:
                raise ValueError(f"case-alias ZIP path: {member.filename!r}")
        if not member.is_dir():
            files.add(path)
    # CPack emits a single enclosing directory; also accept a ZIP with bin/
    # at its root so a manually staged package can be verified.
    if "bin/geserver.exe" in files:
        root = ""
    else:
        roots = {path.split("/", 1)[0] for path in files}
        if len(roots) != 1:
            raise ValueError("ZIP must enclose exactly one GameEngine package")
        root = roots.pop() + "/"
    relative = {path[len(root):] for path in files if path.startswith(root)}
    missing = REQUIRED - relative
    if missing:
        raise ValueError("package missing: " + ", ".join(sorted(missing)))
    # No file may be an ancestor of another member (including implicit dirs).
    for path in names:
        components = path.split("/")
        for i in range(1, len(components)):
            ancestor = "/".join(components[:i])
            if ancestor in names and names[ancestor] in files:
                raise ValueError("ZIP has a file/directory conflict")
    return root, relative


def sha256_file(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def runtime_environment(work, inherited):
    """No inherited vcpkg/compiler paths, user state, or other environment."""
    system = inherited.get("SystemRoot") or inherited.get("SYSTEMROOT")
    if not system:
        raise RuntimeError("Windows SystemRoot is unavailable")
    profile = work / "isolated profile"
    appdata, local, temporary = profile / "Roaming", profile / "Local", work / "temp"
    for directory in (appdata, local, temporary):
        directory.mkdir(parents=True)
    return {
        "SystemRoot": system, "WINDIR": system,
        "PATH": ntpath.join(system, "System32") + ";" + system,
        "TEMP": str(temporary), "TMP": str(temporary),
        "USERPROFILE": str(profile), "APPDATA": str(appdata), "LOCALAPPDATA": str(local),
    }


def probe(bin_dir, name, args, work, env, expected=0, marker=None):
    command = [str(bin_dir / (name + ".exe")), *args]
    result = subprocess.run(command, cwd=work, env=env, stdin=subprocess.DEVNULL,
                            capture_output=True,
                            text=True, errors="replace", timeout=180, check=False)
    print(name, "exit", result.returncode, flush=True)
    output = result.stdout + result.stderr
    if result.returncode != expected or (marker and marker.casefold() not in output.casefold()):
        raise RuntimeError(f"{name} failed startup/runtime probe ({result.returncode}):\n{output}")
    return {"program": name, "exit_code": result.returncode}


def run_local_match(bin_dir, cwd, work, env):
    # Fresh synthetic credentials only. Never scan listeners or bind a public
    # address. The hosted job owns this fresh loopback UDP port for the test.
    with tempfile.TemporaryDirectory(dir=work, prefix="synthetic-match-") as directory:
        match = Path(directory)
        accounts = match / "accounts.txt"
        accounts.write_text("".join(f"{i} {secrets.token_hex(32)}\n" for i in range(1, 11)),
                            encoding="ascii")
        recording = match / "recording"
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as reservation:
            reservation.bind(("127.0.0.1", 0))
            port = reservation.getsockname()[1]
        probes = [probe(
            bin_dir, "geserver",
            ["--accounts", str(accounts), "--bind", "127.0.0.1", "--port", str(port),
             "--bots", "--rounds", "1", "--round-seconds", "25", "--buy-seconds", "1",
             "--exit-after-match", "--no-crash-handler", "--record", str(recording)],
            cwd, dict(env, GE_SERVER_KEY=secrets.token_hex(32)), marker="match finished:")]
        # The server's archive-relative capstone.gepak and recording must also
        # be usable by the independent replay program, not just load DLLs.
        replay = recording.with_suffix(".0.gedemo")
        if not replay.is_file():
            raise RuntimeError("packaged server did not create the expected replay")
        probes.append(probe(bin_dir, "gedemo", ["--no-crash-handler", str(replay)],
                            cwd, env, marker='"finished":true'))
        return probes


def validate_capture(path):
    document = json.loads(path.read_text(encoding="utf-8"))
    paths = document.get("paths", [])
    if (document.get("passed") is not True or len(paths) != 2 or
            any(entry.get("passed") is not True for entry in paths) or
            {entry.get("path") for entry in paths} != {"fly-through", "drive-through"}):
        raise RuntimeError("strict fly-through/drive-through capture did not pass")
    return document


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", type=Path, required=True)
    parser.add_argument("--work", type=Path, required=True,
                        help="new empty work path; creates relocated package and evidence")
    parser.add_argument("--inspect-only", action="store_true",
                        help="portable archive structure/CRC check; never run binaries")
    args = parser.parse_args()
    if not args.inspect_only and os.name != "nt":
        parser.error("runtime verification requires Windows; --inspect-only is not a runtime pass")
    archive_path = args.archive.resolve(strict=True)
    work = args.work.resolve()
    work.mkdir(parents=True, exist_ok=False)
    report = {"archive": archive_path.name, "sha256": sha256_file(archive_path),
              "mode": "archive-only" if args.inspect_only else "windows-runtime",
              "status": "failed", "probes": []}
    try:
        with zipfile.ZipFile(archive_path) as archive:
            root, relative = archive_inventory(archive)
            report["file_count"] = len(relative)
            report["dlls"] = sorted(name for name in relative if name.lower().endswith(".dll"))
            bad = archive.testzip()
            if bad:
                raise ValueError(f"ZIP CRC failed: {bad}")
            if not args.inspect_only:
                relocated = work / "relocated Windows SDK"
                relocated.mkdir()
                archive.extractall(relocated)
        if not args.inspect_only:
            cwd = work / "unrelated launch directory"
            cwd.mkdir()
            env = runtime_environment(work, os.environ)
            bin_dir = relocated / root / "bin"
            for program, options, expected, marker in HELP_PROBES:
                report["probes"].append(probe(bin_dir, program, options, cwd, env, expected, marker))
            report["probes"].extend(run_local_match(bin_dir, cwd, work, env))
            capture = work / "capture"
            report["probes"].append(probe(
                bin_dir, "m7_capture",
                ["--mode", "both", "--seconds", "0.5", "--warmup", "0.5", "--strict",
                 "--output", str(capture)], cwd, env))
            validate_capture(capture / "capture_report.json")
        report["status"] = "passed"
    except Exception as error:
        report["error"] = str(error)
        raise
    finally:
        (work / "archive-verification.json").write_text(
            json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
