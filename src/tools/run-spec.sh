#!/bin/sh
# run-spec.sh - run the official WebAssembly spec test suite against snxwasm.
#
# SPDX-License-Identifier: MIT
# Copyright (C) 2026 RetroCore Labs
#
# Usage: run-spec.sh WAST2JSON TESTSUITE_DIR SNXW_WAST WORK_DIR
#
#   WAST2JSON      the wast2json program of wabt (a tool on the build machine;
#                  this script is the only place that knows about wabt)
#   TESTSUITE_DIR  the suite checkout (git submodule src/external/testsuite)
#   SNXW_WAST      the runner program built from src/tools/snxw_wast.c
#   WORK_DIR       scratch folder for the .json and .wasm files (made fresh)
#
# Every top-level .wast of the suite is converted and run, except the SIMD
# files (simd_*.wast): snxwasm refuses SIMD by name today, and those files
# are listed by name as NOT RUN. The script prints one line per failing
# command, one summary line per file, and a total.
#
# Exit code: 0 only when every file ran and nothing failed. 1 when anything
# failed, a file could not be converted, the runner crashed, or wast2json
# is missing (NOT RUN is never a pass).

set -u

if [ $# -ne 4 ]; then
    echo "usage: run-spec.sh WAST2JSON TESTSUITE_DIR SNXW_WAST WORK_DIR" >&2
    exit 1
fi
W2J=$1
SUITE=$2
RUNNER=$3
WORK=$4

if [ ! -x "$W2J" ]; then
    echo "NOT RUN: wast2json not found (configure with -DSNXW_WAST2JSON=<path>)"
    exit 1
fi
if [ ! -f "$SUITE/i32.wast" ]; then
    echo "NOT RUN: no spec suite at $SUITE (git submodule update --init src/external/testsuite)"
    exit 1
fi

rm -rf "$WORK"
mkdir -p "$WORK" || exit 1

files=0
bad_files=0
passed=0
failed=0
text=0
simd=""

for wast in "$SUITE"/*.wast; do
    name=$(basename "$wast" .wast)
    case $name in
    simd_*)
        simd="$simd $name.wast"
        continue
        ;;
    esac
    files=$((files + 1))
    if ! "$W2J" "$wast" -o "$WORK/$name.json" >"$WORK/$name.w2j.txt" 2>&1; then
        echo "$name.wast: wast2json failed:"
        cat "$WORK/$name.w2j.txt"
        bad_files=$((bad_files + 1))
        continue
    fi
    "$RUNNER" "$WORK/$name.json" >"$WORK/$name.out.txt" 2>&1
    rc=$?
    summary=$(grep "^$name.json: passed " "$WORK/$name.out.txt")
    if [ -z "$summary" ] || [ $rc -gt 1 ]; then
        echo "$name.wast: the runner stopped without a summary (exit code $rc):"
        tail -5 "$WORK/$name.out.txt"
        bad_files=$((bad_files + 1))
        continue
    fi
    grep -v "^$name.json: passed " "$WORK/$name.out.txt"
    echo "$summary"
    set -- $summary
    passed=$((passed + $3))
    failed=$((failed + $5))
    text=$((text + $7))
done

echo "NOT RUN because snxwasm refuses SIMD (PLAN.md section 1):$simd"
echo "TOTAL: files $files, passed $passed, failed $failed, broken files $bad_files," \
     "not applicable (text format, or converted binary malformed) $text"
if [ $failed -ne 0 ] || [ $bad_files -ne 0 ]; then
    exit 1
fi
exit 0
