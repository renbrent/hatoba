# Phase 7: Floats, Bitwise Operators, String Operations & Math Builtins

## Overview

Phase 7 extends the Hatoba type system and instruction set with four sub-phases: **floating-point numbers**, **bitwise operators**, **string operations**, and **math builtins**. Each sub-phase touches all pipeline stages — lexer through emission — and is independently testable.

**Pipeline (unchanged):**
```
source → lex → parse → [process imports] → semantic → lower → [opt] → emit → binary
```

Four sub-phases (7A–7D), modifying 14 source files plus 4 new test cases. All 48 tests pass (24 tests x 2 opt levels). Zero compiler warnings.

---

## 7A — Float Type

Adds 64-bit IEEE 754 doubles as a first-class type. Floats are stored as bitcast `int64` values in GPR registers through the calling convention, avoiding SysV XMM ABI complexity. SSE2 instructions handle the actual arithmetic.

### Lexer & Parser

New tokens: `TOK_FLOAT_TYPE` (keyword `float`), `TOK_FLOAT_LIT` (e.g. `3.14`). The lexer detects float literals by checking for `.` followed by a digit after scanning an integer prefix:

```c
if (src[pos] == '.' && pos + 1 < len && isdigit(src[pos + 1])) {
    pos++;
    while (pos < len && isdigit(src[pos])) buf[bi++] = src[pos++];
    /* emit TOK_FLOAT_LIT */
}
```

New AST node: `NODE_FLOAT_LIT` with `struct { double value; } float_lit`.

### Type System

`TYPE_FLOAT` added to `TypeKind`. Semantic rules:
- `float OP float → float` for `+ - * /`
- `float CMP float → bool` for `< > <= >= == !=`
- Unary `-float → float`
- No implicit int↔float conversion — mixed operands are a type error
- `print(float)` accepted

### IR Opcodes (14 new)

```
IR_CONST_FLOAT    — dest = double (bitcast in int_val)
IR_FADD/FSUB/FMUL/FDIV/FNEG — float arithmetic
IR_FCMP_EQ/NE/LT/GT/LE/GE  — float comparison → int 0/1
IR_PRINT_FLOAT    — print float with 6 decimal places
```

### Lowering

`NODE_FLOAT_LIT` → `IR_CONST_FLOAT` via `memcpy` bitcast (double → int64). Binary operators dispatch to `IR_FADD` etc. when operand type is `TYPE_FLOAT`.

### x86 Encoding

New XMM register enum (`X86_XMM0..XMM7`) and unsigned condition codes (`X86_CC_B/AE/BE/A`) for float comparisons after `ucomisd`. SSE2 instructions:

| Instruction | Encoding | Usage |
|-------------|----------|-------|
| `movsd xmm, [mem]` | F2 0F 10 | load double |
| `movsd [mem], xmm` | F2 0F 11 | store double |
| `addsd` | F2 0F 58 | float add |
| `subsd` | F2 0F 5C | float sub |
| `mulsd` | F2 0F 59 | float mul |
| `divsd` | F2 0F 5E | float div |
| `ucomisd` | 66 0F 2E | float compare |
| `cvttsd2si` | F2 REX.W 0F 2C | double → int64 |
| `cvtsi2sd` | F2 REX.W 0F 2A | int64 → double |

### ELF Print Float Runtime

`_htb_print_float(rdi = bitcast double)`: Checks sign, converts integer part via digit loop, fractional part via multiply-by-1000000 and digit extraction. Outputs `[sign]integer.fraction\n` with 6 decimal places. No libc dependency.

### Float Negation

Uses `btc rax, 63` (bit test and complement) to flip the sign bit of the bitcast int64, avoiding any XMM register usage.

---

## 7B — Bitwise Operators

Adds six bitwise operators with proper precedence levels between logical and arithmetic operators.

### Tokens & Precedence

