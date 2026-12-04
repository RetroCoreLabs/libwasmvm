# snxwasm plan - outstanding work only

**Next:** budget weight of the bulk instructions (section 1, first item):
the spec suite is green in all 148 files, SIMD included, and the host door
(section 2) waits for the owner.

Finished items are deleted from this file, not ticked.

## 1. Interpreter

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
- Speed of SIMD (`snxw_simd.c`, plain C lane by lane): each instruction
  unpacks the slot into a lane union and packs it back, and float lanes go
  through the scalar `snxw_num_*` switch per lane. Ideas, each to be
  measured first: call the float operator directly instead of through the
  opcode switch; let the compiler vectorise the integer loops (they are
  already simple fixed-count loops); host intrinsics (SSE2/NEON) only
  behind a build switch, with the portable code kept as the reference and
  the spec suite run on both.
- The value stack is 16 bytes per slot since SIMD (was 8); a module
  without v128 pays the double memory. If that matters for sintranx's
  many small programs, measure before changing it.

## 2. Host door

- The door's module/field name, function type and status meaning are OPEN
  (`snx-format.md` C5-C9). The engine has the generic host table; the
  owner decides the door, then sintranx registers it.

## 3. .snx extras

- Owner decides every point marked OPEN in `snx-format.md`; then implement
  reading of the `snx.*` custom sections.

## 4. Tooling

- clang-tidy config and a CI job for it; clang-format is not installed on
  the WSL build machine, so formatting is by hand for now.
- A libFuzzer target for decode + validate + instantiate + run with a small
  budget (the current fuzz tests are deterministic truncations and byte
  changes of the decoder only).
