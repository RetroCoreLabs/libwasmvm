# The .snx program format (add-on)

This is the document of the .snx add-on of libwasmvm (library
`libwasmvm_snx`, header `wasmvm/wasmvm_snx.h`, source `src/addons/snx/`).
It is written for compiler writers: a PLANC, NPL or MAC compiler (or any
other) must be able to produce a correct `.snx` file from this page and
[wasm-format.md](wasm-format.md).

A `.snx` file is a **standard WebAssembly binary module**, byte for byte.
The sintranx extras live in named custom sections (id 0), which every
standard tool skips. A compiler therefore has two jobs:

1. Write a valid WebAssembly module: [wasm-format.md](wasm-format.md),
   sections A.1 to A.10 ("Part A" below means that document).
2. Add the sintranx custom sections and the door import (Part B).

**Status: Part A is fixed by the WebAssembly specification. Part B lists
what the owner decided on 2026-12-04; every point still marked "OPEN -
owner decides" is not decided; do not build on it yet.**

![How a .snx program fits: build flow, what is in the file, the call record, how sintranx loads and runs it](images/snx-on-the-engine.png)

![One monitor call through the door, step by step](images/snx-door-sequence.png)

## Contents

- Part A - the standard WebAssembly module: [wasm-format.md](wasm-format.md)
- Part B - sintranx custom sections
- Part C - list of points: decided and open

---

# Part B - sintranx custom sections (DRAFT)

Everything in this part is a proposal. **Nothing here is decided.** Points
marked **OPEN - owner decides** wait for the owner. A compiler must not
emit these sections until they are decided; the engine will not require
them until then.

### Decided by the owner, 2026-12-04

- **Sections (B.1, B.2):** every sintranx part is a custom section named `snx.<name>`, placed
  right after the file header. `snx.version` is REQUIRED in every .snx; a loader refuses a file
  whose version is newer than it knows, with a clear message. Unknown `snx.` sections are skipped.
- **The door (B.3):** the argument block is the ND-500 monitor call block a PLANC program already
  builds: a count, then the addresses of the arguments, all offsets in the program's linear memory,
  stored in ND-500 byte order (big-endian), served by ndmonlib's ND-500 parameter path. If this
  hurts other languages or costs real overhead, a new .snx block behind a facade comes instead.
  The import (owner, 2026-12-04; the call record replaced the first three-number form the same
  day, analysis in sintranx src/docs/analysis-snx-door.md): module "snx", field "mon_call", type
  (i32 base, i32 record) -> i32. base = the byte offset in "memory" where the program's address
  0 lies; record = the program address of the call record. All words are 32-bit big-endian:

      0  header size in bytes (16 now; a larger value means newer fields follow, which an
         older sintranx skips; a value below 16 is refused as -2)
      1  monitor call number
      2  W1: the program's W1 before the call; sintranx writes the final W1 after it
         (a result value, or the error code when K is set)
      3  flags, written by sintranx: bit 0 = K; other bits 0
      then, at record + header size, the ND-500 call block: the operand count, then one
      address per operand (at most 16), unchanged

  Result: 0 done (K flag clear, out values written); above 0 done with the K flag
  set, the value is the SINTRAN error code (also in W1); below 0 the door could not
  carry out the call and sintranx stops the program with a named message, never returning:
  -1 call number unknown, -2 block or operand address outside memory, -3 call known but not
  built in ndmonlib. Monitor call 0 (exit) does not return; _start returning is the same as it.
- **Start (B.4):** the program exports a function `_start` and its memory as `memory` (what clang
  and wasi-sdk produce by default). The exit status goes through SINTRAN's exit-program call.
- **Name (B.7):** an `snx.name` section with the program name, source language and compiler version.
- **Needs (B.5):** left out for now (the engine refuses an unknown call by name when it is made).
- **Debug (B.8):** standard DWARF in the `.debug_*` custom sections.
- **Limits (B.6):** one memory, 64 MiB by default; SYSTEM can set another limit in sintranx's
  settings. At most 16 operands per monitor call.

