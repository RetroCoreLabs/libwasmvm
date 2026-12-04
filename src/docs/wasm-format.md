# The WebAssembly binary module, byte by byte

This document is written for compiler writers: from this page alone a
compiler must be able to write a correct WebAssembly binary module that
libwasmvm (and any other engine) decodes and validates.

Reference: WebAssembly Specification, **Release 2.0** (2025-09-16), chapter 5
"Binary Format". "Spec 5.5.4" below means section 5.5.4 of that release.
Sections keep the numbers A.1 to A.10, which other documents cite.

## Contents

- A.1 What a module file is
- A.2 Numbers: bytes, LEB128, floats
- A.3 Names and vectors
- A.4 File header
- A.5 Sections: framing and order
- A.6 Types
- A.7 Each section in turn
- A.8 Instructions you will need first
- A.9 A complete worked example
- A.10 Checklist and common mistakes

## A.1 What a module file is

A WebAssembly binary module starts with the magic `\0asm` and version 1.
Extra data for one host or tool lives in named **custom sections**
(section id 0), which every standard tool skips. So `wasm-objdump`,
`wasm-validate`, browsers and other engines can all read a module that
carries such sections.

## A.2 Numbers

### Bytes

A byte is 8 bits, written here in hex: `0x7F`.

### LEB128 integers (spec 5.2.2)

Almost every number in a module is LEB128-encoded: 7 value bits per byte,
**lowest bits first**; bit 7 (`0x80`) of a byte is set when another byte
follows.

Types used in the format:

| Type | Meaning | Max bytes |
|------|---------|-----------|
| `u32` | unsigned 32-bit | 5 |
| `s32` | signed 32-bit (`i32.const` operand) | 5 |
| `s33` | signed 33-bit (block type index) | 5 |
| `s64` | signed 64-bit (`i64.const` operand) | 10 |

Rules a decoder checks (and so a compiler must keep):

- No more than the maximum bytes above, even with padding.
- In the last allowed byte, bits that do not fit the type must be zero
  (unsigned) or all equal to the sign (signed). For `u32`, the fifth byte
  may only use its low 4 bits: at most `0x0F`.
- **Padding is allowed** inside the maximum: `0x80 0x80 0x80 0x80 0x00` is a
  valid `u32` zero. This is useful for writing a size first and patching it
  later: reserve 5 bytes and fill in a padded LEB128.

Encoding an unsigned value:

```
do {
    byte = value & 0x7F;
    value >>= 7;
    if (value != 0) byte |= 0x80;
    emit(byte);
} while (value != 0);
```

Encoding a signed value (arithmetic shift):

```
more = 1;
while (more) {
    byte = value & 0x7F;
    value >>= 7;                       /* arithmetic: keeps the sign */
    if ((value == 0 && (byte & 0x40) == 0) || (value == -1 && (byte & 0x40) != 0))
        more = 0;
    else
        byte |= 0x80;
    emit(byte);
}
```

Examples:

| Value | Type | Bytes |
|-------|------|-------|
| 0 | u32 | `00` |
| 127 | u32 | `7F` |
| 128 | u32 | `80 01` |
| 624485 | u32 | `E5 8E 26` |
| 0xFFFFFFFF | u32 | `FF FF FF FF 0F` |
| -1 | s32 | `7F` |
| 63 | s32 | `3F` |
| 64 | s32 | `C0 00` (not `40`, which is -64) |
| -64 | s32 | `40` |
| -128 | s32 | `80 7F` |
| 42 | s32 | `2A` |

Watch out for signed values from 64 to 127: they need two bytes.

### Floats (spec 5.2.3)

`f32` and `f64` constants are stored as their IEEE 754 bit pattern,
**little-endian**, 4 or 8 bytes, not LEB128. `1.0f` is `00 00 80 3F`.

## A.3 Names and vectors (spec 5.1.3, 5.2.4)

A **vector** `vec(X)` is a `u32` count followed by that many items.

A **name** is a `vec(byte)`: `u32` length in bytes, then the bytes, which
must be valid UTF-8 (no overlong forms, no surrogates, nothing above
U+10FFFF). No terminating zero. Example: `"env"` is `03 65 6E 76`.

## A.4 File header (spec 5.5.16)

Every module starts with 8 bytes:

```
00 61 73 6D    magic "\0asm"
01 00 00 00    version 1, a little-endian 32-bit word (not LEB128)
```

Then zero or more sections, to the end of the file. A module with only the
header is valid (and does nothing).

## A.5 Sections (spec 5.5.2, 5.5.16)

Every section is:

```
id    : 1 byte
size  : u32       number of bytes of contents that follow
contents : size bytes
```

`size` must match the contents exactly: not one byte more or less. A simple
way to write a section: build the contents in a buffer, then emit id, LEB128
length, buffer.

Section ids and the **required order** (each standard section at most once):

