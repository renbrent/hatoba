# Phase 3: Intermediate Representation

## Overview

Phase 3 replaced the direct AST-to-NASM codegen with a three-stage pipeline: AST lowering to a three-address-code IR, then IR emission to NASM x86_64 assembly. This is the largest architectural change in the compiler's history — the old `codegen.c` (810 lines) was deleted entirely and replaced by three new modules totaling ~1030 lines.

**Pipeline before:**
```
source → lex → parse → semantic → codegen → .asm
```

**Pipeline after:**
```
source → lex → parse → semantic → lower → emit_nasm → .asm
```

All 18 tests pass with identical output. Valgrind-clean.

---

## 3A — IR Data Structures

**Files**: `src/ir.h` (new, 139 lines), `src/ir.c` (new, 221 lines)

### IROp enum (28 opcodes)

The instruction set covers six categories:

| Category | Opcodes |
|----------|---------|
| Constants | `CONST_INT`, `CONST_BOOL`, `CONST_STR`, `COPY` |
| Arithmetic | `ADD`, `SUB`, `MUL`, `DIV`, `MOD`, `NEG` |
| Comparison | `CMP_EQ`, `CMP_NE`, `CMP_LT`, `CMP_GT`, `CMP_LE`, `CMP_GE` |
| Logical | `AND`, `OR`, `NOT` |
| Memory | `ALLOCA`, `LOAD`, `STORE` |
| Functions | `PARAM`, `CALL` |
| Print | `PRINT_INT`, `PRINT_STR`, `PRINT_BOOL` |
| Control flow | `BRANCH`, `JUMP`, `RET` |

### IRInst (flat struct)

Each instruction has a uniform flat layout rather than a tagged union:

```c
typedef struct {
    IROp     op;
    int      dest;      // destination temp (-1 if none)
    int      src1;      // first operand temp (-1 if unused)
    int      src2;      // second operand temp (-1 if unused)
    int64_t  int_val;   // immediate / offset / block index
    char    *str_val;   // string literal / func name (owned copy)
    int      label;     // target block index (JUMP/BRANCH true target)
    TypeKind type;      // type annotation
} IRInst;
```

The `str_val` field is an owned heap copy — `ir_free()` frees it for every instruction. This means no dangling references back to the AST.

### IRBlock, IRFunc, IRProg

Three levels of hierarchy, all using the grow-on-demand pattern:

- **IRBlock**: named label + dynamic instruction array
- **IRFunc**: named function + dynamic block array + `temp_count` (total temps for stack allocation) + `alloca_size` (total ALLOCA bytes)
- **IRProg**: dynamic function array + global string pool (shared across all functions, deduped by `ir_intern_string()`)

### ir.c utilities

- `ir_block_add()` — append instruction to block (grow-on-demand)
- `ir_func_add_block()` — add a new named block to a function; returns block index
- `ir_prog_add_func()` — add a new function; returns pointer to the new IRFunc
- `ir_intern_string()` — dedup string literals in the program-global pool; returns pool index
- `ir_dump()` — human-readable IR printer for `--dump-ir` (prints every function, block, and instruction with temp names)
- `ir_free()` — recursive free of all owned memory (funcs → blocks → instrs → str_val, plus string pool)
- `ir_op_name()` — returns string name of any opcode

---

## 3B — AST-to-IR Lowering

**Files**: `src/lower.h` (new, 11 lines), `src/lower.c` (new, 670 lines)

### LowerCtx

The lowering context tracks per-function state:

```c
typedef struct {
    IRProg  *prog;
    IRFunc  *func;
    int      cur_block;    // index into func->blocks
    int      temp_count;   // monotonic per function

    VarEntry *vars;        // variable name → temp mapping
    int      *scope_marks; // stack of var_count at push_scope
    int      *continue_blocks;
    int      *break_blocks;
} LowerCtx;
```

### Key design pattern

Every expression lowering function returns a temp number (the temp holding the result). Statements don't return anything — they emit instructions into the current block via `emit(ctx, inst)`.

