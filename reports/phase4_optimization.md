# Phase 4: Optimization

## Overview

Phase 4 added two classical compiler optimization passes that operate on the IR between lowering and NASM emission. A new `-O1` flag enables them; the default (`-O0`) leaves the IR untouched.

**Pipeline:**
```
source → lex → parse → semantic → lower → [opt] → emit_nasm → .asm
```

The optimizations are entirely local (per basic block), requiring no dataflow analysis and adding ~320 lines in a single new module. All 36 tests pass (18 tests × 2 opt levels). Valgrind-clean.

---

## 4A — Constant Folding + Copy Propagation

**Files**: `src/opt.h` (new, 12 lines), `src/opt.c` (new, 320 lines)

### Algorithm

A single forward pass per basic block, maintaining two per-temp tables:

```c
ConstInfo *consts;   // temp → { value, known }
int       *copy_of;  // temp → canonical temp (-1 = self)
```

For each instruction in the block:

1. **Source rewriting**: replace `src1`/`src2` with their canonical temp from `copy_of[]` (chases the copy chain to the original). Skips `IR_CALL`'s `src1` because it names the first of N consecutive arg temps — rewriting it would break the consecutive layout.

2. **Binary constant folding**: if both operands are known constants, compute the result at compile time. Covers all 13 binary opcodes: `ADD`, `SUB`, `MUL`, `DIV`, `MOD`, `CMP_EQ`–`CMP_GE`, `AND`, `OR`. Division/modulo by zero is left unfolded.

3. **Unary constant folding**: `NEG` and `NOT` on a known constant are folded similarly.

4. **Copy propagation**: for `IR_COPY`, maps `dest → canonical(src1)`. If the source is a known constant, the COPY is replaced with `IR_CONST_INT` directly — placing the constant value in the arg slot instead.

5. **Branch simplification**: if `IR_BRANCH` has a known-constant condition, it's converted to `IR_JUMP` targeting the appropriate block. This creates unreachable blocks for DCE to clean up.

6. **Invalidation**: when a temp is redefined by a non-constant instruction (e.g., `LOAD`, `CALL`), its entries in both tables are cleared.

### Scope

Each block is analyzed independently — no cross-block state. This is safe because loop variables and branch-phi values are defined in different blocks and won't be incorrectly propagated.

### Key helper functions

- `canonical(copy_of, t)` — chases the copy chain: while `copy_of[t]` is set, follow it
- `is_binary_foldable(op)` — checks if op is a foldable binary opcode
- `try_fold_binary(op, a, b, &result)` — computes the binary operation, returns 0 on div-by-zero
- `is_comparison(op)` — distinguishes comparisons (result is `IR_CONST_BOOL`) from arithmetic (`IR_CONST_INT`)

---

## 4B — Dead Code Elimination

Three sub-passes that remove instructions with no observable effect.

### Sub-pass 1: After-terminator removal

Walks each block forward. The first terminator instruction (`IR_RET`, `IR_JUMP`, or `IR_BRANCH`) ends the block — all subsequent instructions are dead and truncated. This handles:
- The `RET void` safety net at the end of every function
- Dead `JUMP` instructions after a `RET` in if-then blocks

### Sub-pass 2: Unused-temp removal

