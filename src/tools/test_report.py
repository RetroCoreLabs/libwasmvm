#!/usr/bin/env python3
"""test_report.py - the libwasmvm test report, made from a CI run's own output.

SPDX-License-Identifier: MIT
Copyright (C) 2026 RetroCore Labs

Usage:
  test_report.py --unit UNIT.txt --spec-dir WORK --commit SHA --date DATE
                 [--md OUT.md] [--json OUT.json] [--badges DIR]

  UNIT.txt   the output of `wasmvm_unit_tests --results`: one "PASS name" or
             "FAIL name" line per test, then the total line
             "N tests, F failed; C checks, X failed".
  WORK       the work folder of src/tools/run-spec.sh: for each spec file
             NAME.wast it holds NAME.json (converted by wast2json),
             NAME.w2j.txt (the converter's messages) and NAME.out.txt (the
             output of `wasmvm_wast -v NAME.json`).

DIR gets the shields.io endpoint badges spec.json, spec-files.json,
not-applicable.json and unit.json, made from the same numbers (the README
shows them through img.shields.io/endpoint; CI publishes them on Pages).

Nothing in the report is typed by hand: every number comes from those files.

Every command the runner counts as "text" (not applicable) is printed by it
on a line of its own, and each such line names one of two general rules
(the header comment of src/tools/wasmvm_wast.c):

  text-format                 assert_malformed / assert_invalid of a TEXT
                              module: a test of a text-format reader;
                              libwasmvm reads only the binary format.
  converted-binary-malformed  assert_invalid of a module written as text in
                              the .wast whose binary, made by the converter
                              and not by the suite, breaks a binary-format
                              rule, so it cannot test the validation rule.

The count on the summary line must equal the number of listed cases; a
difference stops the report (ReportError), so no case is counted silently.

Exit code: 0 when every test passed and nothing is broken, 1 when a test
failed or a spec file is broken, 2 when the input cannot be read.
"""

import argparse
import json
import os
import re
import sys

RULES = {
    "text-format": "assert_malformed / assert_invalid of a text-format module: it tests a "
                   "text-format reader, and libwasmvm reads only the binary format",
    "converted-binary-malformed": "assert_invalid of a module written as text in the .wast "
                                  "whose converted binary (made by wast2json, not by the "
                                  "suite) breaks a binary-format rule, so it cannot test "
                                  "the validation rule it was written for",
}

UNIT_LINE = re.compile(r"^(PASS|FAIL) (\S+)$")
UNIT_TOTAL = re.compile(r"^\d+ tests, \d+ failed; \d+ checks, \d+ failed$")
SPEC_SUMMARY = re.compile(r"^(\S+)\.json: passed (\d+) failed (\d+) text (\d+)$")
SPEC_LINE = re.compile(r"^(\S+)\.json:(\d+|\?): (.*)$")


class ReportError(Exception):
    """The input does not have the shape the runners write."""


def parse_unit(lines):
    """Return ([(name, PASS|FAIL), ...], total line) from wasmvm_unit_tests --results."""
    tests = []
    total = None
    for line in lines:
        line = line.rstrip("\n")
        m = UNIT_LINE.match(line)
        if m:
            tests.append((m.group(2), m.group(1)))
        elif UNIT_TOTAL.match(line):
            total = line
    if total is None:
        raise ReportError("unit output has no total line (did the runner crash?)")
    return tests, total


def _na_rule(what):
    if what == "text format, not applicable":
        return "text-format"
    if what.startswith("assert_invalid of a text module whose converted binary is malformed"):
        return "converted-binary-malformed"
    return None


