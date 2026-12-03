# snxwasm known defects

Each defect has a number, a name, how to see it, and its cause when known.
A failing spec test is listed here by its file and line; there is never a
"number of allowed failures".

No open defects found by the unit tests. The official spec test suite has
not been run yet (PLAN.md section 1), so its failures are not known; they
will be listed here by file and line when the runner exists.

## Known limits (not defects - behaviour by design, written down)

- **SIMD (v128) is refused.** Any v128 in a function type, local, global,
  block type, `select` type, or any 0xFD instruction makes
  `snxw_module_validate` return `SNXW_ERR_UNSUPPORTED`. SIMD is part of
  WebAssembly 2.0, so a valid 2.0 module can be refused (PLAN.md section 2).
- **Table and memory imports are refused** at instantiation with
  `SNXW_ERR_UNSUPPORTED`. Functions and globals can be imported from the
  host table (PLAN.md section 3).
- **A host function may have at most 16 results**; one with more is not
  matched (instantiation fails with `SNXW_ERR_IMPORT`).
- **NaN bit patterns of arithmetic results come from the host's IEEE
  operations.** Spec 4.3.3 allows any arithmetic NaN; the host's quieted
  input NaN meets that rule. Measured only on x86-64 (WSL, gcc); other
  hosts are not checked yet.
- **Bulk instructions cost one budget unit** whatever their length
  (PLAN.md section 4).
- The decoder does not decode instructions inside function bodies; the
  validator does (`snxw_vbody.c`).
- When a vector count is larger than the bytes left could ever hold, the
  decoder reports "unexpected end of data" before looking at the first item,
  so a damaged first item in such a vector is reported as truncation.
