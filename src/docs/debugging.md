# Debugging programs that run on snxwasm

How to look inside a WebAssembly module, trace it, and step a PLANC program at source
level - with tools that exist today - and what is not built yet.

Everything under "What works today" was run on 2026-12-04 with the versions named. The
example is the nd-lang tutorial program `tests/tutorial/ch01/T0102.PLNC` (five `OUTPUT`
lines). Paths are relative to the repository named; `$WASI_SDK` is the wasi-sdk 25 folder,
`$WABT` the wabt 1.0.42 `bin` folder.

## 1. What exists today, in short

| Need | Works today with | Notes |
|---|---|---|
| Sections, imports, exports | `wasm-objdump -h / -x` (wabt) | |
| Disassembly with function names | `wasm-objdump -d`, `wasm2wat` | names come from the `name` section |
| DWARF: which source line is at an address | `llvm-dwarfdump --debug-line / --lookup` (wasi-sdk) | PLANC lines appear only when built with `-g`, see 3 |
| Trace every instruction | `wasm-interp --trace` (wabt) | the door is a dummy that returns 0 |
| Stop at a PLANC line, step, backtrace | wasmtime 25 + gdb (Windows, w64devkit gdb) | the door is a stub; see 4 |
| Source lines in a trap backtrace | `WASMTIME_BACKTRACE_DETAILS=1 wasmtime run ...` | |
| Step inside snxwasm itself | **not built** | the engine has no API for pc, frames, locals, value stack; see 6 |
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

Today `tools/snx/build-snx.sh` (nd-lang) compiles with `-O2` and no `-g`. A module it builds
has `.debug_*` sections, but they describe only wasi-libc (dlmalloc, memcpy, ...) - nothing
of the PLANC program or libplanc. Checked with `llvm-dwarfdump --debug-info`: no compile unit
of the program.

`planc -g` writes a `#line` before every C line of a PLANC source line (src/be-c). The C
compiler then puts the PLANC file and line into DWARF. The build by hand, from the nd-lang
repository, the same steps as build-snx.sh with `-g -O0` in place of `-O2`:

    S=$WASI_SDK; R=runtime
    CC="$S/bin/clang --target=wasm32-wasi --sysroot=$S/share/wasi-sysroot -g -O0 -DPLANC_SNX -DPLANC_REAL_IEEE -I$R"
    mkdir -p obj
    for s in planc_arith planc_core planc_filelib planc_fmt planc_io planc_lib planc_monlib \
             planc_monp planc_mon_snx planc_real planc_real_in planc_real_out; do
        $CC -c $R/$s.c -o obj/$s.o
    done
    BUILD/planc --emit c -g tests/tutorial/ch01/T0102.PLNC -o t.c
    $CC -c t.c -o obj/prog.o
    $CC -nostartfiles -Wl,--no-entry -o t.wasm obj/*.o
    node tools/snx/run-snx.cjs t.wasm          # prints the five lines, as without -g

(`BUILD/planc` is the `planc_driver` target. build-snx.sh also adds the sections
`snx.version` and `snx.name` with `tools/snx/add-snx-sections.py`; leave that out for a
debug build or run it after.) The DWARF line table then holds rows for `T0102.PLNC` lines
4 to 10 next to the C lines of `t.c`. A `-g` switch in build-snx.sh is not there yet.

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

**Trace every instruction** (wabt's own interpreter, not snxwasm):

    $WABT/wasm-interp --trace --run-all-exports --dummy-import-func t.wasm > trace.txt

Each line is one instruction: call depth, a position in wabt's own internal code (not a file offset), value stack height, instruction.
`--dummy-import-func` answers every door call with 0 and logs it:

    called host snx.mon_call(i32:68112, i32:1508) => i32:0

The example gave 442054 lines, so filter with grep. This is wabt's interpreter, so a fault
that only snxwasm has does not show here.

## 5. Monitor calls of a `.snx` program in sintranx

Today, checked in the code:

- sintranx runs a `.snx` in `src/subsys/snx/snx.c`: `snxw_run` in slices; each
  `SNXW_RUN_PARKED` is one door call, carried out on the kernel thread by ndmonlib.
- ndmonlib can log every monitor call, its parameters and results (`mon_log_enable`,
  `mon_log_set_level`, levels up to `MON_LOG_TRACE`; include/ndmon/mon_log.h). It is OFF
  unless the host turns it on. nd500x turns it on with its shell's debug switch and its
  debugger command; **sintranx never turns it on** (no call of `mon_log_enable` in sintranx's
  own code), and snx.c prints nothing per call. So there is no switch today that shows which
  monitor call a `.snx` made and what the door got and gave back.
- A trap is reported by name ("the program trapped: ..." from `snxw_trap_text`) but without
  the place.

What can be done today: run the same module under `wasm-interp --dummy-import-func` or
`tools/snx/run-snx.cjs` to see the door calls and their record addresses, and read the call
record (`snx-format.md`, the door) from memory with a debugger. A per-call log in sintranx
(a switch that calls `mon_log_enable` and a line per door call in snx.c: call number, W1 in
and out, K) is a small change in sintranx, not built yet.

## 6. Not built yet: debugging inside snxwasm

What the engine offers today (`src/include/snxw/snxw_engine.h`): `snxw_run(inst, budget)`
runs at most `budget` instructions and stops with `SNXW_RUN_BUDGET`, so budget 1 pauses after
every instruction. But between runs a host can read only linear memory
(`snxw_instance_memory`), globals (`snxw_global_get`) and the results / trap code. The
program counter, the call frames, the locals and the value stack are inside
(`snxw_engine_internal.h`, `SnxwFrame`) and no public function returns them. The engine does
not read the `name` or `.debug_*` sections. So a program on snxwasm cannot be stepped today.

The options:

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
is the way to step a PLANC program at source level, and the `-g` build of section 3 is the
one change on the nd-lang side that makes all of it possible.
