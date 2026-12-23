#!/usr/bin/env python3
"""Real ELF symbol publication + stripped-executable crash symbolication test."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


def run(*command, **kwargs):
    return subprocess.run(list(map(str, command)), check=True, capture_output=True,
                          text=True, timeout=120, **kwargs)


class ShippingTools(unittest.TestCase):
    def test_symbol_store_and_real_core(self):
        with tempfile.TemporaryDirectory(prefix="ge-m8-symbols-") as temporary:
            work = Path(temporary)
            source, binary, core = work / "probe.cpp", work / "probe", work / "core"
            source.write_text('''#include <csignal>
[[gnu::noinline]] void geShippingCrashProbe() { __builtin_trap(); }
int main() { geShippingCrashProbe(); }
''')
            run("c++", "-g", "-O0", "-Wl,--build-id=sha1", source, "-o", binary)
            environment = os.environ.copy()
            environment["DEBUGINFOD_URLS"] = ""
            run("gdb", "--nx", "--nh", "--batch", "-iex", "set auto-load off",
                "-ex", "run", "-ex", f"generate-core-file {core}", binary, env=environment)
            self.assertTrue(core.exists())
            store = work / "symbols"
            result = run(sys.executable, ROOT / "scripts/symbol_store.py", "--store", store,
                         "--strip", binary)
            record = json.loads(result.stdout)["symbols"][0]
            self.assertTrue((store / record["symbols"]).is_file())
            digest = hashlib.sha256(binary.read_bytes()).hexdigest()
            report = work / "report.json"
            run(sys.executable, ROOT / "scripts/crash_report.py", "--dump", core,
                "--executable", binary, "--symbols", store, "--expected-sha256", digest,
                "--output", report)
            trace = json.loads(report.read_text())["trace"]
            self.assertIn("geShippingCrashProbe", trace)
            self.assertIn("probe.cpp", trace)
            rejected = subprocess.run([sys.executable, str(ROOT / "scripts/crash_report.py"),
                "--dump", str(core), "--executable", str(binary), "--symbols", str(store),
                "--expected-sha256", "0" * 64, "--output", str(work / "wrong.json")],
                capture_output=True, timeout=20)
            self.assertNotEqual(rejected.returncode, 0)
            self.assertFalse((work / "wrong.json").exists())

    def test_versioned_llvm_symbolizer_is_found(self):
        # Ubuntu's llvm-NN packages install only llvm-symbolizer-NN, and the
        # addr2line fallback cannot read LTO line tables: CI's shipping build
        # symbolicated to no file or line until gecrash found the versioned one.
        sys.path.insert(0, str(ROOT / "scripts"))
        import gecrash
        with tempfile.TemporaryDirectory(prefix="ge-m8-symbolizer-") as directory:
            versioned = Path(directory) / "llvm-symbolizer-18"
            versioned.write_text("#!/bin/sh\n")
            versioned.chmod(0o755)
            saved = os.environ["PATH"]
            os.environ["PATH"] = directory
            try:
                self.assertEqual(gecrash.find_llvm_symbolizer(), str(versioned))
            finally:
                os.environ["PATH"] = saved

    def test_notice_integrity(self):
        run(sys.executable, ROOT / "scripts/audit_dependencies.py")


if __name__ == "__main__":
    unittest.main()
