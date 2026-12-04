"""Tests for test_report.py, the CI test report generator.

SPDX-License-Identifier: MIT
Copyright (C) 2026 RetroCore Labs

Run from src/tools:  python3 -m unittest -v test_test_report
(ctest runs it as the test "test_report").
"""

import os
import shutil
import tempfile
import unittest

import test_report

UNIT_OK = """PASS leb_u32
PASS decode_empty
2 tests, 0 failed; 9 checks, 0 failed
"""

UNIT_BAD = """PASS leb_u32
  FAIL tests/test_decode.c:12: x == 1
FAILED decode_empty
FAIL decode_empty
2 tests, 1 failed; 9 checks, 1 failed
"""

I32_OK = """i32.json:7: text format, not applicable
i32.json:9: assert_invalid of a text module whose converted binary is malformed (code -3): not applicable, counted as text
i32.json: passed 40 failed 0 text 2
"""

F32_BAD = """f32.json:120: assert_return: got 1, expected 2
f32.json: passed 10 failed 1 text 0
"""


class TempDir(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="wasmvm-report-test-")

    def tearDown(self):
        shutil.rmtree(self.dir)

    def put(self, name, text):
        path = os.path.join(self.dir, name)
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        return path


class UnitParse(TempDir):
    def test_every_test_by_name(self):
        tests, total = test_report.parse_unit(UNIT_OK.splitlines())
        self.assertEqual([("leb_u32", "PASS"), ("decode_empty", "PASS")], tests)
        self.assertEqual("2 tests, 0 failed; 9 checks, 0 failed", total)

    def test_failed_test_and_its_check(self):
        tests, _ = test_report.parse_unit(UNIT_BAD.splitlines())
        self.assertEqual(("decode_empty", "FAIL"), tests[1])

    def test_no_total_line_is_an_error(self):
        with self.assertRaises(test_report.ReportError):
            test_report.parse_unit(["PASS leb_u32"])


class SpecParse(TempDir):
    def test_counts_and_not_applicable_reasons(self):
        self.put("i32.json", "{}")
        self.put("i32.out.txt", I32_OK)
        files = test_report.parse_spec(self.dir)
        self.assertEqual(1, len(files))
        f = files[0]
        self.assertEqual("i32.wast", f["file"])
        self.assertEqual((40, 0, 2), (f["passed"], f["failed"], f["na"]))
        self.assertEqual([], f["failures"])
        self.assertEqual(["7", "9"], [c["line"] for c in f["na_cases"]])
        self.assertEqual("text-format", f["na_cases"][0]["rule"])
        self.assertEqual("converted-binary-malformed", f["na_cases"][1]["rule"])

    def test_failure_lines_are_kept(self):
        self.put("f32.json", "{}")
        self.put("f32.out.txt", F32_BAD)
        f = test_report.parse_spec(self.dir)[0]
        self.assertEqual(1, f["failed"])
        self.assertEqual([{"line": "120", "what": "assert_return: got 1, expected 2"}],
                         f["failures"])

    def test_not_applicable_count_must_match_the_listed_cases(self):
        self.put("i32.json", "{}")
        self.put("i32.out.txt", "i32.json: passed 1 failed 0 text 3\n")
        with self.assertRaises(test_report.ReportError):
            test_report.parse_spec(self.dir)

    def test_file_without_summary_is_broken(self):
        self.put("a.json", "{}")
        self.put("a.out.txt", "Segmentation fault\n")
        f = test_report.parse_spec(self.dir)[0]
        self.assertTrue(f["broken"])

    def test_file_that_did_not_convert_is_broken(self):
        self.put("b.w2j.txt", "b.wast:3: error\n")
        f = test_report.parse_spec(self.dir)[0]
        self.assertEqual("b.wast", f["file"])
        self.assertTrue(f["broken"])

    def test_empty_folder_is_an_error(self):
        with self.assertRaises(test_report.ReportError):
            test_report.parse_spec(self.dir)


class Report(TempDir):
    def make(self, unit, spec_files):
        self.put("unit.txt", unit)
        spec = os.path.join(self.dir, "spec")
        os.mkdir(spec)
        for name, text in spec_files.items():
            with open(os.path.join(spec, name + ".json"), "w", encoding="utf-8") as f:
                f.write("{}")
            with open(os.path.join(spec, name + ".out.txt"), "w", encoding="utf-8") as f:
                f.write(text)
        return test_report.build(os.path.join(self.dir, "unit.txt"), spec, "abc123", "2026-12-04")

    def test_green_report(self):
        rep = self.make(UNIT_OK, {"i32": I32_OK})
        self.assertTrue(rep["ok"])
        md = test_report.markdown(rep)
        self.assertIn("abc123", md)
        self.assertIn("2026-12-04", md)
        self.assertIn("| `leb_u32` | PASS |", md)
        self.assertIn("| `i32.wast` | 40 | 0 | 2 |", md)
        self.assertIn("i32.wast:7", md)
        self.assertIn("i32.wast:9", md)
        self.assertIn("**Totals:**", md)

    def test_badges_from_the_same_numbers(self):
        rep = self.make(UNIT_OK, {"i32": I32_OK, "f32": F32_BAD})
        b = test_report.badges(rep)
        self.assertEqual({"schemaVersion": 1, "label": "spec commands",
                          "message": "50 passed, 1 failed", "color": "red"}, b["spec"])
        self.assertEqual("2", b["spec-files"]["message"])
        self.assertEqual("2", b["not-applicable"]["message"])
        self.assertEqual("lightgrey", b["not-applicable"]["color"])
        self.assertEqual({"schemaVersion": 1, "label": "unit tests",
                          "message": "2 of 2 passed", "color": "brightgreen"}, b["unit"])

    def test_red_unit_makes_report_red(self):
        rep = self.make(UNIT_BAD, {"i32": I32_OK})
        self.assertFalse(rep["ok"])
        self.assertIn("FAIL", test_report.markdown(rep))

    def test_red_spec_makes_report_red(self):
        rep = self.make(UNIT_OK, {"f32": F32_BAD})
        self.assertFalse(rep["ok"])
        self.assertIn("f32.wast:120", test_report.markdown(rep))


if __name__ == "__main__":
    unittest.main()