Builds a global "used" set across all blocks — any temp that appears as `src1` or `src2` of any instruction is marked used. Special cases:
- `IR_CALL` marks temps `src1..src1+argc-1` as used (consecutive arg slots)
- `IR_STORE` marks `dest` as used (it's the value being stored, not a true destination)

Then removes any instruction whose `dest` is unused and that has no side effects. Side-effecting instructions are never removed: `STORE`, `CALL`, `PRINT_*`, `BRANCH`, `JUMP`, `RET`, `PARAM`.

### Sub-pass 3: Unreachable block removal

DFS from block 0, following `JUMP` and `BRANCH` targets. Unreachable blocks have their instructions freed and count set to zero (blocks are not removed from the array to preserve index numbering in other blocks' jump targets).

---

## 4C — Integration

**Files modified**: `src/main.c`, `Makefile`, `tests/run_tests.sh`

### CLI flags

```
-O0    No optimization (default)
-O1    Constant folding + copy propagation + dead code elimination
```

### Pipeline

After `lower()`, before `emit_nasm()`:

```c
if (opt_level >= 1) {
    for (int i = 0; i < ir->func_count; i++) {
        opt_fold_propagate(&ir->funcs[i]);
        opt_dce(&ir->funcs[i]);
    }
}
```

`--dump-ir` shows the IR after optimization when `-O1` is active.

### Test runner

Updated to run every test at both `-O0` and `-O1`, producing 36 test results (18 × 2). This validates that optimizations are semantics-preserving.

---

## Optimization examples

### hello.htb — copy chain elimination

**Before (`-O0`):**
```
t0 = CONST_STR "Hello, world!"
t1 = COPY t0
t2 = COPY t1
PRINT_STR t2
t3 = CONST_INT 0
RET t3
RET void
```

**After (`-O1`):**
```
t0 = CONST_STR "Hello, world!"
PRINT_STR t0
t3 = CONST_INT 0
RET t3
```

Copy propagation rewrites `PRINT_STR t2` → `PRINT_STR t0`. DCE removes dead copies t1 and t2, and the trailing `RET void`.

### arithmetic.htb — constant folding

**Before (`-O0`):**
```
t0 = CONST_INT 3
t1 = CONST_INT 4
t2 = ADD t0, t1
PRINT_INT t2
t15 = CONST_INT 2
t16 = CONST_INT 3
t17 = CONST_INT 4
t18 = MUL t16, t17
t19 = ADD t15, t18
PRINT_INT t19
```

**After (`-O1`):**
```
t2 = CONST_INT 7
PRINT_INT t2
t19 = CONST_INT 14
PRINT_INT t19
```

All arithmetic is computed at compile time. `3 + 4 = 7`, `2 + 3*4 = 14`. Source constant temps are removed by DCE.

### arrays.htb — index computation folding

**Before (`-O0`):**
```
t11 = CONST_INT 0
t12 = CONST_INT 1
t13 = ADD t11, t12
t14 = CONST_INT 8
t15 = MUL t13, t14
t16 = LOAD t10 + t15
```

**After (`-O1`):**
```
t15 = CONST_INT 8
t16 = LOAD t0 + t15
```

The array index computation `(0+1)*8` is folded to a single constant. The copy chain `t7 = COPY t0; t8 = COPY t7; ... t10 = COPY t8` is propagated, so the LOAD uses `t0` directly.

### functions.htb — function call cleanup

**Before (`-O0`):**
```
func add:
  t0 = PARAM #0
  t1 = PARAM #1
  t2 = COPY t0
  t3 = COPY t1
  t4 = ADD t2, t3
  RET t4
  RET void
```

**After (`-O1`):**
```
func add:
  t0 = PARAM #0
  t1 = PARAM #1
  t4 = ADD t0, t1
  RET t4
```

Copy propagation replaces `ADD t2, t3` with `ADD t0, t1`. DCE removes the dead copies and trailing void return.

---

## Design decisions

### Why local-only analysis?

Cross-block (global) constant propagation and copy propagation require dominator analysis and phi functions — complexity that doesn't pay off at this stage. Local analysis handles the vast majority of redundancy in the generated IR because the lowering pass creates most of its copies within basic blocks (variable reads, argument setup, expression temps).

### Why not a fixed-point iteration?

A single forward pass suffices because the lowering pass generates IR in definition-before-use order within each block. There are no circular dependencies within a basic block, so one pass catches everything.

### Why combined fold+propagate?

Constant folding and copy propagation interact tightly: a copy of a constant should become a constant (enabling further folding), and a folded constant makes its source temps dead (for DCE). Running them in a single pass captures these interactions naturally.

### CALL src1 exception

The `IR_CALL` instruction encodes arguments as consecutive temps starting at `src1`. Copy propagation cannot rewrite `src1` because the replacement temp might not be adjacent to the other arg temps. Instead, copy-of-constant COPYs in the arg slots are replaced with the constant values directly — preserving the consecutive layout while still eliminating redundant source temps.

---

## Verification

```
$ make clean && make
# no warnings

$ make test
Results: 36 passed, 0 failed

$ valgrind --leak-check=full ./hatoba -O1 tests/functions.htb -o /tmp/test.asm
All heap blocks were freed -- no leaks are possible
ERROR SUMMARY: 0 errors from 0 contexts

$ valgrind --leak-check=full ./hatoba -O1 tests/arrays.htb -o /tmp/test.asm
All heap blocks were freed -- no leaks are possible
ERROR SUMMARY: 0 errors from 0 contexts

$ valgrind --leak-check=full ./hatoba -O1 tests/structs.htb -o /tmp/test.asm
All heap blocks were freed -- no leaks are possible
ERROR SUMMARY: 0 errors from 0 contexts

$ valgrind --leak-check=full ./hatoba -O1 tests/block_scope.htb -o /tmp/test.asm
All heap blocks were freed -- no leaks are possible
ERROR SUMMARY: 0 errors from 0 contexts
```

All 36 tests produce identical output at both optimization levels. Zero leaks, zero errors.

---

## Files summary

| File | Action | Lines |
|------|--------|-------|
| `src/opt.h` | **new** | 12 |
| `src/opt.c` | **new** | 320 |
| `src/main.c` | modified | 140 |
| `Makefile` | modified | 20 |
| `tests/run_tests.sh` | modified | 95 |