### Section layouts (fixed 2026-12-04, read by `wasmvm_snx_info` in wasmvm_snx.h)

Encodings as Part A: u32 is LEB128 (A.2), a name is a u32 length plus UTF-8 bytes (A.3).
Each section's payload must end exactly after its last field; any byte left over, a bad
LEB128 or bad UTF-8 is a badly formed section (`WASMVM_ERR_SNX_MALFORMED`). Only the first
section of each name is read.

| Section | Payload, in this order | Rules |
|---------|------------------------|-------|
| `snx.version` | `format_version:u32` | Required (`WASMVM_ERR_SNX_NO_VERSION` when missing). 0 is badly formed. Above `WASMVM_SNX_FORMAT_VERSION` (now 1) is refused with `WASMVM_ERR_SNX_TOO_NEW`. |
| `snx.name` | `program:name language:name compiler:name` | Optional. Three names: program name, source language, compiler version. |

Example, version 1: `00 0D 0B 73 6E 78 2E 76 65 72 73 69 6F 6E 01`.

`wasmvm_snx_check_entry` reports, without refusing anything: whether the door import
`snx`/`mon_call` with type (i32, i32) -> i32 is there, whether that name is imported
with another kind or type, how many other imports there are, and whether `_start` (a function
of type () -> ()) and `memory` (a memory) are exported.

## B.1 General rules (proposal)

- All sintranx data is in custom sections (id 0), so standard tools still
  read the file.
- Section names start with a common prefix, proposed `snx.`.
  **OPEN - owner decides:** the prefix.
- Inside a section, numbers use the same LEB128 and name encodings as Part A.
- A section the engine does not know is skipped (so newer files still load
  on older engines), unless B.2 says it is required.
  **OPEN - owner decides:** whether there is a way to mark a section as
  "must understand".
- Where in the file (before or after the standard sections).
  **OPEN - owner decides.** Proposal: right after the header, so a loader
  can read them without scanning the whole file.

## B.2 Version section (proposal name `snx.version`)

Proposed contents: `format_version:u32`, the version of the `.snx` rules
the file follows.
**OPEN - owner decides:** the name; whether it is required in every `.snx`;
what a loader does with a newer version (refuse, or try); whether a minimum
engine version is also stored.

## B.3 The host call door

sintranx gives programs one door into the system: "make a call" with a MON
number and the address of an argument block in the program's linear memory.
In the module this is an **imported function**.

**OPEN - owner decides:**

- module name (for example `"snx"` or `"sintran"`) and field name (for
  example `"mon"`);
- the function type, for example `(i32 mon_number, i32 arg_block_address)
  -> (i32 status)`, and what the status means;
- the layout of the argument block (word size, byte order - SINTRAN data
  is 16-bit big-endian words while WebAssembly memory is little-endian);
- whether there is one door only, or more imports later;
- how errors are returned (status value, or a field in the block).

## B.4 Entry point and exports

**OPEN - owner decides:** how sintranx starts a program: an export with a
fixed name (for example `"main"` or `"_start"`), or the start section; its
type (arguments, exit status); whether the memory must be exported and
under which name.

## B.5 Needs section (proposal name `snx.needs`)

Proposed: a list of what the program needs from the system - for example
MON calls it may use, or the target it was compiled for (ND-100, ND-500
style), so a loader can refuse early with a clear message.
**OPEN - owner decides:** whether this section exists, its name, and its
contents.

## B.6 Limits

Proposed: the program may ask for a maximum memory size, stack depth and
similar in a custom section; sintranx clamps them to its own limits.
**OPEN - owner decides:** whether programs state limits at all, or only the
memory section's maximum is used; the default page limit.

## B.7 Name section (proposal name `snx.name`)

Proposed: the SINTRAN file name or program name, and the source language
and compiler that made it (for example `"PLANC"`, compiler version).
**OPEN - owner decides:** the name and contents; whether the standard
`name` section (spec 7.4) is used for function names instead of our own.

## B.8 Debug information

