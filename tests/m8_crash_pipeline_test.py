#!/usr/bin/env python3
"""M8-02 end to end: a stripped shipping binary crashes and is symbolicated.

publish symbols + strip (symbol_store.py) -> run the stripped geserver with
--crash-test -> in-process *.gecrash report -> submit (crash_report.py) ->
crash intake -> symbols fetched by build ID from the symbol server
(debuginfod protocol) -> function, file and line for the faulting frame.

Usage: m8_crash_pipeline_test.py --binary build/.../geserver
"""
import argparse
import json
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest
import urllib.error
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / "scripts"
BINARY = None


def start(command, ready_pattern, log):
    with log.open("w") as output:
        process = subprocess.Popen(command, stdout=output, stderr=subprocess.STDOUT)
    deadline = time.monotonic() + 20
    while time.monotonic() < deadline:
        text = log.read_text() if log.exists() else ""
        for word in text.split():
            if word.startswith("http://") and ready_pattern in word:
                return process, word
        if process.poll() is not None:
            raise RuntimeError(f"{command[1]} exited: {text}")
        time.sleep(0.05)
    process.kill()
    raise RuntimeError(f"{command[1]} did not start")


class CrashPipeline(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix="ge-m8-crash-")
        work = Path(cls.temp.name)
        cls.work = work
        stage = work / "stage"
        stage.mkdir()
        cls.stripped = stage / BINARY.name
        shutil.copy2(BINARY, cls.stripped)
        published = subprocess.run([sys.executable, SCRIPTS / "symbol_store.py", "--store",
                                    work / "store", "--strip", cls.stripped],
                                   check=True, capture_output=True, text=True, timeout=120)
        cls.manifest = json.loads(published.stdout)["symbols"][0]
        cls.processes = []
        cls.symbols_process, cls.symbol_url = start(
            [sys.executable, SCRIPTS / "symbol_server.py", "--store", work / "store",
             "--port", "0"], "127.0.0.1", work / "symbols.log")
        cls.processes.append(cls.symbols_process)
        cls.intake_process, cls.intake_url = start(
            [sys.executable, SCRIPTS / "crash_intake.py", "--directory", work / "intake",
             "--symbol-server", cls.symbol_url, "--port", "0"], "/v1/crash", work / "intake.log")
        cls.processes.append(cls.intake_process)

    @classmethod
    def tearDownClass(cls):
        for process in cls.processes:
            process.terminate()
            process.wait(timeout=10)
        cls.temp.cleanup()

    def crash(self, kind, expected_signal):
        directory = self.work / f"crashes-{kind}"
        result = subprocess.run([self.stripped, "--crash-dir", directory, "--crash-test", kind],
                                capture_output=True, timeout=60)
        # The process still dies by the original signal (the OS dump happens).
        self.assertEqual(result.returncode, -expected_signal, result.stderr[-500:])
        reports = list(directory.glob("*.gecrash"))
        self.assertEqual(len(reports), 1)
        submitted = subprocess.run([sys.executable, SCRIPTS / "crash_report.py", "submit",
                                    "--report", reports[0], "--url", self.intake_url],
                                   check=True, capture_output=True, text=True, timeout=120)
        report_id = json.loads(submitted.stdout)["id"]
        with urllib.request.urlopen(f"{self.intake_url}/{report_id}", timeout=30) as response:
            return json.loads(response.read())

    def assertFrame(self, result, function_part, file_name):
        # The function itself or, after LTO inlining, any frame of its chain.
        frames = [f for f in result["frames"]
                  if any(function_part in name for name in [f["function"] or ""] + f["inline_chain"])]
        self.assertTrue(frames, json.dumps(result["frames"], indent=1)[:3000])
        frame = frames[0]
        self.assertEqual(frame["symbols_from"], "symbol-server")
        self.assertEqual(frame["build_id"], self.manifest["build_id"])
        self.assertTrue(frame["file"] and frame["file"].endswith(file_name), frame)
        self.assertGreater(frame["line"] or 0, 0)
        return frame

    def test_segfault_symbolicated_from_symbol_server(self):
        result = self.crash("segv", signal.SIGSEGV)
        self.assertEqual(result["signal"], "11 SIGSEGV")
        self.assertEqual(result["fault_address"], "0x0")
        # Frame 0 is the faulting instruction itself, not the handler.
        self.assertIn("geCrashTestSegfault", result["frames"][0]["function"] or "")
        self.assertFrame(result, "geCrashTestSegfault", "crash_handler.cpp")
        self.assertFrame(result, "main", "server_main.cpp")

    def test_uncaught_exception_records_the_reason(self):
        # The message spans two lines. The report is one field per line, so
        # an unescaped line break made it unparseable ("unknown report
        # field: that"), and submit refused it.
        result = self.crash("uncaught", signal.SIGABRT)
        self.assertEqual(result["reason"],
                         "uncaught exception: crash test: uncaught exception\n"
                         "that spans two lines")
        self.assertFrame(result, "geCrashTestUncaught", "crash_handler.cpp")

    def test_worker_thread_stack_overflow_is_reported(self):
        # A stack overflow leaves no stack for the handler, and a signal stack
        # is per thread: a job-system worker without its own died unreported.
        result = self.crash("worker-stack", signal.SIGSEGV)
        self.assertEqual(result["signal"], "11 SIGSEGV")
        self.assertFrame(result, "geCrashTestRecurse", "crash_handler.cpp")

    def test_abort(self):
        result = self.crash("abort", signal.SIGABRT)
        self.assertEqual(result["signal"], "6 SIGABRT")
        self.assertFrame(result, "geCrashTestAbort", "crash_handler.cpp")

    def test_stripped_binary_has_no_debug_info(self):
        sections = subprocess.run(["readelf", "-S", self.stripped], capture_output=True,
                                  text=True, check=True).stdout
        self.assertNotIn(".debug_info", sections)

    def test_intake_rejects_malformed_and_oversized_reports(self):
        for body, status in ((b"not a report", 400), (b"gecrash 1\nframe 0x1 exact\n", 400),
                             (b"gecrash 1\nbogus field\nend\n", 400),
                             (b"x" * (256 * 1024 + 1), 413)):
            request = urllib.request.Request(self.intake_url, data=body, method="POST")
            with self.assertRaises(urllib.error.HTTPError) as caught:
                urllib.request.urlopen(request, timeout=30)
            self.assertEqual(caught.exception.code, status)
            caught.exception.close()

    def test_symbol_server_rejects_bad_and_unknown_ids(self):
        for path, status in (("buildid/zz/debuginfo", 400), ("buildid/" + "a" * 40 + "/debuginfo", 404),
                             ("buildid/" + "a" * 40 + "/executable", 404), ("../etc/passwd", 404)):
            with self.assertRaises(urllib.error.HTTPError) as caught:
                urllib.request.urlopen(f"{self.symbol_url}/{path}", timeout=30)
            self.assertEqual(caught.exception.code, status)
            caught.exception.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", required=True, type=Path)
    args, rest = parser.parse_known_args()
    BINARY = args.binary.resolve(strict=True)
    unittest.main(argv=[sys.argv[0]] + rest)
