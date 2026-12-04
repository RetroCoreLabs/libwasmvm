# snxwasm

[![ci](https://github.com/RetroCoreLabs/snxwasm/actions/workflows/ci.yml/badge.svg)](https://github.com/RetroCoreLabs/snxwasm/actions/workflows/ci.yml)
[![spec commands](https://img.shields.io/endpoint?url=https%3A%2F%2Fretrocorelabs.github.io%2Fsnxwasm%2Fbadges%2Fspec.json)](https://retrocorelabs.github.io/snxwasm/test-report/)
[![spec files](https://img.shields.io/endpoint?url=https%3A%2F%2Fretrocorelabs.github.io%2Fsnxwasm%2Fbadges%2Fspec-files.json)](https://retrocorelabs.github.io/snxwasm/test-report/)
[![not applicable](https://img.shields.io/endpoint?url=https%3A%2F%2Fretrocorelabs.github.io%2Fsnxwasm%2Fbadges%2Fnot-applicable.json)](https://retrocorelabs.github.io/snxwasm/test-report/)
[![unit tests](https://img.shields.io/endpoint?url=https%3A%2F%2Fretrocorelabs.github.io%2Fsnxwasm%2Fbadges%2Funit.json)](https://retrocorelabs.github.io/snxwasm/test-report/)
[![release](https://img.shields.io/github/v/release/RetroCoreLabs/snxwasm)](https://github.com/RetroCoreLabs/snxwasm/releases)
[![licence](https://img.shields.io/github/license/RetroCoreLabs/snxwasm)](LICENSE)

**snxwasm is a small WebAssembly engine library in C that runs programs paused and resumed in
time slices, each in its own isolated memory, for sintranx, a modern SINTRAN III desktop
application.**

[What it does](#what-you-can-use-it-for) · [Quick start](#quick-start) · [Building](#building-from-source) · [Test report](https://retrocorelabs.github.io/snxwasm/test-report/) · [Docs site](https://retrocorelabs.github.io/snxwasm/)

The full C API, made from the header comments, is on the
[docs site](https://retrocorelabs.github.io/snxwasm/api/).

## Architecture

![How the engine is built: decode, validate, instantiate, run; the public C interface; spec suite results](src/docs/images/engine-architecture.png)

![How a .snx program fits: build flow, what is in the file, the call record, how sintranx loads and runs it](src/docs/images/snx-on-the-engine.png)

![One monitor call through the door, step by step](src/docs/images/snx-door-sequence.png)

## Why it exists

sintranx runs programs stored as `.snx` files. A `.snx` file is a standard WebAssembly binary
module with a few extra named custom sections. sintranx runs many such programs at once and
gives each a time slice, so it needs an engine that can stop a program in the middle of a run
and carry on later, and that keeps one program's fault from touching another.

snxwasm is that engine: our own code, written from the WebAssembly Core Specification,
release 2.0 (webassembly.github.io/spec). No code is taken from other engines.

## What you can use it for

- **Decode and validate** WebAssembly 2.0 binary modules, SIMD (v128) included.
- **Instantiate** them, with imports of functions, tables, memories and globals between
  instances.
- **Pause and resume**: the interpreter runs at most a given number of instructions per call
  and the next call carries on at exactly the instruction where it stopped, so a scheduler can
  give many programs time slices.
- **Isolation**: each program instance has its own linear memory, every access is
  bounds-checked, and a trap ends that instance only.
- **One door to the host**: imported functions that the host provides.
- **Read `.snx` files**: the extra custom sections described in `src/docs/snx-format.md`.

## Status

Version 0.1.0 (the `project()` line of `src/CMakeLists.txt`); no tagged release yet.

- Every file of the official WebAssembly 2.0 spec test suite runs, the `simd_*.wast` files
  included, and the unit tests run, on every push. The badges at the top show the numbers of
  the latest run on master; CI writes them from the run's own output.
- Asserts that are not applicable are listed by file and line in the
  [test report](https://retrocorelabs.github.io/snxwasm/test-report/), never counted as
  passed: those that test the text format (snxwasm reads only the binary format), and those
  under the rule in `src/docs/BUGS.md` B2.

Outstanding work is in `src/docs/PLAN.md`.

## Prerequisites

| # | Requirement | Needed for | How to check |
|---|---|---|---|
| P1 | A C11 compiler: `gcc` or `clang` | Everything | `gcc --version` |
| P2 | CMake 3.16 or newer | Everything | `cmake --version` |
| P3 | `wast2json` from wabt (github.com/WebAssembly/wabt releases; CI uses 1.0.42) | The spec test suite only | `wast2json --version` |
| P4 | Python 3 | The tests of the report and site scripts; the docs site | `python3 --version` |

## Quick start

Linux or WSL:

```sh
git clone --recursive https://github.com/RetroCoreLabs/snxwasm.git
cd snxwasm
cmake -S src -B build -DCMAKE_BUILD_TYPE=Debug -DSNXW_WAST2JSON=<path to wast2json>
cmake --build build -j8
cd build && ctest --output-on-failure </dev/null
```

## Building from source

- With address and undefined-behaviour sanitizers: add `-DSNXW_SANITIZE=ON`.
- Warnings as errors (as CI builds): add `-DSNXW_WERROR=ON`.
- The spec test suite is a git submodule (`git submodule update --init
  src/external/testsuite`) and needs `wast2json`: configure with
  `-DSNXW_WAST2JSON=<path to wast2json>`, or have it on the PATH. Without it the `spec` test
  reports NOT RUN and fails.
- `./build/snxw_unit_tests <text>` runs only the tests whose name contains `<text>`;
  `--results` adds one PASS or FAIL line per test.
- A project that adds snxwasm with `add_subdirectory` (sintranx does) gets the library only:
  `SNXW_BUILD_TESTS` is on only when snxwasm is the top project.

## Repository layout

| Path | What it holds |
|---|---|
| `src/include/snxw/` | The public C headers |
| `src/lib/` | The library |
| `src/tests/` | The unit tests |
| `src/tools/` | The spec suite runner (`snxw_wast`, `run-spec.sh`) and the test report script |
| `src/external/testsuite` | The official WebAssembly spec test suite (git submodule) |
| `src/docs/` | The guides: format, design, plan, defects |
| `src/docs-site/` | The docs site: MkDocs config and the page generator |
| `src/eng/` | The documentation checker |

## About WebAssembly and SINTRAN III

WebAssembly is a small, portable binary instruction format, standardised by the W3C, that
browsers and many stand-alone engines run in a sandbox. SINTRAN III was the operating system of
Norsk Data's ND-100 and ND-500 minicomputers, made in Norway from the 1970s to the 1990s.
sintranx is a modern desktop application in the spirit of SINTRAN III, and it uses WebAssembly
as the portable program format of its `.snx` files, with snxwasm as the engine that runs them.
Reference: the WebAssembly Core Specification, webassembly.github.io/spec.

## Documentation

- [Docs site](https://retrocorelabs.github.io/snxwasm/) - guides, the C API reference and the
  test report.
- [The .snx file format](src/docs/snx-format.md) - byte by byte, for compiler writers.
- [Engine design](src/docs/design.md) - resumable interpreter, isolation, host door, scheduler
  fit.
- [Plan](src/docs/PLAN.md) - outstanding work, "Next" at the top.
- [Known defects](src/docs/BUGS.md) - by number.

## Contributing

See [CONTRIBUTING.md](.github/CONTRIBUTING.md). Security problems go through
[SECURITY.md](.github/SECURITY.md), never a public issue.

## Acknowledgements

The official WebAssembly spec test suite (github.com/WebAssembly/testsuite) proves the engine,
and wabt's `wast2json` converts it for the runner.

## Licence

MIT. See [LICENSE](LICENSE). Copyright (C) 2026 RetroCore Labs.
