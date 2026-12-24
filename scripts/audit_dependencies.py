#!/usr/bin/env python3
"""Dependency licence audit (M8-06). Checks notices; gives no legal verdict.

Source mode (default): every inventory entry's notice exists, is not truncated
and matches its recorded SHA-256, and every CPM package in
cmake/Dependencies.cmake is inventoried.

Package mode (--package PREFIX): every shared library a staged package ships
(lib/*.so*, bin/*.dll) belongs to an inventory entry (its "binaries" name
prefixes) whose notice is installed under share/GameEngine/licenses/. A
bundled binary with no notice fails the audit. The host package that provided
each library is recorded when the platform can say (pacman, dpkg), so the
release notes can state exact versions.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess


def source_audit(root, data):
    names = set()
    for entry in data["dependencies"]:
        if entry["name"] in names:
            raise ValueError("duplicate dependency")
        names.add(entry["name"])
        notice = root / entry["notice"]
        raw = notice.read_bytes()
        if len(raw) < 200 or hashlib.sha256(raw).hexdigest() != entry["sha256"]:
            raise ValueError(f"notice missing/truncated/changed: {entry['name']}")
    # Every adopted CPM package must have a retained notice, including middleware
    # nested in source distributions (separately inventoried above).
    text = (root / "cmake/Dependencies.cmake").read_text()
    aliases = {"joltphysics": "jolt", "basis_universal": "basisuniversal",
               "imgui": "dearimgui", "recastnavigation": "recastdetour"}
    known = {name.lower() for name in names}
    for name in re.findall(r"CPMAddPackage\(\s*NAME\s+([\w-]+)", text):
        if aliases.get(name.lower(), name.lower()) not in known:
            raise ValueError(f"dependency not inventoried: {name}")
    return len(names)


def host_package(path):
    """The OS package that owns a library on this machine, if knowable."""
    for tool, args in (("pacman", ["-Qo"]), ("dpkg", ["-S"])):
        if shutil.which(tool):
            try:
                out = subprocess.run([tool, *args, str(path)], capture_output=True, text=True,
                                     timeout=30)
            except (OSError, subprocess.TimeoutExpired):
                continue
            if out.returncode == 0 and out.stdout.strip():
                return out.stdout.strip().splitlines()[0]
    return None


def library_base(name):
    """libfoo.so.1.2 -> libfoo ; foo-3-x64.dll -> foo-3-x64"""
    if ".so" in name:
        return name.split(".so", 1)[0]
    return name[:-4] if name.lower().endswith(".dll") else name


def package_audit(root, data, prefix):
    licenses = prefix / "share/GameEngine/licenses"
    shipped = sorted({p for p in (prefix / "lib").glob("*.so*") if p.is_file() and not p.is_symlink()}
                     | {p for p in (prefix / "bin").glob("*.dll") if p.is_file()})
    report, missing = [], []
    for binary in shipped:
        base = library_base(binary.name).lower()
        entry = next((e for e in data["dependencies"]
                      if any(base == b.lower() or base.startswith(b.lower() + "-")
                             for b in e.get("binaries", []))), None)
        if entry is None:
            missing.append(f"{binary.name}: no inventory entry lists it")
            continue
        notice = licenses / Path(entry["notice"]).name
        if not notice.is_file() or hashlib.sha256(notice.read_bytes()).hexdigest() != entry["sha256"]:
            missing.append(f"{binary.name}: notice {notice.name} not installed or changed")
            continue
        source = Path("/usr/lib") / binary.name
        report.append({"binary": binary.name, "dependency": entry["name"],
                       "license": entry["license"], "notice": f"share/GameEngine/licenses/{notice.name}",
                       "sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
                       "host_package": host_package(source) if source.exists() else None})
    if not (prefix / "share/GameEngine/THIRD_PARTY_NOTICES.md").is_file():
        missing.append("share/GameEngine/THIRD_PARTY_NOTICES.md not installed")
    return report, missing


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--package", type=Path, help="audit a staged install prefix")
    parser.add_argument("--json", type=Path, help="write the package report here")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    data = json.loads((root / "docs/dependency-inventory.json").read_text())
    notices = source_audit(root, data)
    result = {"notices_verified": notices}
    if args.package:
        report, missing = package_audit(root, data, args.package.resolve(strict=True))
        result.update(bundled_binaries=report, unaccounted=missing,
                      binary_distribution_audit="pass" if not missing else "fail")
        if args.json:
            args.json.write_text(json.dumps(result, indent=2) + "\n")
        print(json.dumps(result, indent=2))
        return 0 if not missing else 1
    result["binary_distribution_audit"] = "run with --package on a staged install"
    print(json.dumps(result, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