New tokens: `TOK_AMP (&)`, `TOK_PIPE (|)`, `TOK_CARET (^)`, `TOK_TILDE (~)`, `TOK_SHL (<<)`, `TOK_SHR (>>)`.

Precedence chain (highest to lowest at the binary level):
```
unary (~, -, not) → mul/div/mod → add/sub → shift (<<, >>) →
comparison (<, >, <=, >=) → equality (==, !=) →
bitand (&) → bitxor (^) → bitor (|) → logical (and, or)
```

Four new parsing functions inserted between `parse_comparison` and `parse_addition`:

```c
parse_expr → parse_bitor → parse_bitxor → parse_bitand →
parse_comparison → parse_shift → parse_addition → ...
```

### IR Opcodes (6 new)

```
IR_BIT_AND/BIT_OR/BIT_XOR  — binary bitwise
IR_BIT_NOT                   — unary bitwise complement
IR_SHL/SHR                   — left/right shift (arithmetic right)
```

### x86 Encoding

| Instruction | Encoding | Usage |
|-------------|----------|-------|
| `not reg` | REX.W F7 /2 | bitwise NOT |
| `xor reg, [mem]` | REX.W 33 /r | bitwise XOR |
| `shl reg, cl` | REX.W D3 /4 | left shift |
| `sar reg, cl` | REX.W D3 /7 | arithmetic right shift |

`BIT_AND` and `BIT_OR` reuse existing `and_reg_mem` and `or_reg_mem` encoders.

### Optimizer

All six bitwise ops participate in constant folding:

```c
case IR_BIT_AND: *result = a & b; return 1;
case IR_BIT_OR:  *result = a | b; return 1;
case IR_BIT_XOR: *result = a ^ b; return 1;
case IR_SHL:     *result = a << b; return 1;
case IR_SHR:     *result = a >> b; return 1;
```

Unary `BIT_NOT` folds via `result = ~a`.

---

## 7C — String Operations

Three operations on the existing `str` type:

1. `len(str) → int` — string length
2. `str[i] → str` — single-character indexing (returns 1-char string)
3. `str + str → str` — concatenation

### Semantic Rules

- `len()` extended to accept both `TYPE_ARRAY` and `TYPE_STR`
- `str[int] → str` (new case in `NODE_INDEX_EXPR`)
- `str + str → str` (new case in binary `TOK_PLUS`, checked before int/float)

### IR Opcodes (3 new)

```
IR_STRLEN      — dest = strlen(src1)
IR_STR_INDEX   — *dest = src1[src2]; writes char+null into alloca buffer
IR_STR_CONCAT  — dest = src1 + src2 (heap-allocated new string)
```

### Lowering

**`len(str)`**: Emits `IR_STRLEN` when the argument is `TYPE_STR` (vs. `IR_LOAD` for arrays).

**`str[i]`**: Allocates an 8-byte stack buffer via `IR_ALLOCA`, then emits `IR_STR_INDEX` which writes the character and null terminator into `*dest`. The dest temp retains its alloca pointer value.

**`str + str`**: Emits `IR_STR_CONCAT` directly. The result is a heap-allocated buffer.

### ELF Runtime Routines (3 new)

**`_htb_strlen(rdi) → rax`**: Leaf function. `xor rax,rax; loop: cmp byte[rdi],0; je done; inc rdi; inc rax; jmp loop`.

**`_htb_alloc(rdi=size) → rax`**: Bump allocator using `brk` syscall (syscall 12). Calls `brk(0)` to get current break, then `brk(current+size)` to extend, returns old break as the allocation pointer.

**`_htb_str_concat(rdi=s1, rsi=s2) → rax`**: Saves strings in callee-saved registers (R12, R13). Calls `_htb_strlen` on each, `_htb_alloc(len1+len2+1)`, then byte-copies both strings into the new buffer with null terminator.

### NASM Emission

- `IR_STRLEN`: Inline loop with private labels
- `IR_STR_INDEX`: Inline `movzx` + byte store to alloca buffer
- `IR_STR_CONCAT`: Push callee-saved regs, inline strlen loops, `call malloc`, `rep movsb` for copies