| Order | Id | Section | Contents |
|-------|----|---------|----------|
| - | 0 | custom | name + any bytes; **any number, anywhere** |
| 1 | 1 | type | function types |
| 2 | 2 | import | imports |
| 3 | 3 | function | type index of each defined function |
| 4 | 4 | table | tables |
| 5 | 5 | memory | linear memories |
| 6 | 6 | global | globals |
| 7 | 7 | export | exports |
| 8 | 8 | start | start function |
| 9 | 9 | element | table initialisers |
| 10 | 12 | data count | number of data segments |
| 11 | 10 | code | function bodies |
| 12 | 11 | data | memory initialisers |

Note the data count section (id 12) comes **before** code (id 10). Empty
sections may be left out entirely. Unknown ids (13 and up) are an error.

## A.6 Types (spec 5.3)

### Value types

| Byte | Type |
|------|------|
| `7F` | i32 |
| `7E` | i64 |
| `7D` | f32 |
| `7C` | f64 |
| `7B` | v128 |
| `70` | funcref |
| `6F` | externref |

### Function type (spec 5.3.6)

```
60  vec(valtype) params  vec(valtype) results
```

Example `(i32, i32) -> (i32)`: `60 02 7F 7F 01 7F`.
Example `() -> ()`: `60 00 00`.

### Limits (spec 5.3.7)

```
00 min:u32             no maximum
01 min:u32 max:u32     with maximum
```

For memories the unit is a page of 65536 bytes. The host may set a lower
page limit per instance (design.md section 3).

### Table type (spec 5.3.9)

`reftype limits`, for example `70 00 01` = funcref table, at least 1 entry.

### Global type (spec 5.3.10)

`valtype mut`, where `mut` is `00` (constant) or `01` (variable).

## A.7 Each section

Index spaces (spec 2.5.1): **imports come first** in each index space. If a
module imports 2 functions and defines 3, the defined functions have
function indices 2, 3, 4. The same rule holds for tables, memories and
globals.

### Type section, id 1 (spec 5.5.4)

`vec(functype)`. Each different function signature appears once; functions
refer to it by index.

### Import section, id 2 (spec 5.5.5)

`vec(import)`, each:

```
module:name  field:name  kind:byte  description
```

| kind | description |
|------|-------------|
| `00` | `typeidx:u32` - a function |
| `01` | table type |
| `02` | limits - a memory |
| `03` | global type |

### Function section, id 3 (spec 5.5.6)

`vec(typeidx)`: one type index per **defined** function, in order. The code
section must have the same number of entries.

### Table section, id 4 (spec 5.5.7)

`vec(tabletype)`. Needed only for indirect calls (`call_indirect`), for
example procedure variables.

### Memory section, id 5 (spec 5.5.8)

`vec(limits)`. In 2.0 a module has at most one memory (imported or defined).
Example: `05 03 01 00 01` = one memory, at least 1 page, no maximum.

### Global section, id 6 (spec 5.5.9)

`vec(global)`, each `globaltype expr`, where `expr` is a **constant
expression** (spec 3.3.10): a sequence of the instructions below, ending
with `0B`:

| Bytes | Instruction |
|-------|-------------|
| `41 n:s32` | i32.const |
| `42 n:s64` | i64.const |
| `43 b0 b1 b2 b3` | f32.const |
| `44 b0..b7` | f64.const |
| `FD 0C b0..b15` | v128.const |
| `D0 reftype` | ref.null |
| `D2 funcidx:u32` | ref.func |
| `23 globalidx:u32` | global.get (only of an imported constant global) |
| `0B` | end |

Example, mutable i32 global starting at 0: `7F 01 41 00 0B`.

### Export section, id 7 (spec 5.5.10)

`vec(export)`, each `name kind:byte index:u32`, kinds as for imports
(`00` func, `01` table, `02` memory, `03` global). Names must be unique.

### Start section, id 8 (spec 5.5.11)

One `funcidx:u32`, a function of type `() -> ()` run when the module is
instantiated.

### Element section, id 9 (spec 5.5.12)

`vec(elem)`. Each segment starts with a `u32` flag 0-7:

| Flag | Layout | Meaning |
|------|--------|---------|
| 0 | `expr vec(funcidx)` | active, table 0, funcref |
| 1 | `00 vec(funcidx)` | passive |
| 2 | `tableidx expr 00 vec(funcidx)` | active, explicit table |
| 3 | `00 vec(funcidx)` | declarative |
| 4 | `expr vec(expr)` | active, table 0, funcref, items are expressions |
| 5 | `reftype vec(expr)` | passive |
| 6 | `tableidx expr reftype vec(expr)` | active, explicit table |
| 7 | `reftype vec(expr)` | declarative |

The `00` is the element kind (funcref). The `expr` after the flag is the
offset in the table (a constant expression). A compiler normally needs only
flag 0: `00 41 00 0B 02 05 06` = put functions 5 and 6 into table 0 at 0.

### Data count section, id 12 (spec 5.5.15)

