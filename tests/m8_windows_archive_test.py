#!/usr/bin/env python3
"""Test the archive contract and restricted launch environment without Windows."""

import json
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import check_windows_archive as validator


class ArchiveTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.work = Path(self.temporary.name)

    def make_zip(self, prefix="GameEngine SDK/", missing=None, extra=()):
        target = self.work / "package.zip"
        with zipfile.ZipFile(target, "w") as archive:
            for path in sorted(validator.REQUIRED - ({missing} if missing else set())):
                archive.writestr(prefix + path, b"fixture")
            for path in extra:
                archive.writestr(path, b"fixture")
        return target

    def test_root_and_flat_zip(self):
        for prefix in ("GameEngine SDK/", ""):
            with self.subTest(prefix=prefix), zipfile.ZipFile(self.make_zip(prefix)) as archive:
                root, names = validator.archive_inventory(archive)
                self.assertEqual(root, prefix)
                self.assertEqual(names, validator.REQUIRED)
                self.assertIsNone(archive.testzip())

    def test_missing_dynamic_dependency(self):
        with zipfile.ZipFile(self.make_zip(missing="bin/libcrypto-3-x64.dll")) as archive:
            with self.assertRaisesRegex(ValueError, "libcrypto"):
                validator.archive_inventory(archive)

    def test_windows_case_aliases(self):
        for member in ("GameEngine SDK/BIN/extra.txt", "GameEngine SDK/bin/GESERVER.exe"):
            with self.subTest(member=member), zipfile.ZipFile(self.make_zip(extra=[member])) as archive:
                with self.assertRaisesRegex(ValueError, "alias|duplicate"):
                    validator.archive_inventory(archive)

    def test_unsafe_windows_paths(self):
        for member in ("../outside", "C:/outside", "GameEngine SDK/bin/..\\escape",
                       "GameEngine SDK/bin/dot. ", "GameEngine SDK/bin/CON.txt",
                       "GameEngine SDK/bin/name:stream", "GameEngine SDK/bin/<bad>"):
            with self.subTest(member=member), zipfile.ZipFile(self.make_zip(extra=[member])) as archive:
                with self.assertRaisesRegex(ValueError, "unsafe ZIP path"):
                    validator.archive_inventory(archive)

    def test_file_directory_conflict(self):
        with zipfile.ZipFile(self.make_zip(extra=["GameEngine SDK/bin/gecook.exe/inside"])) as archive:
            with self.assertRaisesRegex(ValueError, "file/directory"):
                validator.archive_inventory(archive)

    def test_symlink_rejected(self):
        filename = self.make_zip()
        with zipfile.ZipFile(filename, "a") as archive:
            link = zipfile.ZipInfo("GameEngine SDK/bin/link")
            link.create_system = 3
            link.external_attr = (stat.S_IFLNK | 0o777) << 16
            archive.writestr(link, "target")
        with zipfile.ZipFile(filename) as archive:
            with self.assertRaisesRegex(ValueError, "symlink"):
                validator.archive_inventory(archive)

    def test_separate_clean_runtime_environment(self):
        env = validator.runtime_environment(
            self.work, {"SystemRoot": "C:\\Windows", "PATH": "C:\\vcpkg\\bin",
                        "VCPKG_ROOT": "C:\\vcpkg", "TOKEN": "secret"})
        self.assertEqual(env["PATH"], "C:\\Windows\\System32;C:\\Windows")
        self.assertNotIn("VCPKG_ROOT", env)
        self.assertNotIn("TOKEN", env)
        self.assertTrue(Path(env["TEMP"]).is_dir())
        self.assertTrue(Path(env["LOCALAPPDATA"]).is_relative_to(self.work))

    def test_launch_requires_expected_output_not_only_exit(self):
        command = self.work / "bin" / "geserver.exe"
        with patch.object(validator.subprocess, "run", return_value=subprocess.CompletedProcess(
                [str(command)], 0, "geserver - Capstone A dedicated server", "")) as invoked:
            out = validator.probe(command.parent, "geserver", ["--help"], self.work,
                                  {"PATH": "clean"}, 0, "capstone a")
        self.assertEqual(out, {"program": "geserver", "exit_code": 0})
        self.assertEqual(invoked.call_args.kwargs["env"], {"PATH": "clean"})
        self.assertEqual(invoked.call_args.args[0], [str(command), "--help"])
        with patch.object(validator.subprocess, "run", return_value=subprocess.CompletedProcess(
                [str(command)], 0, "unexpected stdout", "")):
            with self.assertRaises(RuntimeError):
                validator.probe(command.parent, "geserver", [], self.work, {}, 0, "usage")

    def test_match_binds_loopback_and_discards_synthetic_material(self):
        commands = []
        fixture_paths = []

        def fake_probe(bin_dir, program, args, cwd, env, expected=0, marker=None):
            commands.append((program, args, env, marker))
            if program == "geserver":
                self.assertEqual(args[args.index("--bind") + 1], "127.0.0.1")
                accounts = Path(args[args.index("--accounts") + 1])
                fixture_paths.append(accounts)
                self.assertEqual(len(accounts.read_text().splitlines()), 10)
                self.assertEqual(len(env["GE_SERVER_KEY"]), 64)
                Path(args[args.index("--record") + 1] + ".0.gedemo").write_text("fixture")
            else:
                self.assertTrue(Path(args[-1]).is_file())
                fixture_paths.append(Path(args[-1]))
                self.assertNotIn("GE_SERVER_KEY", env)
            return {"program": program, "exit_code": 0}

        with patch.object(validator, "probe", side_effect=fake_probe):
            result = validator.run_local_match(self.work, self.work, self.work, {"PATH": "clean"})
        self.assertEqual([item["program"] for item in result], ["geserver", "gedemo"])
        self.assertEqual([item[3] for item in commands], ["match finished:", '"finished":true'])
        self.assertTrue(all(not path.exists() for path in fixture_paths))

    def test_capture_requires_both_successful_paths(self):
        file = self.work / "report.json"
        fly = {"path": "fly-through", "passed": True}
        drive = {"path": "drive-through", "passed": True}
        file.write_text(json.dumps({"passed": True, "paths": [fly, drive]}))
        self.assertTrue(validator.validate_capture(file)["passed"])
        for entries in ([fly, fly], [fly, {**drive, "passed": False}], [fly]):
            with self.subTest(entries=entries):
                file.write_text(json.dumps({"passed": True, "paths": entries}))
                with self.assertRaises(RuntimeError):
                    validator.validate_capture(file)


if __name__ == "__main__":
    unittest.main()
