# Debugging .snx programs (add-on guide)

How to look inside a WebAssembly module, trace it, and step a PLANC .snx program at source
level - with tools that exist today - and what is not built yet. This guide belongs to the
.snx add-on of libwasmvm ([snx-format.md](snx-format.md)); the planned debug hooks of the
engine are in [design.md](design.md) section 7.

Everything under "What works today" was run on 2026-12-04 with the versions named. The
example is the nd-lang tutorial program `tests/tutorial/ch01/T0102.PLNC` (five `OUTPUT`
lines). Paths are relative to the repository named; `$WASI_SDK` is the wasi-sdk 25 folder,
`$WABT` the wabt 1.0.42 `bin` folder.

## 1. What exists today, in short

| Need | Works today with | Notes |
|---|---|---|
| Sections, imports, exports | `wasm-objdump -h / -x` (wabt) | |
| Disassembly with function names | `wasm-objdump -d`, `wasm2wat` | names come from the `name` section |
| DWARF: which source line is at an address | `llvm-dwarfdump --debug-line / --lookup` (wasi-sdk) | PLANC lines appear only in a `SNX_DEBUG=1` build, see 3 |
| Trace every instruction | `wasm-interp --trace` (wabt) | the door is a dummy that returns 0 |
| Stop at a PLANC line, step, backtrace | wasmtime 25 + gdb (Windows, w64devkit gdb) | the door is a stub; see 4 |
| Source lines in a trap backtrace | `WASMTIME_BACKTRACE_DETAILS=1 wasmtime run ...` | |
| Step inside libwasmvm itself | **not built** | the engine has no API for pc, frames, locals, value stack; see 6 |
| Log of the monitor calls a `.snx` makes in sintranx | **not built** | see 5 |

Not installed on the machine this was tested on, so NOT tried: lldb (Ubuntu offers lldb 14),
wasmer, the Chrome / Edge "C/C++ DevTools Support (DWARF)" extension, the VS Code
"WebAssembly DWARF Debugging" extension. Node 20 is installed; its inspector was not tried.

## 2. Looking inside a module

    $WABT/wasm-objdump -h prog.wasm        # the section list (custom sections too: snx.version, snx.name, .debug_*)
    $WABT/wasm-objdump -x prog.wasm        # every section in detail: imports, exports, functions with names
    $WABT/wasm-objdump -d prog.wasm        # disassembly; each function headed func[N] <name>
    $WABT/wasm2wat prog.wasm -o prog.wat   # the whole module as text
    $WASI_SDK/bin/llvm-dwarfdump --debug-info prog.wasm   # DWARF: compile units, functions, variables
    $WASI_SDK/bin/llvm-dwarfdump --debug-line prog.wasm   # DWARF: address -> file, line, column

A `.snx` module from nd-lang imports exactly one function, `snx.mon_call`, and exports
`memory` and `_start` (`wasm-objdump -x` shows it).

**Addresses.** `wasm-objdump -d` prints offsets from the start of the FILE. DWARF addresses
are offsets from the start of the Code section's contents. Checked on the example:
`p0_MAIN` begins at file offset 0x3d27, the Code section at 0xd8, and the DWARF row for
PLANC line 4 is 0x3ce2 = file offset 0x3dba, inside `p0_MAIN`. wasmtime's backtraces print
file offsets.

**Find the PLANC line for an address:**

    $WASI_SDK/bin/llvm-dwarfdump --lookup=0x3ce2 prog.wasm
    # ... Line info: file 'T0102.PLNC', line 4, column 9, start file 't.c', start line 66

Octal: these tools print hex. Until an ND debugger exists (section 6), convert with
`printf '%oB\n' 0x3ce2`.

## 3. Building a PLANC program with debug information

`tools/snx/build-snx.sh` (nd-lang) builds with `-O2` by default. Such a module has
`.debug_*` sections, but they describe only wasi-libc (dlmalloc, memcpy, ...) - nothing of
the PLANC program or libplanc.