def parse_spec(work):
    """Return one dict per spec file found in the run-spec.sh work folder."""
    names = set()
    for entry in os.listdir(work):
        for suffix in (".out.txt", ".w2j.txt", ".json"):
            if entry.endswith(suffix):
                names.add(entry[: -len(suffix)])
    if not names:
        raise ReportError("no spec results in " + work)
    files = []
    for name in sorted(names):
        f = {"file": name + ".wast", "passed": 0, "failed": 0, "na": 0, "broken": False,
             "failures": [], "na_cases": [], "note": ""}
        out = os.path.join(work, name + ".out.txt")
        if not os.path.exists(os.path.join(work, name + ".json")) or not os.path.exists(out):
            f["broken"] = True
            f["note"] = "wast2json could not convert it, or the runner did not run"
            files.append(f)
            continue
        summary = None
        with open(out, encoding="utf-8", errors="replace") as fh:
            for line in fh:
                line = line.rstrip("\n")
                s = SPEC_SUMMARY.match(line)
                if s:
                    summary = s
                    continue
                m = SPEC_LINE.match(line)
                if not m:
                    continue
                rule = _na_rule(m.group(3))
                if rule is not None:
                    f["na_cases"].append({"line": m.group(2), "rule": rule})
                else:
                    f["failures"].append({"line": m.group(2), "what": m.group(3)})
        if summary is None:
            f["broken"] = True
            f["note"] = "the runner stopped without a summary line"
            files.append(f)
            continue
        f["passed"] = int(summary.group(2))
        f["failed"] = int(summary.group(3))
        f["na"] = int(summary.group(4))
        if f["na"] != len(f["na_cases"]):
            raise ReportError("%s: summary says %d not applicable but %d are listed"
                              % (f["file"], f["na"], len(f["na_cases"])))
        files.append(f)
    return files


def build(unit_path, spec_dir, commit, date):
    """Read both outputs and return the whole report as one dict."""
    with open(unit_path, encoding="utf-8", errors="replace") as fh:
        tests, unit_total = parse_unit(fh.readlines())
    spec = parse_spec(spec_dir)
    totals = {
        "unit_tests": len(tests),
        "unit_failed": sum(1 for _, r in tests if r == "FAIL"),
        "spec_files": len(spec),
        "spec_broken": sum(1 for f in spec if f["broken"]),
        "spec_passed": sum(f["passed"] for f in spec),
        "spec_failed": sum(f["failed"] for f in spec),
        "spec_na": sum(f["na"] for f in spec),
    }
    for rule in RULES:
        totals["spec_na_" + rule] = sum(
            1 for f in spec for c in f["na_cases"] if c["rule"] == rule)
    ok = (totals["unit_failed"] == 0 and totals["spec_failed"] == 0
          and totals["spec_broken"] == 0
          and re.match(r"^\d+ tests, 0 failed; \d+ checks, 0 failed$", unit_total) is not None)
    return {"commit": commit, "date": date, "ok": ok, "unit_total": unit_total,
            "unit": [{"name": n, "result": r} for n, r in tests], "spec": spec,
            "totals": totals, "rules": RULES}


def badges(rep):
    """shields.io endpoint badge files (name -> JSON object), from the same numbers."""
    t = rep["totals"]

    def badge(label, message, color):
        return {"schemaVersion": 1, "label": label, "message": message, "color": color}

    spec_ok = t["spec_failed"] == 0 and t["spec_broken"] == 0
    return {
        "spec": badge("spec commands", "%d passed, %d failed" % (t["spec_passed"],
                                                                 t["spec_failed"]),
                      "brightgreen" if spec_ok else "red"),
        "spec-files": badge("spec files", "%d" % t["spec_files"],
                            "brightgreen" if t["spec_broken"] == 0 else "red"),
        # not applicable is neither a pass nor a failure: grey
        "not-applicable": badge("not applicable", "%d" % t["spec_na"], "lightgrey"),
        "unit": badge("unit tests", "%d of %d passed" % (t["unit_tests"] - t["unit_failed"],
                                                         t["unit_tests"]),
                      "brightgreen" if t["unit_failed"] == 0 else "red"),
    }


