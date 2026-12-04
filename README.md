# libwasmvm

[![ci](https://github.com/RetroCoreLabs/libwasmvm/actions/workflows/ci.yml/badge.svg)](https://github.com/RetroCoreLabs/libwasmvm/actions/workflows/ci.yml)
[![spec commands](https://img.shields.io/endpoint?url=https%3A%2F%2Fretrocorelabs.github.io%2Flibwasmvm%2Fbadges%2Fspec.json)](https://retrocorelabs.github.io/libwasmvm/test-report/)
[![spec files](https://img.shields.io/endpoint?url=https%3A%2F%2Fretrocorelabs.github.io%2Flibwasmvm%2Fbadges%2Fspec-files.json)](https://retrocorelabs.github.io/libwasmvm/test-report/)
[![not applicable](https://img.shields.io/endpoint?url=https%3A%2F%2Fretrocorelabs.github.io%2Flibwasmvm%2Fbadges%2Fnot-applicable.json)](https://retrocorelabs.github.io/libwasmvm/test-report/)
[![unit tests](https://img.shields.io/endpoint?url=https%3A%2F%2Fretrocorelabs.github.io%2Flibwasmvm%2Fbadges%2Funit.json)](https://retrocorelabs.github.io/libwasmvm/test-report/)
[![release](https://img.shields.io/github/v/release/RetroCoreLabs/libwasmvm)](https://github.com/RetroCoreLabs/libwasmvm/releases)
[![licence](https://img.shields.io/github/license/RetroCoreLabs/libwasmvm)](LICENSE)

**libwasmvm is a small, general WebAssembly engine library in C that runs programs paused and
resumed in time slices, each in its own isolated memory.**

[What it does](#what-you-can-use-it-for) · [Quick start](#quick-start) · [Building](#building-from-source) · [Test report](https://retrocorelabs.github.io/libwasmvm/test-report/) · [Docs site](https://retrocorelabs.github.io/libwasmvm/)

The full C API, made from the header comments, is on the
[docs site](https://retrocorelabs.github.io/libwasmvm/api/).

## Architecture

![How the engine is built: decode, validate, instantiate, run; the public C interface; spec suite results](src/docs/images/engine-architecture.png)

## Why it exists

A host that runs many WebAssembly programs at once and gives each a time slice needs an engine
that can stop a program in the middle of a run and carry on later, and that keeps one
program's fault from touching another.

libwasmvm is that engine: our own code, written from the WebAssembly Core Specification,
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

## Add-ons

Separate small libraries in this repository, built on the engine; the engine knows nothing of
them.

| Add-on | Library | What it does |
|---|---|---|
| `.snx` (`src/addons/snx/`) | `libwasmvm_snx`, header `wasmvm/wasmvm_snx.h` | Reads the custom sections and checks the door import of `.snx` programs, the WebAssembly program files of sintranx (a modern SINTRAN III desktop application). Format: [src/docs/snx-format.md](src/docs/snx-format.md); debugging such programs: [src/docs/debugging.md](src/docs/debugging.md). |

## Status

Version 0.1.0 (the `project()` line of `src/CMakeLists.txt`); no tagged release yet.

- Every file of the official WebAssembly 2.0 spec test suite runs, the `simd_*.wast` files
  included, and the unit tests run, on every push. The badges at the top show the numbers of
  the latest run on master; CI writes them from the run's own output.
- Asserts that are not applicable are listed by file and line in the
  [test report](https://retrocorelabs.github.io/libwasmvm/test-report/), never counted as
  passed: those that test the text format (libwasmvm reads only the binary format), and those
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
git clone --recursive https://github.com/RetroCoreLabs/libwasmvm.git
cd libwasmvm
cmake -S src -B build -DCMAKE_BUILD_TYPE=Debug -DWASMVM_WAST2JSON=<path to wast2json>
cmake --build build -j8
cd build && ctest --output-on-failure </dev/null
```

## Building from source

- With address and undefined-behaviour sanitizers: add `-DWASMVM_SANITIZE=ON`.
- Warnings as errors (as CI builds): add `-DWASMVM_WERROR=ON`.
- The spec test suite is a git submodule (`git submodule update --init
  src/external/testsuite`) and needs `wast2json`: configure with
  `-DWASMVM_WAST2JSON=<path to wast2json>`, or have it on the PATH. Without it the `spec` test
  reports NOT RUN and fails.
- `./build/wasmvm_unit_tests <text>` runs only the tests whose name contains `<text>`;
  `--results` adds one PASS or FAIL line per test.
- A project that adds libwasmvm with `add_subdirectory` gets the libraries only (target
  `wasmvm`, and `wasmvm_snx` for the .snx add-on): `WASMVM_BUILD_TESTS` is on only when
  libwasmvm is the top project.

## Repository layout

| Path | What it holds |
|---|---|
| `src/include/wasmvm/` | The public C headers of the engine |
| `src/lib/` | The engine (library `libwasmvm`) |
| `src/addons/snx/` | The .snx add-on (library `libwasmvm_snx`, header `include/wasmvm/wasmvm_snx.h`) |
| `src/tests/` | The unit tests |
| `src/tools/` | The spec suite runner (`wasmvm_wast`, `run-spec.sh`) and the test report script |
| `src/external/testsuite` | The official WebAssembly spec test suite (git submodule) |
| `src/docs/` | The guides: binary format, design, plan, defects; the add-on's .snx format and debugging guide |
| `src/docs-site/` | The docs site: MkDocs config and the page generator |
| `src/eng/` | The documentation checker |

## About WebAssembly

WebAssembly is a small, portable binary instruction format, standardised by the W3C, that
browsers and many stand-alone engines run in a sandbox.
Reference: the WebAssembly Core Specification, webassembly.github.io/spec.

## Documentation

- [Docs site](https://retrocorelabs.github.io/libwasmvm/) - guides, the C API reference and the
  test report.
- [The WebAssembly binary module](src/docs/wasm-format.md) - byte by byte, for compiler writers.
- [Engine design](src/docs/design.md) - resumable interpreter, isolation, host door, scheduler
  fit.
- [Plan](src/docs/PLAN.md) - outstanding work, "Next" at the top.
- [Known defects](src/docs/BUGS.md) - by number.
- Add-ons: [the .snx file format](src/docs/snx-format.md) and
  [debugging .snx programs](src/docs/debugging.md).

## Contributing

See [CONTRIBUTING.md](.github/CONTRIBUTING.md). Security problems go through
[SECURITY.md](.github/SECURITY.md), never a public issue.

## Acknowledgements

The official WebAssembly spec test suite (github.com/WebAssembly/testsuite) proves the engine,
and wabt's `wast2json` converts it for the runner.

## Licence

MIT. See [LICENSE](LICENSE). Copyright (C) 2026 RetroCore Labs.