Helper functions:
- `new_temp(ctx)` — allocates and returns the next temp index
- `new_block(ctx, name)` — creates a named block; returns its index
- `switch_to(ctx, block_idx)` — sets the current emission target
- `add_var(ctx, name)` — registers a variable in the current scope, allocates a temp for it
- `find_var(ctx, name)` — scans backward through the var table for block scoping
- `push_scope(ctx)` / `pop_scope(ctx)` — scope marks for block-local variables
- `push_loop(ctx, cont, brk)` / `pop_loop(ctx)` — loop label stacks for break/continue
- `mkinst(op)` — constructs an IRInst with all fields defaulted to -1
- `binop_to_ir(tok)` — maps 13 binary operator token types to IR opcodes

### Lowering rules

**Expressions** (return temp):

| AST node | IR output |
|----------|-----------|
| `NODE_INT_LIT` | `CONST_INT dest=t, int_val=value` |
| `NODE_BOOL_LIT` | `CONST_BOOL dest=t, int_val=0/1` |
| `NODE_STR_LIT` | `CONST_STR dest=t, str_val=literal` (also interns in prog pool, stores pool index in int_val) |
| `NODE_IDENT` | `COPY dest=t, src1=var_temp` |
| `NODE_UNARY_EXPR` | lower operand → t1, `NEG`/`NOT dest=t, src1=t1` |
| `NODE_BINARY_EXPR` | lower left → t1, right → t2, `ADD`/`SUB`/... `dest=t, src1=t1, src2=t2` |
| `NODE_CALL_EXPR` (len) | lower array → tp, `LOAD dest=t, src1=tp, int_val=0` |
| `NODE_CALL_EXPR` (struct ctor) | `ALLOCA`, then `STORE` each field, result = pointer temp |
| `NODE_CALL_EXPR` (normal) | lower args, copy into consecutive temps, `CALL dest=t, str_val=name, src1=arg_base, int_val=argc` |
| `NODE_ARRAY_LIT` | `ALLOCA (count+1)*8`, `STORE` length at offset 0, `STORE` each element at `(i+1)*8` |
| `NODE_INDEX_EXPR` | lower array + index, compute byte offset `(idx+1)*8` via `CONST_INT` + `ADD` + `MUL`, `LOAD` |
| `NODE_FIELD_EXPR` | lower object, `LOAD dest=t, src1=obj, int_val=field_idx*8` |

**Statements** (no return value):

| AST node | IR output |
|----------|-----------|
| `NODE_VAR_DECL` | lower init, `add_var()`, `COPY var_temp = init_temp` |
| `NODE_ASSIGN` | lower value, `find_var()`, `COPY var_temp = val_temp` |
| `NODE_INDEX_ASSIGN` | lower value + array + index, compute byte offset, `STORE` |
| `NODE_FIELD_ASSIGN` | lower value + object, `STORE src1=obj, int_val=field_idx*8` |
| `NODE_IF_STMT` | lower cond, create then/else/end blocks, `BRANCH`, lower blocks with `JUMP` to end |
| `NODE_WHILE_STMT` | create cond/body/end blocks, `JUMP` to cond, `BRANCH` to body/end, `JUMP` back |
| `NODE_FOR_STMT` | push scope, lower start/end, `add_var` for iterator, create cond/body/incr/end blocks, emit loop structure with increment block |
| `NODE_BREAK_STMT` | `JUMP label=break_blocks[top]` |
| `NODE_CONTINUE_STMT` | `JUMP label=continue_blocks[top]` |
| `NODE_RETURN_STMT` | lower value (if any), `RET src1=val_temp` |
| `NODE_PRINT_STMT` | lower value, `PRINT_INT`/`PRINT_STR`/`PRINT_BOOL` based on type |
| `NODE_EXPR_STMT` | lower expression (discard result) |

**Functions**: each `NODE_FUNC_DECL` creates a new IRFunc, emits `IR_PARAM` for each parameter (registering param names in the var table), lowers the body, and appends an implicit `IR_RET` safety net.

**Struct declarations**: skipped (no runtime code).

### IR_LOAD / IR_STORE semantics

Both use a flexible addressing mode: `memory[src1 + src2? + int_val]`

