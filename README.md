# snxwasm

A small WebAssembly engine library in C, written for **sintranx** (a modern
SINTRAN III desktop application). sintranx runs programs stored as `.snx`
files; a `.snx` file is a standard WebAssembly binary module with a few extra
named custom sections.

Status: the binary decoder, the validator, instantiation (with imports of
functions, tables, memories and globals between instances) and a resumable
interpreter for the WebAssembly 2.0 core instructions are done, except SIMD
(v128), which is refused for now. The official 2.0 spec test suite runs:
27435 commands pass and none fail in the 90 non-SIMD files (583 asserts
are not applicable, see `src/docs/BUGS.md`); the SIMD files are not run. See `src/docs/PLAN.md`.

## Goals

- Our own code, written from the WebAssembly Core Specification, release 2.0
  (webassembly.github.io/spec). No code is taken from other engines.
- A program can be **paused** in the middle of a run and resumed later, so a
  scheduler can give many programs time slices.
- Each program instance is **isolated**: its own linear memory, every access
  bounds-checked, a trap ends that instance only.
- One door to the host: imported functions that the host provides.
- Proven by the official WebAssembly spec test suite (`ctest -R spec`).

## Build and test

Linux or WSL, with `gcc` (or `clang`) and `cmake`:

    cmake -S src -B build -DCMAKE_BUILD_TYPE=Debug
    cmake --build build -j8
    cd build && ctest --output-on-failure </dev/null

With address and undefined-behaviour sanitizers: add `-DSNXW_SANITIZE=ON`.

The spec test suite is a git submodule (`git submodule update --init
src/external/testsuite`) and needs `wast2json` from wabt
(github.com/WebAssembly/wabt releases): configure with
`-DSNXW_WAST2JSON=<path to wast2json>`, or have it on the PATH. Without it
the `spec` test reports NOT RUN and fails.
`./build/snxw_unit_tests <text>` runs only the tests whose name contains `<text>`.

## Documents

| File | What it holds |
|------|---------------|
| `src/docs/snx-format.md` | The `.snx` file format, byte by byte, for compiler writers |
| `src/docs/design.md` | Engine design: resumable interpreter, isolation, host door, scheduler fit |
| `src/docs/PLAN.md` | Outstanding work, "Next" at the top |
| `src/docs/BUGS.md` | Known defects by number |

## Licence

MIT - see `LICENSE`. Copyright (C) 2026 RetroCore Labs.
