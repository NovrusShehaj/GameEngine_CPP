#!/usr/bin/env python3
"""Exercise real LTO/PGO generate/train/use compiler flags on a small target."""
import argparse
from pathlib import Path
import subprocess
import tempfile


def run(*args):
    subprocess.run(list(map(str, args)), check=True, timeout=180)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--compiler", required=True)
    p.add_argument("--c-compiler", required=True)
    p.add_argument("--kind", required=True, choices=["GNU", "Clang"])
    a = p.parse_args()
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix="ge-pgo-") as temporary:
        work = Path(temporary)
        build = work / "build"
        profile = work / "profile"
        profile.mkdir()
        base = ["cmake", "-S", root / "tests/shipping_options", "-B", build, "-G", "Ninja",
                "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_CXX_COMPILER={a.compiler}",
                f"-DCMAKE_C_COMPILER={a.c_compiler}", "-DGAMEENGINE_ENABLE_LTO=ON"]
        # No silent fallback when the profile is absent.
        rejected = subprocess.run([str(x) for x in base] + ["-DGAMEENGINE_PGO=USE",
            f"-DGAMEENGINE_PROFILE_PATH={work / 'absent'}"], capture_output=True, timeout=180)
        if rejected.returncode == 0:
            raise RuntimeError("missing PGO profile incorrectly accepted")
        run(*base, "-DGAMEENGINE_PGO=GENERATE", f"-DGAMEENGINE_PROFILE_PATH={profile}")
        run("cmake", "--build", build)
        run(build / "profile_probe", "5")
        run(build / "profile_probe", "-2")
        use = profile
        if a.kind == "Clang":
            use = work / "game.profdata"
            run("llvm-profdata", "merge", f"-output={use}", *profile.glob("*.profraw"))
        elif not list(profile.rglob("*.gcda")):
            raise RuntimeError("training produced no GCC profile")
        # The untrained program must build too (and its main() shares a name
        # with the trained one's, which Clang reports like a stale profile).
        run(*base, "-DGAMEENGINE_PGO=USE", f"-DGAMEENGINE_PROFILE_PATH={use}")
        run("cmake", "--build", build)
        run(build / "profile_probe", "5")
        run(build / "profile_probe", "-2")
        # A really stale profile: change the probe's control flow after
        # training. GCC must refuse it; Clang cannot tell it from the case
        # above, so it must build and say so.
        run(*base, "-DGAMEENGINE_PGO=USE", f"-DGAMEENGINE_PROFILE_PATH={use}", "-DGE_PROBE_STALE=ON")
        stale = subprocess.run(["cmake", "--build", str(build)], capture_output=True, text=True,
                               timeout=180)
        output = stale.stdout + stale.stderr
        if a.kind == "GNU":
            if stale.returncode == 0 or "coverage-mismatch" not in output:
                raise RuntimeError("GCC accepted a stale profile:\n" + output)
        elif stale.returncode != 0 or "profile data may be out of date" not in output:
            raise RuntimeError("Clang did not build with a warning on a stale profile:\n" + output)
        print("stale profile:", "rejected" if a.kind == "GNU" else "warned", flush=True)


if __name__ == "__main__":
    main()
