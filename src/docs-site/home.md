# libwasmvm

libwasmvm is a small, general WebAssembly engine library in C that runs
programs paused and resumed in time slices, each in its own isolated memory.

Source, issues and history: [github.com/RetroCoreLabs/libwasmvm](https://github.com/RetroCoreLabs/libwasmvm).

## Start here

- [Test report](test-report.md) - every unit test and every file of the
  official WebAssembly 2.0 spec test suite, with its result, for the commit
  this site was built from. Made by the CI run itself.
- [The WebAssembly binary module](guides/wasm-format.md) - byte by byte,
  for compiler writers.
- [C API reference](api/index.md) - every declaration in the public headers.
- [Engine design](guides/design.md) - the resumable interpreter, isolation,
  the host door, how it fits a scheduler.

## Architecture

![How the engine is built: decode, validate, instantiate, run; the public C interface; spec suite results](images/engine-architecture.png)

## What it does

- Decodes and validates WebAssembly 2.0 binary modules, SIMD (v128)
  included, from the WebAssembly Core Specification, release 2.0. No code
  is taken from other engines.
- Instantiates them, with imports of functions, tables, memories and globals
  between instances.
- Runs them in an interpreter that can be **paused** after a given number of
  instructions and resumed later at exactly the same instruction.
- Keeps each instance **isolated**: its own linear memory, every access
  bounds-checked, and a trap ends that instance only.
- Talks to the host through one door: imported functions the host provides.

## Add-ons

Separate small libraries in the same repository, built on the engine; the
engine knows nothing of them.

- **.snx** (`libwasmvm_snx`): reads the custom sections and checks the door
  import of `.snx` programs, the WebAssembly program files of sintranx.
  [The .snx file format](guides/snx-format.md),
  [debugging .snx programs](guides/debugging.md).

## Build and test

Linux or WSL, with `gcc` (or `clang`) and `cmake`:

```sh
git clone --recursive https://github.com/RetroCoreLabs/libwasmvm.git
cd libwasmvm
cmake -S src -B build -DCMAKE_BUILD_TYPE=Debug -DWASMVM_WAST2JSON=<path to wast2json>
cmake --build build -j8
cd build && ctest --output-on-failure </dev/null
```

`wast2json` comes from wabt (github.com/WebAssembly/wabt releases) and turns
the spec suite's `.wast` files into binaries the runner reads. Without it the
`spec` test reports NOT RUN and fails.