For a module to step in a debugger, set `SNX_DEBUG=1` (nd-lang commit c1d14de4, "SNX_DEBUG=1
builds a module to step in a debugger"):

    SNX_DEBUG=1 WASI_SDK=$WASI_SDK tools/snx/build-snx.sh BUILD/planc tests/tutorial/ch01/T0102.PLNC t.wasm
    node tools/snx/run-snx.cjs t.wasm          # prints the five lines, as the default build

It runs `planc -g` (a `#line` before every C line of a PLANC source line, src/be-c),
compiles with `-g -O0` and keeps the DWARF, with short relative paths in it (the PLANC file
name alone, `runtime/`, `prog.c`, `wasi-sdk/`, compile folder `.`). The DWARF line table
then holds rows for the PLANC source lines next to the C lines of the generated program.
`BUILD/planc` is the `planc_driver` target.

## 4. Stepping a PLANC program at source level (outside sintranx)

The working path: wasmtime with `-D debug-info` under gdb. wasmtime compiles the module to
machine code and hands gdb DWARF for it, rewritten to the machine addresses. Tested with
wasmtime 25.0.2 for Windows and the gdb from w64devkit, both on the PATH.

The module needs its door. Outside sintranx give it a stub module named `snx`:

    # stub.wat
    (module (func (export "mon_call") (param i32 i32) (result i32) i32.const 0))

    $WABT/wat2wasm stub.wat -o stub.wasm

Then:

    gdb -ex "set breakpoint pending on" -ex "break p0_MAIN" -ex run \
        --args wasmtime run -D debug-info --preload snx=stub.wasm t.wasm

    (gdb) next          # a few times through the C prologue
    p0_MAIN (pb=0) at .../tests/tutorial/ch01/T0102.PLNC:4
    4         INISTACK stack
    (gdb) next
    p0_MAIN (pb=0) at .../tests/tutorial/ch01/T0102.PLNC:5
    5         OUTPUT(1,'A','one ')
    (gdb) bt
    (gdb) info locals
    (gdb) print/o B     # octal

What was seen:

- Breakpoints on functions (`p0_MAIN`; a PLANC routine `X` of module 0 is `p0_X`) and
  `next` / `step` / `bt` / `info locals` work. The PLANC lines are shown when gdb can find
  the source: the DWARF holds the path the build used. Use
  `set substitute-path OLD NEW` or `directory DIR` when that path does not exist here.
- Steps go between PLANC lines and the C lines planc writes between them (`t.c`), so
  `next` sometimes stops on a C line. Keep `t.c` next to the module to read those.
- The values of the C locals (`B`, `R`, `DATA`) come through wasmtime's DWARF rewrite and
  were not checked against the real values. PLANC variables live in the module's linear
  memory (`planc_mem`), which gdb cannot read by name ("Missing ELF symbol").
- The stub door answers 0 to every call, so the program stops at its first monitor call
  that needs an answer (here: the trap `unreachable` in `planc_mon_snx_end`). To step past
  monitor calls a door that does more is needed: nd-lang's stand-in `tools/snx/run-snx.cjs`
  serves 0B and 2B, but it runs in node, not wasmtime.

**Just the source line of a trap**, no debugger:

    WASMTIME_BACKTRACE_DETAILS=1 wasmtime run --preload snx=stub.wasm t.wasm
    #  0: 0x390c - planc_mon_snx_end  at .../runtime/planc_mon_snx.c:242:5
    #  ...
    #  5: 0x4750 - p0_MAIN ...

**Trace every instruction** (wabt's own interpreter, not libwasmvm):

    $WABT/wasm-interp --trace --run-all-exports --dummy-import-func t.wasm > trace.txt

Each line is one instruction: call depth, a position in wabt's own internal code (not a file offset), value stack height, instruction.
`--dummy-import-func` answers every door call with 0 and logs it:

    called host snx.mon_call(i32:68112, i32:1508) => i32:0

The example gave 442054 lines, so filter with grep. This is wabt's interpreter, so a fault
that only libwasmvm has does not show here.

## 5. Monitor calls of a `.snx` program in sintranx

Today, checked in the code:

- sintranx runs a `.snx` in `src/subsys/snx/snx.c`: `wasmvm_run` in slices; each
  `WASMVM_RUN_PARKED` is one door call, carried out on the kernel thread by ndmonlib.
- ndmonlib can log every monitor call, its parameters and results (`mon_log_enable`,
  `mon_log_set_level`, levels up to `MON_LOG_TRACE`; include/ndmon/mon_log.h). It is OFF
  unless the host turns it on. nd500x turns it on with its shell's debug switch and its
  debugger command; **sintranx never turns it on** (no call of `mon_log_enable` in sintranx's
  own code), and snx.c prints nothing per call. So there is no switch today that shows which
  monitor call a `.snx` made and what the door got and gave back.
- A trap is reported by name ("the program trapped: ..." from `wasmvm_trap_text`) but without
  the place.

What can be done today: run the same module under `wasm-interp --dummy-import-func` or
`tools/snx/run-snx.cjs` to see the door calls and their record addresses, and read the call
record (`snx-format.md`, the door) from memory with a debugger. A per-call log in sintranx
(a switch that calls `mon_log_enable` and a line per door call in snx.c: call number, W1 in
and out, K) is a small change in sintranx, not built yet.

## 6. Not built yet: debugging inside libwasmvm

What the engine offers today (`src/include/wasmvm/wasmvm_engine.h`): `wasmvm_run(inst, budget)`
runs at most `budget` instructions and stops with `WASMVM_RUN_BUDGET`, so budget 1 pauses after
every instruction. But between runs a host can read only linear memory
(`wasmvm_instance_memory`), globals (`wasmvm_global_get`) and the results / trap code. The
program counter, the call frames, the locals and the value stack are inside
(`wasmvm_engine_internal.h`, `WasmvmFrame`) and no public function returns them. The engine does
not read the `name` or `.debug_*` sections. So a program on libwasmvm cannot be stepped today.

**Decided by the owner, 2026-12-04** (design.md section 7, PLAN.md section 4; not built): debug
hooks in the engine core (inspect API, breakpoints, single-step, a "stopped" result given the
way a host call parks; no network, threads or JSON in the core), plus two optional add-on
libraries in this repository - a DWARF source-line reader and a DAP adapter on libdap (octal by
default, radix selectable). sintranx's single debugger reuses them. That is option (a), then
(b) below with the DAP and DWARF parts as libraries of this repository rather than host code.
The options as they were weighed:

**(a) A small inspection API in the engine.** Functions to read the frame count, per frame
the function index and pc (offset in the module, the same numbering DWARF uses after taking
off the Code section start), the locals and the operand stack; break by pc (a set of pcs the
run loop checks, or budget 1 and a check in the host). Work: small, about a few hundred lines
in the engine plus tests; the frame data is already there. Gives: the base every other option
needs; a host (sintranx, a test tool) can write its own stepper. Alone it has no user
interface and no source lines - DWARF reading is on the host.

**(b) A DAP server via the house libdap.** On top of (a): a Debug Adapter Protocol server in
the host (sintranx, or a small runner) using libdap, as nd100x and nd500x do (nd500x_dap; the
dap-debugger MCP talks to those). Gives: VS Code and the dap-debugger MCP can set breakpoints
on PLANC lines, step, and show frames, variables and memory, with octal by default (B suffix)
and the radix selectable, the same as the ND-100 and ND-500 debuggers. Needs a DWARF line
table reader (address <-> file:line) and, for variables, DWARF location reading. Work: medium
- the DAP side copies the nd500x pattern; the DWARF reader is the new part (line table
first, variables later).

**(c) lldb's gdb-remote protocol with the WebAssembly extensions.** On top of (a): a
gdb-remote stub in the host that answers lldb's wasm packets (read the module, frames, locals,
memory by wasm address), as WAMR and other engines do. Gives: stock lldb (with wasm support)
attaches and does the DWARF work itself - source lines and C variables with no DWARF code of
ours. Work: medium; but lldb is not installed here, lldb's wasm support differs between
versions, it shows hex and C views, not the ND octal view, and it is a second debugger front
end beside the house DAP ones.

**Recommendation:** (a) first - every other option needs it and it is the smallest. Then
(b), because it gives the same debugger as nd100x and nd500x (VS Code, the dap-debugger MCP,
octal radix) and keeps one way of debugging across the ND machines; start with the DWARF line
table only (breakpoints and stepping by PLANC line, frames, raw memory in octal), variables
after. Leave (c) unless a need for stock lldb appears. Until then, section 4 (wasmtime + gdb)
is the way to step a PLANC program at source level, and the `SNX_DEBUG=1` build of section 3 is the
one change on the nd-lang side that makes all of it possible.
