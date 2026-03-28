# Phase 1C: Array Codegen Bugs

Two bugs encountered during Phase 1C (Arrays) implementation in `src/codegen.c`.

---

## Bug 1: NULL dereference in `find_local` with anonymous stack slots

**Phase**: 1C — Arrays
**File**: `src/codegen.c:69` (`find_local`)
**Discovered via**: Compiler segfault when compiling any program with two or more array declarations.

### Symptom

```
$ ./hatoba test.htb -o test.asm
Segmentation fault (core dumped)
```

Programs with a single array compiled fine. Two or more arrays (even of the same type) crashed the compiler itself during codegen.

### Minimal reproduction

```hatoba
fn main() -> int:
    let a: int[] = [1, 2, 3]
    let b: int[] = [4, 5, 6]
    return 0
```

### Root cause

The new `reserve_slots()` function bumps `local_count` to reserve anonymous stack slots for array inline data but does not populate the `name` field of those entries (they remain NULL). When `find_local()` later iterates all entries up to `local_count`, it calls `strcmp(NULL, name)` on the anonymous entries — undefined behavior, resulting in a crash.

After processing `let a: int[] = [1, 2, 3]`:

```
locals[0] = { name="a",  offset=8  }   // add_local("a")
locals[1] = { name=NULL, offset=0  }   // reserve_slots(4) — anonymous
locals[2] = { name=NULL, offset=0  }
locals[3] = { name=NULL, offset=0  }
locals[4] = { name=NULL, offset=0  }
local_count = 5
```

When processing the second declaration, `find_local("b")` iterates i=0..4 and hits `strcmp(NULL, "b")` at i=1.

### Fix

Two changes:

1. Added a NULL guard in `find_local()`:
   ```c
   if (g->locals[i].name && strcmp(g->locals[i].name, name) == 0)
   ```

2. Added `memset(g->locals, 0, sizeof(g->locals))` in `gen_func()` when resetting per-function state, preventing stale `name` pointers from a previous function's locals leaking into anonymous slots of the next function.

---

## Bug 2: Stack-direction addressing mismatch in array literal codegen

**Phase**: 1C — Arrays
**File**: `src/codegen.c:299` (`NODE_ARRAY_LIT` in `gen_expr`)
**Discovered via**: Generated programs segfaulted or returned garbage when accessing array elements at runtime.

### Symptom

The compiler produced assembly without errors, but the resulting binary crashed or read wrong values. `arr[0]` would read the variable's own pointer slot instead of the first element.

### Root cause

The initial codegen stored array data at increasing rbp offsets:

```
[rbp - base_off]        = length
[rbp - (base_off + 8)]  = elem[0]
[rbp - (base_off + 16)] = elem[1]
```

The pointer was set to `rbp - base_off`, and indexing used `[ptr + 8 + idx*8]`.

The problem: on x86_64, `[rbp - N]` has address `rbp - N`. As offset N increases, the address **decreases**. So elements stored at higher offsets live at **lower** addresses than the length slot. But `[ptr + 8]` adds to the address, moving **upward** — toward rbp, away from the elements.

Concretely with `base_off = 16`:

```
Address      Offset    Contains
rbp - 8      8         nums (pointer variable)
rbp - 16     16        length = 5        <-- ptr
rbp - 24     24        elem[0] = 10
```

`ptr + 8` = `(rbp - 16) + 8` = `rbp - 8` — the pointer variable itself, not element 0.

### Fix

Reverse the storage order. Place the length at the **highest** offset (lowest address), with elements at decreasing offsets (ascending addresses):

```
Address      Offset    Contains
rbp - 8      8         elem[2]           (highest address)
rbp - 16     16        elem[1]
rbp - 24     24        elem[0]
rbp - 32     32        length = 3        <-- ptr (lowest address)
```

Now `ptr + 8` = `(rbp - 32) + 8` = `rbp - 24` = elem[0].

The codegen computes `end_off = base_off + count * 8` and stores:
- Length at `[rbp - end_off]` (the pointer target)
- Element `i` at `[rbp - (end_off - (i+1)*8)]`

### Lesson

When mapping a logical layout (array growing upward in address space) onto the stack (growing downward via rbp offsets), the storage order must be inverted. `ptr + offset` and `rbp - offset` move in opposite directions — storing in naive offset order produces a mirror image of the intended memory layout.
