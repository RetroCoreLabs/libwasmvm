# snxwasm known defects

Each defect has a number, a name, how to see it, and its cause when known.
A failing spec test is listed here by its file and line; there is never a
"number of allowed failures".

No open defects.

## Known limits (not defects - behaviour by design, written down)

- The decoder does not decode instructions inside function bodies. It checks
  only that a body ends with `0x0B`. Instruction checking is the validator's
  job (PLAN item 1).
- When a vector count is larger than the bytes left could ever hold, the
  decoder reports "unexpected end of data" before looking at the first item,
  so a damaged first item in such a vector is reported as truncation.