def markdown(rep):
    """The report as a Markdown page (the Pages site and the job summary)."""
    t = rep["totals"]
    out = []
    out.append("# Test report")
    out.append("")
    out.append("Commit `%s`, run on %s. Result: **%s**." % (
        rep["commit"], rep["date"], "all passed" if rep["ok"] else "FAILED"))
    out.append("")
    out.append("**Totals:** unit tests %d run, %d failed (%s). Spec suite: %d files, "
               "%d commands passed, %d failed, %d files broken, %d not applicable "
               "(%d text-format, %d converted-binary-malformed)." % (
                   t["unit_tests"], t["unit_failed"], rep["unit_total"], t["spec_files"],
                   t["spec_passed"], t["spec_failed"], t["spec_broken"], t["spec_na"],
                   t["spec_na_text-format"], t["spec_na_converted-binary-malformed"]))
    out.append("")
    out.append("Not applicable is never counted as passed. Each case is listed below by "
               "file and line, under one of these general rules:")
    out.append("")
    for rule, text in rep["rules"].items():
        out.append("- `%s`: %s." % (rule, text))
    out.append("")
    out.append("## Spec suite, per file")
    out.append("")
    out.append("The official WebAssembly 2.0 test suite (`src/external/testsuite`), "
               "every `.wast` file.")
    out.append("")
    out.append("| File | Passed | Failed | Not applicable | Note |")
    out.append("|---|---:|---:|---:|---|")
    for f in rep["spec"]:
        note = "BROKEN: " + f["note"] if f["broken"] else ""
        out.append("| `%s` | %d | %d | %d | %s |" % (f["file"], f["passed"], f["failed"],
                                                    f["na"], note))
    out.append("")
    failing = [f for f in rep["spec"] if f["failures"]]
    if failing:
        out.append("## Spec failures")
        out.append("")
        for f in failing:
            for c in f["failures"]:
                out.append("- `%s:%s`: %s" % (f["file"], c["line"], c["what"]))
        out.append("")
    out.append("## Not applicable cases")
    out.append("")
    for f in rep["spec"]:
        if not f["na_cases"]:
            continue
        out.append('??? note "%s: %d not applicable"' % (f["file"], len(f["na_cases"])))
        out.append("")
        for c in f["na_cases"]:
            out.append("    - `%s:%s` %s" % (f["file"], c["line"], c["rule"]))
        out.append("")
    out.append("## Unit tests")
    out.append("")
    out.append("| Test | Result |")
    out.append("|---|---|")
    for u in rep["unit"]:
        out.append("| `%s` | %s |" % (u["name"], u["result"]))
    out.append("")
    return "\n".join(out)


def main(argv):
    ap = argparse.ArgumentParser(description="Make the libwasmvm test report.")
    ap.add_argument("--unit", required=True)
    ap.add_argument("--spec-dir", required=True)
    ap.add_argument("--commit", required=True)
    ap.add_argument("--date", required=True)
    ap.add_argument("--md")
    ap.add_argument("--json")
    ap.add_argument("--badges", help="folder for the shields.io endpoint badge files")
    a = ap.parse_args(argv)
    try:
        rep = build(a.unit, a.spec_dir, a.commit, a.date)
    except (OSError, ReportError) as e:
        print("test_report: " + str(e), file=sys.stderr)
        return 2
    if a.md:
        with open(a.md, "w", encoding="utf-8") as fh:
            fh.write(markdown(rep))
    if a.json:
        with open(a.json, "w", encoding="utf-8") as fh:
            json.dump(rep, fh, indent=1)
    if a.badges:
        os.makedirs(a.badges, exist_ok=True)
        for name, obj in badges(rep).items():
            with open(os.path.join(a.badges, name + ".json"), "w", encoding="utf-8") as fh:
                json.dump(obj, fh)
    t = rep["totals"]
    print("unit %d run, %d failed; spec %d files, %d passed, %d failed, %d broken, "
          "%d not applicable" % (t["unit_tests"], t["unit_failed"], t["spec_files"],
                                 t["spec_passed"], t["spec_failed"], t["spec_broken"],
                                 t["spec_na"]))
    return 0 if rep["ok"] else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