- `src1` = base address temp (always used)
- `src2` = dynamic offset temp (-1 means no dynamic offset)
- `int_val` = static offset addend

This handles three cases without separate opcodes:
- **Array index**: compute byte offset into src2, int_val=0
- **Field access**: src2=-1, int_val=field_idx*8
- **Array length**: src2=-1, int_val=0

### Function call argument passing

Arguments are lowered into arbitrary temps, then copied into consecutive temp slots before the `IR_CALL` instruction. The emitter reads `src1` as the first arg temp and `int_val` as the count, loading temps `src1..src1+count-1` into argument registers.

---

## 3C — IR-to-NASM Emission

**Files**: `src/emit_nasm.h` (new, 9 lines), `src/emit_nasm.c` (new, 359 lines)

### Stack frame layout

```
rbp + 0           : saved rbp
rbp - 8           : temp 0
rbp - 16          : temp 1
...
rbp - N*8         : temp N-1
rbp - N*8 - M     : alloca region (M bytes)
```

Total frame size = `temp_count * 8 + alloca_size`, rounded up to 16-byte alignment.

Each temp `t` lives at `[rbp - (t+1)*8]`. The `load_temp()` and `store_temp()` helpers encapsulate this:

```c
static void load_temp(EmitCtx *e, const char *reg, int t) {
    fprintf(e->out, "    mov %s, [rbp - %d]\n", reg, (t + 1) * 8);
}
```

### ALLOCA implementation

`IR_ALLOCA` allocates bytes in the region below temps. The emitter tracks a running `alloca_offset` per function. Each ALLOCA instruction bumps the offset and emits:

```nasm
lea rax, [rbp - (temp_count*8 + alloca_offset)]
mov [rbp - dest_slot], rax
```

The total alloca size is computed by a pre-scan of all blocks before emitting the prologue, so `sub rsp, frame_size` accounts for both temps and allocas.

### Block labels

Each block emits a label of the form `.funcname_block_N:` (e.g., `.main_block_0:`, `.fib_block_3:`). This namespacing avoids collisions between blocks in different functions.

### Emission by opcode family

**Constants**: `CONST_INT`/`CONST_BOOL` emit `mov qword [rbp-D], imm64`. `CONST_STR` emits `lea rax, [rel _strN]` using the pool index stored in `int_val`.

**Arithmetic**: load src1 into `rax`, operate with src2 from memory (e.g., `add rax, [rbp-S2]`), store result. Division uses `cqo` + `idiv qword [rbp-S2]`.

**Comparisons**: `cmp rax, [rbp-S2]` followed by the appropriate `setCC al` + `movzx rax, al`.

**Memory**: `LOAD` computes address `src1 + src2? + int_val` in `rax`, then `mov rax, [rax]`. `STORE` computes address the same way, loads value from dest temp into `rdx`, then `mov [rax], rdx`.

**Calls**: loads consecutive arg temps into `rdi, rsi, rdx, rcx, r8, r9`, emits `call _fn_name`, stores return value from `rax`.

**Print**: loads value into `rsi`, loads format string address into `rdi`, calls `printf`. `PRINT_BOOL` branches to select between `_bool_true` and `_bool_false` before calling printf.

**Control flow**: `BRANCH` loads condition, compares to 0, `je` to false block, `jmp` to true block. `JUMP` emits unconditional `jmp`. `RET` loads return value (or `xor eax,eax` for void), then `leave; ret`.

### .data section

Emits format strings (`_fmt_int`, `_fmt_str`), boolean literals (`_bool_true`, `_bool_false`), and the string pool (`_str0`, `_str1`, ...) with byte-level escape processing (handles `\n`, `\t`, `\\`, `\"`).

---

## 3D — Integration

**Files modified**: `src/main.c`, `Makefile`
**Files deleted**: `src/codegen.h`, `src/codegen.c`

### main.c pipeline change

The include for `codegen.h` was replaced with `ir.h`, `lower.h`, and `emit_nasm.h`. The pipeline now runs:

```c
IRProg *ir = lower(ast);
emit_nasm(ir, output);
ir_free(ir);
```

### --dump-ir flag