One `u32`: the number of data segments. Required if function bodies use
`memory.init` or `data.drop`; otherwise optional. If present it must equal
the count in the data section (0 if there is no data section).

### Code section, id 10 (spec 5.5.13)

`vec(code)`, one entry per defined function, same order as the function
section. Each entry:

```
size:u32                       bytes in the rest of this entry
vec(locals)                    each: count:u32 valtype
instructions ... 0B            the body, ending with end
```

Parameters are locals 0..n-1 automatically; the `locals` vector declares
only the extra locals, numbered after the parameters. Example: two extra
i32 locals = `01 02 7F` (one group: 2 of i32). The total number of locals
must be below 2^32; this engine limits it to 50000 per function.

### Data section, id 11 (spec 5.5.14)

`vec(data)`, each starts with a `u32` flag:

| Flag | Layout | Meaning |
|------|--------|---------|
| 0 | `expr vec(byte)` | active, memory 0, at offset `expr` |
| 1 | `vec(byte)` | passive (copied later with `memory.init`) |
| 2 | `memidx:u32 expr vec(byte)` | active, explicit memory |

Example: put "Hi" at address 16: `00 41 10 0B 02 48 69`.

### Custom section, id 0 (spec 5.5.3)

```
name   any bytes up to the end of the section
```

May appear any number of times, before, between or after the other
sections. The standard `name` section (spec 7.4) gives function and local
names for debuggers.

## A.8 Instructions you will need first (spec 5.4)

Function bodies are byte-coded instructions. A small set covers a lot:

| Bytes | Instruction | Stack |
|-------|-------------|-------|
| `00` | unreachable | trap |
| `01` | nop | |
| `02 bt ... 0B` | block | |
| `03 bt ... 0B` | loop | branch goes to the start |
| `04 bt ... [05 ...] 0B` | if [else] | pops i32 |
| `0C l:u32` | br | |
| `0D l:u32` | br_if | pops i32 |
| `0F` | return | |
| `10 f:u32` | call | |
| `11 t:u32 00` | call_indirect (type t, table 0) | pops i32 index |
| `1A` | drop | |
| `20 x:u32` / `21 x:u32` / `22 x:u32` | local.get / local.set / local.tee | |
| `23 x:u32` / `24 x:u32` | global.get / global.set | |
| `28 align:u32 offset:u32` | i32.load | pops address |
| `36 align:u32 offset:u32` | i32.store | pops value, address |
| `41 n:s32` | i32.const | |
| `45` | i32.eqz | |
| `46` `47` `48` `4A` | i32.eq ne lt_s gt_s | |
| `6A` `6B` `6C` `6D` | i32.add sub mul div_s | |

Block type `bt` (spec 5.4.1): `40` = no result, a value type byte = one
result, or a type index as `s33` for several. `align` is log2 of the
alignment (2 for a 4-byte i32 load). The full opcode list is spec 5.4.

## A.9 A complete worked example

A module that imports one host function, has one page of memory with "Hi"
at address 16, and exports a function `main` that calls the import with 16
and returns its result. **The import name `"env" "call"` and its type here
are only for the example; the real door is OPEN (B.3).**

```
00 61 73 6D 01 00 00 00         header

01 06                           type section, 6 bytes
   01                           1 type
   60 01 7F 01 7F               type 0: (i32) -> (i32)

02 0C                           import section, 12 bytes
   01                           1 import
   03 65 6E 76                  module "env"
   04 63 61 6C 6C               field "call"
   00 00                        function, type 0  -> function index 0

03 02                           function section
   01 00                        1 function, type 0 -> function index 1

05 03                           memory section
   01 00 01                     1 memory, min 1 page

07 08                           export section, 8 bytes
   01                           1 export
   04 6D 61 69 6E 00 01         "main", function 1

0A 08                           code section, 8 bytes
   01                           1 body
   06                           body size 6
   00                           no extra locals
   41 10                        i32.const 16
   10 00                        call 0 (the import)
   0B                           end (the result stays on the stack)

0B 08                           data section, 8 bytes
   01                           1 segment
   00 41 10 0B                  active, memory 0, offset i32.const 16
   02 48 69                     2 bytes "Hi"
```

Total 69 bytes (this exact module is one of the unit-test samples). Section sizes count only the bytes after the size field.
(The parameter of function 1 is unused; it shares type 0 for brevity.)

## A.10 Checklist and common mistakes

- Header is exactly `00 61 73 6D 01 00 00 00`.
- Every section size equals its contents exactly. Patch sizes after writing
  the contents, or use padded 5-byte LEB128.
- Sections in the order of A.5; data count before code.
- Function and code sections have the same count.
- Imported items take the low indices.
- Signed constants 64-127 need two bytes (`C0 00` for 64).
- Every body and every constant expression ends with `0B`.
- Names are UTF-8 with a length prefix, no zero byte.
- Check output with a standard tool, e.g. `wasm-validate` from wabt.
