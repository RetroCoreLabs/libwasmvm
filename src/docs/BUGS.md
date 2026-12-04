# snxwasm known defects

Each defect has a number, a name, how to see it, and its cause when known.
A failing spec test is listed here by its file and line; there is never a
"number of allowed failures". The `spec` ctest stays red while any entry
below is open.

## Spec test suite (src/external/testsuite, pinned to the 2.0 suite)

Last run: 90 files, 27430 commands passed, 7 failed, 0 files broken;
581 text-format asserts not applicable (snxwasm reads only the binary
format); the 58 `simd_*.wast` files are not run because SIMD is refused
(see "Known limits"). Run it with `ctest -R spec </dev/null` (needs
`-DSNXW_WAST2JSON=<path to wast2json>` at configure time).

### B1 - align.wast: alignment exponent 32 and 64 expected "malformed"

- `align.wast:892`, `:911`, `:930`, `:949`, `:968` - `assert_malformed`
  "malformed memop flags". The modules use `i32.load` with an alignment
  exponent of 32 (0x20) or 64 (0x40) and more.
- snxwasm decodes them (the memarg is two u32 numbers, spec 2.0 5.4.6) and
  then refuses them in validation (`SNXW_ERR_INVALID`, spec 3.3.7:
  2^align must not be larger than the access width), so the runner sees
  "invalid", not "malformed".
- Cause: the release 2.0 TEXT (binary/instructions.rst at tag wg-2.0,
  checked 2026-12-04) has no rule that makes a large alignment malformed;
  the 2.0 test suite expects one (the reference interpreter's decoder
  checks the flags while decoding). The spec text and its own suite
  disagree. OPEN for the owner: follow the suite (refuse align >= 32 while
  decoding, with a decode code) or keep following the text and keep this
  entry.

### B2 - memory_init.wast: data.drop / memory.init without data segments

- `memory_init.wast:190` - `assert_invalid` "unknown data segment" for a
  module that uses `data.drop 0` and has no data segments.
- `memory_init.wast:227` - `assert_invalid` "unknown memory 0" for a module
  that uses `memory.init 1` and has no memory and no data segments.
- snxwasm refuses both as malformed (`SNXW_ERR_DATA_COUNT`): the `.wasm`
  that wast2json (wabt 1.0.42) writes for them has a data index in the code
  but no data count section, and spec 2.0 5.5.16 says such a binary is
  malformed (`binary.wast:494` and `:517` test exactly that rule and pass).
- Cause: the suite means the TEXT module (where the error is the missing
  segment or memory); the binary that the converter makes from it leaves
  the data count section out, which turns it into a different error. Not a
  fault in the engine as far as checked. OPEN for the owner: accept this as
  a converter artefact (and decide how the gate treats it - the rules allow
  no ignore list), or convert these two modules another way.

No other defects are known. The unit tests (`ctest </dev/null`, 79 tests)
pass in the plain build, under the address and undefined-behaviour
sanitizers, and under valgrind.

## Known limits (not defects - behaviour by design, written down)

- **SIMD (v128) is refused.** Any v128 in a function type, local, global,
  block type, `select` type, or any 0xFD instruction makes
  `snxw_module_validate` return `SNXW_ERR_UNSUPPORTED`. SIMD is part of
  WebAssembly 2.0, so a valid 2.0 module can be refused (PLAN.md section 1).
  The 58 `simd_*.wast` files of the suite are not run for this reason; the
  spec runner lists them by name on every run.
- **An instance must outlive every instance that imported from it.** Imports
  of functions, tables, memories and globals of another instance
  (`SnxwHostExport`) share that instance's storage; the engine counts no
  references, so the host frees importers first.
- **A host global is copied** into the importing instance (a `SnxwHostGlobal`
  is a value, not a shared cell); globals shared between instances come from
  `SnxwHostExport`.
- **A host function may have at most 16 results**; one with more is not
  matched (instantiation fails with `SNXW_ERR_IMPORT`).
- **NaN bit patterns of arithmetic results come from the host's IEEE
  operations.** Spec 4.3.3 allows any arithmetic NaN; the host's quieted
  input NaN meets that rule. Measured only on x86-64 (WSL, gcc); other
  hosts are not checked yet. The spec suite's nan:canonical and
  nan:arithmetic checks pass on that host.
- **Bulk instructions cost one budget unit** whatever their length
  (PLAN.md section 2).
- The decoder does not decode instructions inside function bodies; the
  validator does (`snxw_vbody.c`). A body that cannot be decoded is reported
  by `snxw_module_validate` with a decode result code (for example
  `SNXW_ERR_BAD_OPCODE`, `SNXW_ERR_BODY_END`); the result code, not the
  function, says whether the module is malformed or invalid.
- When a vector count is larger than the bytes left could ever hold, the
  decoder reports "unexpected end of data" before looking at the first item,
  so a damaged first item in such a vector is reported as truncation.