Added `--dump-ir` CLI flag. When set, after lowering, calls `ir_dump(ir)` to print human-readable IR to stdout and exits before emission. Example output for `hello.htb`:

```
func main (params=0, temps=4, alloca=0):
  entry:
    t0 = CONST_STR "Hello, world!"
    t1 = COPY t0
    t2 = COPY t1
    PRINT_STR t2
    t3 = CONST_INT 0
    RET t3
    RET void
```

### Makefile

SRC line changed from:
```
src/codegen.c
```
to:
```
src/ir.c src/lower.c src/emit_nasm.c
```

### Memory ownership

- `lower()` returns a heap-allocated `IRProg*`; caller owns it
- `ir_free()` frees all funcs, blocks, instrs (including `str_val` copies), and string pool
- AST is freed separately via `ast_free()` as before
- `emit_nasm()` reads the IRProg without owning it
- The `LowerCtx` frees its own working arrays (vars, scope_marks, loop stacks) before returning

---

## Design decisions

### Why not SSA?

Three-address code with basic blocks is simpler to implement and already enables the optimizations planned for Phase 4 (constant folding, dead code elimination, linear scan register allocation). SSA would add phi-node insertion and a dominance-frontier algorithm — complexity that doesn't pay off until more advanced optimizations are needed.

### Why a flat IRInst struct?

A tagged union (like the AST's `Node`) would save a few bytes per instruction but adds complexity. With only 28 opcodes and small instruction counts, the flat struct is simpler, easier to debug via `ir_dump()`, and avoids union-related bugs.

### Why separate PRINT opcodes?

`PRINT_INT`, `PRINT_STR`, and `PRINT_BOOL` could be a single `PRINT` with a type tag. However, the emission for each is different enough (bool needs a branch to select the string) that separate opcodes keep the emitter clean. This also matches how the front-end treats `print` — as a built-in, not a real function.

### ALLOCA vs. pre-computed stack layout

The old codegen pre-computed the total number of locals and stack slots before emitting the prologue (`count_locals_block`). The IR approach uses ALLOCA instructions emitted during lowering, with a pre-scan in the emitter to sum up the total. This is more flexible — the lowering pass doesn't need to know the stack layout, and the emitter can handle arbitrary ALLOCA patterns.

---

## Verification

```
$ make clean && make
# no warnings

$ make test
Results: 18 passed, 0 failed

$ valgrind --leak-check=full ./hatoba tests/hello.htb -o /tmp/test.asm
All heap blocks were freed -- no leaks are possible
ERROR SUMMARY: 0 errors from 0 contexts

$ valgrind --leak-check=full ./hatoba tests/functions.htb -o /tmp/test.asm
All heap blocks were freed -- no leaks are possible
ERROR SUMMARY: 0 errors from 0 contexts

$ valgrind --leak-check=full ./hatoba tests/arrays.htb -o /tmp/test.asm
All heap blocks were freed -- no leaks are possible
ERROR SUMMARY: 0 errors from 0 contexts

$ valgrind --leak-check=full ./hatoba tests/structs.htb -o /tmp/test.asm
All heap blocks were freed -- no leaks are possible
ERROR SUMMARY: 0 errors from 0 contexts

$ valgrind --leak-check=full ./hatoba tests/block_scope.htb -o /tmp/test.asm
All heap blocks were freed -- no leaks are possible
ERROR SUMMARY: 0 errors from 0 contexts
```

All 18 tests produce identical output to the old codegen. Zero leaks, zero errors across all test categories (strings, arrays, structs, control flow, scoping, functions).

---

## Files summary

| File | Action | Lines |
|------|--------|-------|
| `src/ir.h` | **new** | 139 |
| `src/ir.c` | **new** | 221 |
| `src/lower.h` | **new** | 11 |
| `src/lower.c` | **new** | 670 |
| `src/emit_nasm.h` | **new** | 9 |
| `src/emit_nasm.c` | **new** | 359 |
| `src/codegen.h` | **deleted** | — |
| `src/codegen.c` | **deleted** | — |
| `src/main.c` | modified | 131 |
| `Makefile` | modified | 20 |
