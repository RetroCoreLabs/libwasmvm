# snxwasm

A small WebAssembly engine library in C, written for **sintranx** (a modern
SINTRAN III desktop application). sintranx runs programs stored as `.snx`
files; a `.snx` file is a standard WebAssembly binary module with a few extra
named custom sections.

Status: the binary decoder, the validator, instantiation and a resumable
interpreter for the WebAssembly 2.0 core instructions are done, except SIMD
(v128), which is refused for now. The official spec test suite is not run
yet. See `src/docs/PLAN.md` and `src/docs/BUGS.md`.

## Goals

- Our own code, written from the WebAssembly Core Specification, release 2.0
  (webassembly.github.io/spec). No code is taken from other engines.
- A program can be **paused** in the middle of a run and resumed later, so a
  scheduler can give many programs time slices.
- Each program instance is **isolated**: its own linear memory, every access
  bounds-checked, a trap ends that instance only.
- One door to the host: imported functions that the host provides.
- Proven by the official WebAssembly spec test suite (planned).

## Build and test

Linux or WSL, with `gcc` (or `clang`) and `cmake`:

    cmake -S src -B build -DCMAKE_BUILD_TYPE=Debug
    cmake --build build -j8
    cd build && ctest --output-on-failure </dev/null

With address and undefined-behaviour sanitizers: add `-DSNXW_SANITIZE=ON`.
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
