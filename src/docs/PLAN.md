# snxwasm plan - outstanding work only

**Next:** write the state struct design for the resumable interpreter in
`design.md` (types only, no execution), then the validator (spec 2.0 chapter 3).

Finished items are deleted from this file, not ticked.

## 1. Validator (spec 2.0 chapter 3)

- Index ranges across sections (type, function, table, memory, global, elem,
  data, local, label indices).
- Limits: min <= max; memory pages <= 65536 (spec) and <= the engine page limit.
- Instruction decoding and typing of every function body, with the operand and
  control stacks described in the spec appendix "Validation Algorithm".
- Constant expression typing (only imported immutable globals in `global.get`).
- Export names unique; start function type `[] -> []`.
- While validating, build the side tables the interpreter needs (branch targets
  for `block`/`loop`/`if`, so no forward scan at run time).

## 2. Interpreter (resumable)

- State struct: value stack, call-frame stack, pc, all in one heap struct per
  instance; no C recursion for wasm calls (see `design.md`).
- `run(instance, fuel)` returns: finished, trap (with code), budget used up,
  or waiting in a host call. Resume continues at the exact instruction.
- All numeric instructions with the spec's exact rules (NaN, rounding, trapping
  conversions, division traps).
- Linear memory with bounds checks on every access; `memory.grow` within the
  instance page limit.
- Tables, `call_indirect` with the type check, reference types, bulk memory.
- SIMD (v128) - decide when; it is part of 2.0 and of the spec test suite.

## 3. Host door

- Generic host-function table for imports (name pair -> C function + type).
- A host call may finish at once or ask to park the instance; resume later
  with the results.

## 4. Spec test suite

- Add `github.com/WebAssembly/testsuite` as a git submodule (or a fetch
  script) - never copied into the repo.
- A `.wast` runner: the script commands `module`, `assert_return`,
  `assert_trap`, `assert_malformed`, `assert_invalid`, `register`, `invoke`.
  Binary modules only at first; text modules need a `.wat` reader or wabt
  output converted beforehand (decide).
- Every failure goes into `BUGS.md` by name. No tolerance count.

## 5. .snx extras

- Owner decides every point marked OPEN in `snx-format.md`; then implement
  reading of the `snx.*` custom sections.

## 6. Tooling

- clang-tidy config and a CI job for it.
- A libFuzzer target for `snxw_module_decode` (the current fuzz tests are
  deterministic truncations and byte changes).