### Optimizer

`IR_STR_CONCAT` and `IR_STR_INDEX` marked as side-effecting (heap alloc and memory write respectively). `IR_STRLEN` is pure — can be eliminated by DCE if result is unused.

---

## 7D — Math Builtins

Five math functions operating on floats: `sqrt`, `sin`, `cos`, `floor`, `ceil`. Each takes one `float` argument and returns `float`.

### Semantic Validation

Name-dispatched in `check_expr()`, same pattern as `len()` and `exit()`:

```c
if (strcmp(n->call.name, "sqrt") == 0 || ...) {
    /* validate: exactly 1 arg, must be TYPE_FLOAT */
    n->type = make_type(TYPE_FLOAT);
}
```

### IR Opcodes (5 new)

```
IR_SQRT   — dest = sqrt(src1)
IR_SIN    — dest = sin(src1)
IR_COS    — dest = cos(src1)
IR_FLOOR  — dest = floor(src1)
IR_CEIL   — dest = ceil(src1)
```

All are unary (src1 → dest), same dump format as `IR_NEG`/`IR_STRLEN`.

### Lowering

Each builtin call dispatches to its IR opcode:

```c
IROp mop = (IROp)-1;
if (strcmp(n->call.name, "sqrt") == 0)  mop = IR_SQRT;
if (strcmp(n->call.name, "sin") == 0)   mop = IR_SIN;
/* ... */
if ((int)mop != -1) {
    int arg_t = lower_expr(ctx, n->call.args[0]);
    int t = new_temp(ctx);
    IRInst inst = mkinst(mop);
    inst.dest = t;
    inst.src1 = arg_t;
    emit(ctx, inst);
    return t;
}
```

### x86 Encoding (6 new functions)

| Instruction | Encoding | Usage |
|-------------|----------|-------|
| `sqrtsd xmm, [mem]` | F2 0F 51 | square root (SSE2) |
| `roundsd xmm, [mem], imm8` | 66 0F 3A 0B | floor/ceil (SSE4.1) |
| `fld qword [mem]` | DD /0 | load to x87 FPU stack |
| `fstp qword [mem]` | DD /3 | store from x87 FPU stack |
| `fsin` | D9 FE | sine (x87) |
| `fcos` | D9 FF | cosine (x87) |

### ELF Emission

- `IR_SQRT`: `sqrtsd xmm0, [src]; movsd [dest], xmm0`
- `IR_SIN`: `fld [src]; fsin; fstp [dest]` — uses x87 FPU since SSE2 has no sin instruction
- `IR_COS`: `fld [src]; fcos; fstp [dest]` — same x87 approach
- `IR_FLOOR`: `roundsd xmm0, [src], 0x09; movsd [dest], xmm0` — imm8=9 means round toward negative infinity
- `IR_CEIL`: `roundsd xmm0, [src], 0x0A; movsd [dest], xmm0` — imm8=10 means round toward positive infinity

### NASM Emission

Direct text output of the same instructions (`sqrtsd`, `fld/fsin/fstp`, `roundsd`).

---

## Design Decisions

### Why bitcast floats through GPRs instead of using XMM ABI?

Hatoba only calls its own functions — there's no FFI or libc interop in the ELF backend. Passing floats as bitcast int64 values in RDI/RSI/etc. means the calling convention, parameter passing, and stack frame layout require zero changes from the integer-only design. The `print_float` runtime receives the bitcast in RDI and moves it to XMM0 internally. This avoids the complexity of tracking which arguments are float vs. integer for register allocation.

### Why x87 FPU for sin/cos but SSE2 for everything else?

SSE2 has no scalar sine or cosine instruction. The x87 FPU provides `fsin` and `fcos` as single instructions that operate on the FPU stack. The approach is: `fld` the double from memory onto the FPU stack, execute `fsin`/`fcos`, then `fstp` the result back to memory. This avoids implementing Taylor series or CORDIC in machine code. `sqrt`, `floor`, and `ceil` use SSE2 (`sqrtsd`, `roundsd`) since those instructions exist.

