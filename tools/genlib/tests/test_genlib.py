"""Tests for tools/genlib. Run: python -m unittest discover -s tools/genlib/tests"""

from __future__ import annotations

import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import yaml  # noqa: E402

from genlib import driver  # noqa: E402
from genlib.unique_yaml import UniqueKeyLoader  # noqa: E402

OWNED = (("gen", "*.hpp"),)
COMMAND = "python tools/x/gen.py"


class SyncTest(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.out = Path(tmp.name)

    def sync(self, outputs: dict[str, str], check: bool) -> tuple[int, str, str]:
        stdout, stderr = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
            code = driver.sync(outputs, self.out, OWNED, check, COMMAND)
        return code, stdout.getvalue(), stderr.getvalue()

    def test_write_mode_writes_new_files_with_lf_and_reports_them(self):
        code, out, err = self.sync({"gen/a.hpp": "a\nb\n", "docs/b.md": "x\n"}, check=False)
        self.assertEqual((code, err), (0, ""))
        self.assertEqual(out, "updated: gen/a.hpp\nupdated: docs/b.md\n")
        self.assertEqual((self.out / "gen/a.hpp").read_bytes(), b"a\nb\n")
        self.assertEqual((self.out / "docs/b.md").read_bytes(), b"x\n")

    def test_check_mode_reports_stale_files_writes_nothing_and_fails(self):
        (self.out / "gen").mkdir()
        (self.out / "gen/a.hpp").write_text("old\n", encoding="utf-8")
        code, out, err = self.sync({"gen/a.hpp": "new\n", "gen/b.hpp": "b\n"}, check=True)
        self.assertEqual(code, 1)
        self.assertEqual(out, "stale: gen/a.hpp\nstale: gen/b.hpp\n")
        self.assertEqual(err, f"Run `{COMMAND}` and commit the result.\n")
        self.assertEqual((self.out / "gen/a.hpp").read_text(encoding="utf-8"), "old\n")
        self.assertFalse((self.out / "gen/b.hpp").exists())

    def test_current_files_pass_in_both_modes_and_crlf_counts_as_current(self):
        (self.out / "gen").mkdir()
        (self.out / "gen/a.hpp").write_bytes(b"a\r\nb\r\n")
        for check in (True, False):
            with self.subTest(check=check):
                self.assertEqual(self.sync({"gen/a.hpp": "a\nb\n"}, check), (0, "", ""))
        self.assertEqual((self.out / "gen/a.hpp").read_bytes(), b"a\r\nb\r\n")

    def test_orphans_in_owned_folders_fail_check_and_are_removed_in_write_mode(self):
        (self.out / "gen").mkdir()
        (self.out / "other").mkdir()
        for name in ("gen/a.hpp", "gen/old.hpp", "gen/notes.txt", "other/old.hpp"):
            (self.out / name).write_text("a\n", encoding="utf-8")
        outputs = {"gen/a.hpp": "a\n"}
        self.assertEqual(self.sync(outputs, check=True),
                         (1, "orphan: gen/old.hpp\n", f"Run `{COMMAND}` and commit the result.\n"))
        self.assertTrue((self.out / "gen/old.hpp").exists())
        self.assertEqual(self.sync(outputs, check=False), (0, "removed: gen/old.hpp\n", ""))
        self.assertFalse((self.out / "gen/old.hpp").exists())
        # Files outside the owned folders, or not matching the pattern, are left alone.
        self.assertTrue((self.out / "gen/notes.txt").exists())
        self.assertTrue((self.out / "other/old.hpp").exists())
        self.assertEqual(self.sync(outputs, check=True), (0, "", ""))

    def test_stale_lines_come_before_orphan_lines(self):
        (self.out / "gen").mkdir()
        (self.out / "gen/zz.hpp").write_text("z\n", encoding="utf-8")
        code, out, _ = self.sync({"gen/a.hpp": "a\n"}, check=True)
        self.assertEqual((code, out), (1, "stale: gen/a.hpp\norphan: gen/zz.hpp\n"))

    def test_missing_owned_folder_is_not_an_error(self):
        self.assertEqual(self.sync({}, check=True), (0, "", ""))


class ArgParserTest(unittest.TestCase):
    def test_defaults_and_hidden_options(self):
        parser = driver.arg_parser("Doc.", Path("defs"), Path("root"))
        args = parser.parse_args([])
        self.assertEqual((args.check, args.defs, args.out), (False, Path("defs"), Path("root")))
        args = parser.parse_args(["--check", "--defs", "d", "--out", "o"])
        self.assertEqual((args.check, args.defs, args.out), (True, Path("d"), Path("o")))
        text = parser.format_help()
        self.assertIn("--check", text)
        self.assertNotIn("--defs", text)
        self.assertNotIn("--out", text)

    def test_a_generator_can_add_its_own_option(self):
        parser = driver.arg_parser("Doc.", Path("defs"), Path("root"))
        parser.add_argument("--vendor", type=Path, default=Path("v"))
        self.assertEqual(parser.parse_args(["--vendor", "w"]).vendor, Path("w"))


class ReadTextTest(unittest.TestCase):
    def test_normalize_and_read_text(self):
        self.assertEqual(driver.normalize("a\r\nb\nc\r\n"), "a\nb\nc\n")
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "f.md"
            self.assertEqual(driver.read_text(path), "")
            path.write_bytes(b"x\r\ny\r\n")
            self.assertEqual(driver.read_text(path), "x\ny\n")


class UniqueKeyLoaderTest(unittest.TestCase):
    def load(self, text: str):
        return yaml.load(text, Loader=UniqueKeyLoader)

    def test_plain_mappings_load_as_with_safe_load(self):
        text = "a: 1\nb: [x, {c: 2}]\nd: {e: null}\n"
        self.assertEqual(self.load(text), yaml.safe_load(text))

    def test_duplicate_keys_are_refused_at_any_depth(self):
        for text in ("a: 1\na: 2\n", "outer:\n  x: 1\n  x: 1\n", "- {k: 1, k: 2}\n", "1: a\n1: b\n"):
            with self.subTest(text=text):
                with self.assertRaises(yaml.constructor.ConstructorError) as ctx:
                    self.load(text)
                self.assertIn("found duplicate key", str(ctx.exception))

    def test_the_message_names_the_key(self):
        with self.assertRaisesRegex(yaml.constructor.ConstructorError, "found duplicate key 'speed'"):
            self.load("speed: 1\nother: 2\nspeed: 3\n")

    def test_merge_keys_may_be_overridden_and_repeated(self):
        text = ("base: &base {a: 1, b: 2}\n"
                "more: &more {c: 3}\n"
                "item:\n  <<: *base\n  b: 5\n"
                "both:\n  <<: [*base, *more]\n  a: 9\n")
        self.assertEqual(self.load(text), yaml.safe_load(text))
        self.assertEqual(self.load(text)["item"], {"a": 1, "b": 5})
        self.assertEqual(self.load(text)["both"], {"a": 9, "b": 2, "c": 3})

    def test_a_duplicate_next_to_a_merge_key_is_still_refused(self):
        with self.assertRaisesRegex(yaml.constructor.ConstructorError, "found duplicate key 'b'"):
            self.load("base: &base {a: 1}\nitem:\n  <<: *base\n  b: 1\n  b: 2\n")

    def test_unhashable_keys_are_left_to_pyyaml(self):
        with self.assertRaises(yaml.constructor.ConstructorError) as ctx:
            self.load("? [a, b]\n: 1\n")
        self.assertNotIn("duplicate", str(ctx.exception))

    def test_the_loader_is_safe(self):
        with self.assertRaises(yaml.constructor.ConstructorError):
            self.load("!!python/object/apply:os.system ['true']\n")


if __name__ == "__main__":
    unittest.main()
