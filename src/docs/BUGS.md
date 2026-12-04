# libwasmvm known defects

Each defect has a number, a name, how to see it, and its cause when known.
A failing spec test is listed here by its file and line; there is never a
"number of allowed failures". The `spec` ctest stays red while any entry
below is open.

## Spec test suite (src/external/testsuite, pinned to the 2.0 suite)

Last run (2026-12-04): 148 files (the 58 `simd_*.wast` included),
52913 commands passed, 0 failed, 0 files broken; 1093 asserts not
applicable (1091 text-format asserts, plus 2 by the rule in B2), never
counted as passed. Run it with
`ctest -R spec </dev/null` (needs `-DWASMVM_WAST2JSON=<path to wast2json>` at
configure time).

### B1 - CLOSED (owner decision 2026-12-04): alignment exponent 32 or more

- `align.wast:892`, `:911`, `:930`, `:949`, `:968` - `assert_malformed`
  "malformed memop flags": `i32.load` with an alignment exponent of 32
  (0x20) or 64 (0x40).
- Gap with the 2.0 text: the text (5.4.6, binary/instructions.rst at tag
  wg-2.0, checked 2026-12-04) reads memarg as two plain u32 numbers and has
  no rule that makes a large alignment malformed; such a module would only
  be invalid (3.3.7: 2^align not larger than the access width). The 2.0
  test suite makes it malformed.
- Decision: follow the suite. `wasmvm_module_validate` refuses an alignment
  exponent of 32 or more as a decode error, `WASMVM_ERR_BAD_MEMARG`, before
  any validation rule (`wasmvm_vbody.c` v_memory; unit test in
  `test_validate.c` validate_memory). Exponents 0..31 still decode; too large
  for the access is invalid as before. The five commands pass.

### B2 - CLOSED (owner decision 2026-12-04): converted binary of a text module is malformed

- `memory_init.wast:190` - `assert_invalid` "unknown data segment" (a text
  module that uses `data.drop 0` and has no data segments).
- `memory_init.wast:227` - `assert_invalid` "unknown memory 0" (a text module
  that uses `memory.init 1` and has no memory and no data segments).
- The `.wasm` that wast2json (wabt 1.0.42) writes for them has a data index
  in the code and no data count section; spec 2.0 5.5.16 makes such a binary
  malformed, and libwasmvm refuses it as such (`WASMVM_ERR_DATA_COUNT`;
  `binary.wast:494` and `:517` test that rule with the suite's own bytes and
  pass).
- Rule (general, in `src/tools/wasmvm_wast.c`, no list of names or lines): an
  `assert_invalid` whose module is written in the `.wast` as a text module
  (not `(module binary ...)`), and whose converter-made binary the engine
  refuses as malformed, cannot be testing a validation rule - the binary
  the suite meant would decode. It is counted in the "not applicable"
  counter with the text-format asserts, printed with its line on every run,
  and never counted as passed.
- Proof from the data (run of 2026-12-04, all 90 files): the rule fires on
  exactly 2 commands, `memory_init.wast:190` and `:227`, and on nothing
  else. No `assert_invalid` written as `(module binary ...)` is covered by
  it; those stay ordinary checks.
- What the rule can hide: an engine fault that refuses a correct binary as
  malformed, for a text-written `assert_invalid` only. Each hit is printed,
  so a new hit shows in the log; a change in the count (2) is to be read,
  not accepted.

#### Draft bug report for wabt (text only, not filed)

> **wast2json/wat2wasm: no DataCount section when the code uses a data index
> but the module has no data segments**
>
> wabt 1.0.42, `wast2json memory_init.wast` (WebAssembly spec suite, 2.0).
> For the module at `memory_init.wast:190`
> `(module (func (export "test") (data.drop 0)))` the written binary holds
> the type, function, export and code sections, and no DataCount section
> (id 12). The code section uses a data index (`data.drop 0`, 0xFC 0x09).
> Spec 2.0 section 5.5.16 says the data count section "must be present if
> any data index occurs in the code section", so the binary is malformed
> rather than invalid, and an engine reports "malformed" where the script
> expects `assert_invalid` "unknown data segment". The same happens for
> `memory_init.wast:227` (`memory.init 1`, no memory, no data segments).
> Expected: emit a DataCount section (count 0) whenever the code section
> uses `memory.init` or `data.drop`, so the binary keeps the error the text
> module has.

No open defects are known. The unit tests (`wasmvm_unit_tests`, 88 tests;
`ctest </dev/null` runs them in 7 groups plus `spec`) pass in the plain
build, under the address and undefined-behaviour sanitizers, and under
valgrind.

## Known limits (not defects - behaviour by design, written down)

- **A v128 takes two public slots.** At the interface (`wasmvm_call`
  arguments, `wasmvm_results`, host function arguments and results,
  `wasmvm_host_resume`, `wasmvm_global_get`) a v128 value is two `uint64_t`
  slots, bytes 0-7 first; slot counts include the extra one
  (`wasmvm_engine.h`). A host function may have at most 16 results and at
  most 32 result slots.
- **An instance must outlive every instance that imported from it.** Imports
  of functions, tables, memories and globals of another instance
  (`WasmvmHostExport`) share that instance's storage; the engine counts no
  references, so the host frees importers first.
- **A host global is copied** into the importing instance (a `WasmvmHostGlobal`
  is a value, not a shared cell); globals shared between instances come from
  `WasmvmHostExport`.
- **A host function may have at most 16 results**; one with more is not
  matched (instantiation fails with `WASMVM_ERR_IMPORT`).
- **NaN bit patterns of arithmetic results come from the host's IEEE
  operations.** Spec 4.3.3 allows any arithmetic NaN; the host's quieted
  input NaN meets that rule. Measured only on x86-64 (WSL, gcc); other
  hosts are not checked yet. The spec suite's nan:canonical and
  nan:arithmetic checks pass on that host.
- **Bulk instructions cost one budget unit** whatever their length
  (PLAN.md section 1).
- The decoder does not decode instructions inside function bodies; the
  validator does (`wasmvm_vbody.c`). A body that cannot be decoded is reported
  by `wasmvm_module_validate` with a decode result code (for example
  `WASMVM_ERR_BAD_OPCODE`, `WASMVM_ERR_BODY_END`); the result code, not the
  function, says whether the module is malformed or invalid.
- When a vector count is larger than the bytes left could ever hold, the
  decoder reports "unexpected end of data" before looking at the first item,
  so a damaged first item in such a vector is reported as truncation.