### Why brk-based allocation for string concatenation?

The ELF backend is self-contained with no libc. `brk` (syscall 12) is the simplest allocation mechanism — call `brk(0)` to get the current break, then `brk(current + size)` to extend. The allocator is a bump allocator with no free. This is acceptable for a teaching compiler where programs are short-lived. The NASM backend uses `extern malloc` since it already links with libc.

### Why is str[i] a 1-char string instead of a char type?

Hatoba has no char type. `str[i]` returns a `str` — a 1-character null-terminated string in an 8-byte stack buffer (via `ALLOCA`). This keeps the type system simple while still allowing character-level access. The `IR_STR_INDEX` instruction writes the byte and null terminator into the alloca buffer, and the dest temp retains its pointer value unchanged.

### Why are bitwise ops in the constant folder but float ops are not?

Integer constant folding is exact — `3 & 5` always equals `1`. Float constant folding would require the compiler's host floating-point behavior to match the target's, which is generally true for IEEE 754 but adds complexity for edge cases (NaN, infinity, signed zero). Since the optimization benefit is minimal for a teaching compiler, float constants are left for the hardware to compute at runtime.

---

## Verification

```
$ make clean && make
# zero warnings

$ make test
Results: 48 passed, 0 failed

$ ./hatoba tests/float_basic.htb -o /tmp/test && /tmp/test
1.500000
-2.500000
6.250000
2.000000
true
false
3.141500

$ ./hatoba tests/bitwise.htb -o /tmp/test && /tmp/test
1
14
5
-43
40
5
5
14
5

$ ./hatoba tests/string_ops.htb -o /tmp/test && /tmp/test
5
h
o
foobar
6
xyz
3

$ ./hatoba tests/math_builtins.htb -o /tmp/test && /tmp/test
2.000000
3.000000
4.000000
0.000000
1.000000
3.000000
2.000000
3.000000
```

---

## Files Summary

| File | Action | Description |
|------|--------|-------------|
| `src/lexer.h` | modified | +8 tokens (float, bitwise, shift) |
| `src/lexer.c` | modified | float literal scanning, `<< >>` two-char tokens, `& \| ^ ~` single-char |
| `src/ast.h` | modified | `TYPE_FLOAT`, `NODE_FLOAT_LIT`, float_lit union member |
| `src/parser.c` | modified | float type/literal parsing, 4 bitwise precedence levels, `~` unary |
| `src/semantic.c` | modified | float type rules, bitwise type rules, string ops, math builtins |
| `src/ir.h` | modified | +28 opcodes (14 float, 6 bitwise, 3 string, 5 math) |
| `src/ir.c` | modified | opcode names and dump formatting for all 28 new opcodes |
| `src/lower.c` | modified | float/bitwise/string/math lowering |
| `src/opt.c` | modified | bitwise constant folding, string/float side-effect tracking |
| `src/x86enc.h` | modified | XMM enum, unsigned CCs, 15 new instruction declarations |
| `src/x86enc.c` | modified | 15 new x86 encoding functions (SSE2, SSE4.1, x87) |
| `src/emit_elf.c` | modified | 28 new emit cases, 4 runtime routines (print_float, strlen, alloc, str_concat) |
| `src/emit_nasm.c` | modified | 28 new emit cases, `extern malloc` |
| `src/debug.c` | modified | float literal in AST dump/format/free, `TYPE_FLOAT` in type_name |
| `tests/float_basic.htb` + `.expected` | **new** | float arithmetic, comparison, negation |
| `tests/bitwise.htb` + `.expected` | **new** | all 6 bitwise operators |
| `tests/string_ops.htb` + `.expected` | **new** | len, indexing, concatenation |
| `tests/math_builtins.htb` + `.expected` | **new** | sqrt, sin, cos, floor, ceil |
