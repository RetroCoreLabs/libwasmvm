# snxwasm plan - outstanding work only

**Next:** the spec test suite runner (section 1): add the suite as a git
submodule, write the `.wast` runner for binary modules, and list every
failure in `BUGS.md` by file and line.

Finished items are deleted from this file, not ticked.

## 1. Spec test suite (github.com/WebAssembly/testsuite)

Plan (nothing of the suite is copied into this repository):

1. Add the suite as a git submodule at `src/external/testsuite`, pinned to
   one commit; the pin is moved on purpose only. CI checks it out with
   `submodules: recursive`. The suite is Apache-2.0; as a submodule it is
   not part of our MIT sources.
2. The suite is written in the text format (`.wast`). We do not write a
   text-format reader now. A script `src/tools/wast2json.sh` runs the
   `wast2json` tool of an installed wabt (a tool on the build machine, not
   code in this repository) over the 2.0 core files into a scratch folder
   in the build directory: one `.json` command list per `.wast`, plus the
   `.wasm` modules it names. The script is the only place that knows about
   wabt; when wabt is missing, the spec gate reports NOT RUN, never pass.
3. A runner program `snxw_wast` (in `src/tools/`, linked with the library;
   not part of the library) reads one `.json` command list and carries out:
   - `module` (decode, validate, instantiate; keep it as "current", and by
     name when it has one), `register` (make its exports importable under a
     module name - needs exports of tables, memories and globals through
     the host table, see section 3);
   - `action` / `invoke` and `get` (call an export, read a global);
   - `assert_return` (results compared bit for bit; `nan:canonical` and
     `nan:arithmetic` checked by the NaN rules of spec 4.3.3);
   - `assert_trap`, `assert_exhaustion` (any trap code that matches the
     message group);
   - `assert_malformed` and `assert_invalid` (decode or validate must fail;
     text-format `assert_malformed` cases are skipped by wast2json itself);
   - `assert_unlinkable`, `assert_uninstantiable`.
   The host module `spectest` (print functions, `global_i32`, `table`,
   `memory`) is provided through the host table.
   Every run uses budget 1 for a second pass on the first N commands of each
   file, so pause/resume is also checked by the suite.
4. Output: one line per failing command, `file:line: what`. A ctest entry
   `spec` runs every 2.0 core file and fails on any failure. Each failure
   is written into `BUGS.md` by file and line - no tolerance count.
5. SIMD files (`simd_*.wast`) fail until SIMD exists; they are listed by name
   in `BUGS.md` like every other failure.

## 2. SIMD (v128) - part of 2.0

- Value stack slots for v128 (two 64-bit slots, or 128-bit slots).
- Validation of the 0xFD group, then every SIMD instruction with the
  spec's lane rules. Today the validator refuses any v128 type, local,
  global or 0xFD opcode with `SNXW_ERR_UNSUPPORTED`.

## 3. Imports of tables, memories and globals between instances

- Today a module may import functions and globals from the host table only.
  A table or memory import is refused with `SNXW_ERR_UNSUPPORTED`.
- Needed for `register` in the spec suite and for sharing between modules.
  The host table gets table and memory entries; mutable imported globals
  must then be shared cells, not copied values.

## 4. Interpreter

- Budget weight: every instruction costs 1, so one `memory.fill`,
  `memory.copy`, `memory.init`, `table.fill`, `table.copy` or `table.init`
  over a large range runs as one unit. For fair time slices, charge these by
  length, or split them across budget calls (state must then hold the
  progress of the half-done instruction).
- Speed: the loop decodes LEB128 immediates on every execution. A later
  step may translate validated bodies into a pre-decoded form; it must keep
  the pause/resume tests green.
- Host results above 16 values are refused at instantiation (a fixed
  scratch array); lift the limit if a real door needs it.

## 5. Host door

- The door's module/field name, function type and status meaning are OPEN
  (`snx-format.md` C5-C9). The engine has the generic host table; the
  owner decides the door, then sintranx registers it.

## 6. .snx extras

- Owner decides every point marked OPEN in `snx-format.md`; then implement
  reading of the `snx.*` custom sections.

## 7. Tooling

- Check the spec section numbers cited in the comments of `snxw_validate.c`,
  `snxw_vbody.c`, `snxw_instance.c`, `snxw_exec.c`, `snxw_numeric.c` and
  `snxw_engine.h` against the table of contents of release 2.0. They were
  written from memory of the spec layout and have NOT been checked (the
  decoder's numbers were).
- clang-tidy config and a CI job for it; clang-format is not installed on
  the WSL build machine, so formatting is by hand for now.
- A libFuzzer target for decode + validate + instantiate + run with a small
  budget (the current fuzz tests are deterministic truncations and byte
  changes of the decoder only).