Proposed: source file names and line numbers per instruction offset, so the
debugger (octal radix, as the ND tools print) can show source lines.
**OPEN - owner decides:** our own format in a `snx.*` section, or DWARF in
the standard `.debug_*` custom sections that other tools read.

---

# Part C - list of points: decided and open

The owner decided most points on 2026-12-04. The words "OPEN - owner decides" left in the
proposal text of B.1 to B.8 are older than that block; where they differ, the "Decided by the
owner, 2026-12-04" block in Part B and this table win.

| # | Point | Where | State |
|---|-------|-------|-------|
| C1 | Custom section name prefix (`snx.`?) | B.1 | DECIDED: `snx.<name>`. Decided 2026-12-04, see "Decided by the owner" in Part B, Sections. |
| C2 | Mark a section "must understand"? | B.1 | DECIDED: no mark; an unknown `snx.` section is skipped. Decided 2026-12-04, see "Decided by the owner" in Part B, Sections. |
| C3 | Place of sintranx sections in the file | B.1 | DECIDED: right after the file header. Decided 2026-12-04, see "Decided by the owner" in Part B, Sections. |
| C4 | Version section: name, required, newer-version rule, min engine version | B.2 | DECIDED: `snx.version`, required, a newer version is refused with a clear message (Decided 2026-12-04, see "Decided by the owner" in Part B, Sections; layout in "Section layouts"). STILL OPEN: a lowest engine version. |
| C5 | Host door: module/field name | B.3 | DECIDED: module `snx`, field `mon_call`. Decided 2026-12-04, see "Decided by the owner" in Part B, The door. |
| C6 | Host door: function type and status meaning | B.3 | DECIDED: (i32 base, i32 record) -> i32; 0 done, above 0 error code with K set, below 0 the program is stopped (-1, -2, -3). Decided 2026-12-04, see "Decided by the owner" in Part B, The door. |
| C7 | Host door: argument block layout, word size, byte order | B.3 | DECIDED: the call record (16-byte header, call number, W1, flags) then the ND-500 call block; 32-bit words, big-endian. Decided 2026-12-04, see "Decided by the owner" in Part B, The door. |
| C8 | One door or several imports | B.3 | DECIDED: one door, `snx`/`mon_call`. Decided 2026-12-04, see "Decided by the owner" in Part B, The door. |
| C9 | Error reporting through the door | B.3 | DECIDED: the result value, W1 and the K flag in the call record. Decided 2026-12-04, see "Decided by the owner" in Part B, The door. |
| C10 | Entry point: export name or start section; its type; exit status | B.4 | DECIDED: export `_start`; exit status through SINTRAN's exit-program call; `_start` returning is the same as monitor call 0. Decided 2026-12-04, see "Decided by the owner" in Part B, Start and The door. |
| C11 | Memory export required, and its name | B.4 | DECIDED: required, named `memory`. Decided 2026-12-04, see "Decided by the owner" in Part B, Start. |
| C12 | Needs section: exists? name? contents? | B.5 | DECIDED for now: no needs section; an unknown call is refused by name when it is made. Decided 2026-12-04, see "Decided by the owner" in Part B, Needs. |
| C13 | Program-stated limits; default page limit | B.6 | DECIDED: one memory, 64 MiB by default, SYSTEM can set another limit in sintranx's settings; at most 16 operands per call. Decided 2026-12-04, see "Decided by the owner" in Part B, Limits. STILL OPEN: whether a program can state its own limits. |
| C14 | Name section: name, contents; standard `name` section use | B.7 | DECIDED: `snx.name` with program name, source language and compiler version (layout in "Section layouts"). Decided 2026-12-04, see "Decided by the owner" in Part B, Name. STILL OPEN: use of the standard `name` section. |
| C15 | Debug info: own format or DWARF | B.8 | DECIDED: standard DWARF in the `.debug_*` sections. Decided 2026-12-04, see "Decided by the owner" in Part B, Debug. |
| C16 | Versioning of this document and of the .snx rules | B.2 | STILL OPEN. (The format version number itself is decided: `snx.version`, now 1.) |
