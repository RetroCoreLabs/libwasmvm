# snxwasm plan - outstanding work only

**Next:** the host door (section 2) waits for the owner; until then,
section 1 speed work or the libFuzzer target (section 4).

Finished items are deleted from this file, not ticked.

## 1. Interpreter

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
  many small programs, measure before changing it. Cheap ways to keep
  8-byte slots for modules with no v128, none built:
  - Per module, at instantiation: the validator already knows whether a
    module has a v128 anywhere (types, locals, globals, 0xFD code). The
    interpreter would then need two slot widths: either every stack access
    goes through a stride (a multiply or shift on every push and pop, cost
    on the speed of every module), or `snxw_exec.c` is compiled twice from
    one source with the slot type as a macro (twice the interpreter code in
    the binary, and every test and the spec suite run on both builds).
  - v128 as two 8-byte slots, as the public format already does: one slot
    width for every module, no second build. Cost: the operand heights in
    the validator, the label heights, `snxw_enter`'s stack check and every
    SIMD pop and push count v128 as two; a large change through
    `snxw_vbody.c`, `snxw_exec.c` and `snxw_simd.c`, guarded by the spec
    suite.
  - A build switch with no SIMD at all (8-byte slots, 0xFD refused at
    validation): cheapest to build, but such an engine fails the SIMD part
    of the spec suite and refuses valid 2.0 modules.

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
