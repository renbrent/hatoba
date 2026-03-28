# Phase 2: Robustness Overhaul

Commit: `210a41d`

Phase 2 addressed five areas across the entire compiler pipeline: test infrastructure, error recovery, dynamic allocation, block scoping, and memory management. Every change was validated against a new 18-test suite and confirmed valgrind-clean.

---

## 2A — Test Harness

**Files**: `src/debug.h`, `src/debug.c` (new), `Makefile`, `tests/run_tests.sh` (new), 18 `.htb`/`.expected` pairs (new)

### AST dumper

Added `ast_dump(Node *n, int indent)` — a recursive pretty-printer that covers all 25 node kinds. Uses an `op_str()` helper to convert binary/unary operator token types to readable names. Exposed via a `--dump-ast` CLI flag in `main.c`; when set, the compiler lexes and parses, dumps the AST to stdout, and exits before the semantic pass.

### Test runner

`tests/run_tests.sh` iterates over `tests/*.htb` files, and for each one:

1. Compiles `.htb` → `.asm` via `./hatoba`
2. Assembles with `nasm -f elf64`
3. Links with `gcc -no-pie`
4. Runs the binary and captures stdout
5. Diffs against the corresponding `.expected` file

`make test` triggers the runner. Exit code 1 on any failure.

### Test coverage

18 tests covering: hello world, arithmetic, boolean logic, comparisons, if/else, elif chains, while loops, for/range, break/continue, functions, void functions, nested loops, arrays, array parameters, structs, struct functions, string printing, and block scoping.

### Issue encountered

`for_range.htb` and `break_continue.htb` initially failed with "redeclaration of 'i'" when two consecutive for loops used the same iterator variable. The flat two-level scope model (global + one local) treated both declarations as living in the same scope. Worked around by using different variable names (`i` and `j`). This was the direct motivation for Phase 2D.

---

## 2B — Error Recovery

**Files**: `src/util.h`, `src/util.c`, `src/lexer.h`, `src/lexer.c`, `src/parser.h`, `src/parser.c`, `src/semantic.h`, `src/semantic.c`, `src/main.c`

### ErrorList API

Added to `src/util.h/.c`:

```c
typedef struct { int line; char *message; } Error;
typedef struct { Error *items; int count; int capacity; } ErrorList;

void error_list_init(ErrorList *el);
void error_add(ErrorList *el, int line, const char *fmt, ...);
void error_list_print(const ErrorList *el, FILE *out);
void error_list_free(ErrorList *el);
```

`error_add` formats with `vsnprintf` and grows the array on demand. All three compiler phases (`lex`, `parse`, `semantic_check`) now accept an `ErrorList *errors` parameter.

### Lexer changes

Replaced 3 `error()` calls (unterminated string, unexpected character, bad indent) with `error_add()`. The lexer continues tokenizing after errors, producing as many tokens as possible.

### Parser changes

- `eat()` now calls `error_add()` and sets `had_error = 1` instead of aborting. On mismatch it returns the current token without advancing, so the parser can attempt to continue.
- Added `synchronize()`: skips tokens until `TOK_NEWLINE` or `TOK_DEDENT`, discarding the malformed statement.
- `parse_block()` resets `had_error` per statement and calls `synchronize()` when a statement parse fails.
- `parse_primary()` returns a dummy `NODE_INT_LIT` (value 0) on error instead of NULL, preventing null-pointer propagation through expression parsing.

### Semantic changes

All 52 `error()` calls replaced with `error_add(ctx->errors, ...)`. After each error, the checker assigns a plausible default type to the node (TYPE_INT for most expressions, TYPE_BOOL for comparisons/logical ops) so that type checking can continue without cascading false errors.

### Pipeline gating

`main.c` checks `errors.count > 0` after each phase. If any errors accumulated, it prints them all to stderr and exits before the next phase runs. This means lexer errors don't cascade into parser crashes, and parser errors don't cascade into semantic crashes.

### Verification

Created a test file with 3 deliberate semantic errors (two type mismatches and one undeclared variable). All 3 were reported in a single compiler invocation.

---

## 2C — Remove Hard-Coded Limits

**Files**: `src/semantic.c`, `src/codegen.c`, `src/lexer.c`, `src/ast.h`, `src/main.c`

Removed every fixed-size array and `MAX_*` define from the compiler. All now use the grow-on-demand pattern:

```c
if (count >= cap) {
    cap = cap ? cap * 2 : 32;
    arr = realloc(arr, cap * sizeof(*arr));
}
```

| Component | Before | After |
|-----------|--------|-------|
| `semantic.c` Symbol.name | `char name[128]` | `char *name` via `str_dup()` |
| `semantic.c` Scope.entries | `Symbol entries[MAX_SYMBOLS]` | `Symbol *entries; int capacity;` |
| `semantic.c` struct_defs | `StructDef *struct_defs[MAX_STRUCTS]` | `StructDef **struct_defs; int struct_cap;` |
| `codegen.c` locals | `Local locals[MAX_LOCALS]` | `Local *locals; int local_cap;` |
| `codegen.c` strings | `char *strings[MAX_STRINGS]` | `char **strings; int string_cap;` |
| `codegen.c` loop stacks | `int continue_labels[MAX_LOOP_DEPTH]` | `int *continue_labels; int loop_cap;` |
| `lexer.c` indent_stack | `int indent_stack[256]` | `int *indent_stack; int indent_cap;` |
| `ast.h` type_name buf | `char buf[64]` | `char buf[256]` |
| `main.c` out_buf | `char out_buf[512]` | `char *out_buf = malloc(len + 5)` |

Defines removed: `MAX_SYMBOLS`, `MAX_STRUCTS`, `MAX_LOCALS`, `MAX_STRINGS`, `MAX_LOOP_DEPTH`.

---

## 2D — Proper Block Scoping

**Files**: `src/semantic.c`, `src/codegen.c`, `tests/block_scope.htb` (new), `tests/block_scope.expected` (new)

### Scope stack

Replaced the two-level scope model (`Scope global; Scope local;`) with a dynamically growing scope stack:

```c
typedef struct {
    Scope  *scopes;
    int     depth;      // top = scopes[depth-1]
    int     scope_cap;
    ...
} SemCtx;
```

Three helpers manage the stack:

- `push_scope(ctx)` — grows array if needed, zero-inits new scope
- `pop_scope(ctx)` — frees all symbol names and the entries array
- `current_scope(ctx)` — returns `&scopes[depth-1]`

`ctx_find()` now walks the stack from top to bottom, implementing proper lexical scoping:

```c
static Symbol *ctx_find(SemCtx *ctx, const char *name) {
    for (int i = ctx->depth - 1; i >= 0; i--) {
        Symbol *s = scope_find(&ctx->scopes[i], name);
        if (s) return s;
    }
    return NULL;
}
```

### Scope boundaries

- `check_block()` pushes a scope before processing statements and pops it after. This means if/else bodies, while bodies, and for bodies each get their own scope.
- `NODE_FOR_STMT` pushes an additional scope for the loop variable around the body, so the iterator is scoped to the loop.
- Function bodies: a param scope is pushed, params added, `check_block()` pushes its own body scope inside it, then the param scope is popped after the body.
- Global functions and struct definitions are registered in `scopes[0]` (global scope).
- `NODE_VAR_DECL` always adds to `current_scope()` instead of choosing between global/local.

### Codegen fix

The codegen's `find_local()` was scanning from index 0 (returning the **first** match). With block scoping, the same variable name can occupy multiple stack slots across different scopes. Changed to scan backward so the most recently declared variable wins:

```c
static int find_local(GenCtx *g, const char *name) {
    for (int i = g->local_count - 1; i >= 0; i--)
        if (g->locals[i].name && strcmp(g->locals[i].name, name) == 0)
            return g->locals[i].offset;
    return -1;
}
```

### Bug caught by this change

Before the fix, two consecutive `for i in range(...)` loops sharing the variable name `i` would compile, but the second loop's body read from the *first* `i`'s stack slot (stale at its final value). The symptom: `sum = sum + i` in the second loop added the wrong value. After the forward→backward scan fix, each loop correctly references its own `i`.

### Test

`tests/block_scope.htb` validates:
- Two consecutive for loops reusing `i` (sum = 13)
- Variable declared inside an if block doesn't leak to outer scope
- Nested for loops with the same variable name at different levels (total = 6)

---

## 2E — Memory Cleanup

**Files**: `src/debug.h`, `src/debug.c`, `src/codegen.c`, `src/semantic.c`, `src/parser.c`, `src/ast.h`, `src/main.c`

### Free functions

Added to `src/debug.h/.c`:

- **`type_free(HtbType *t)`** — recursively frees the heap-allocated `elem` chain for array types.
- **`ast_free(Node *n)`** — recursive switch over all 25 node kinds. Frees owned strings, child nodes, and param/field arrays. Careful not to double-free types: `n->type` is typically a shallow copy set by the semantic pass, so only parser-owned type fields (`decl_type`, `return_type`, param types) are freed explicitly. `NODE_ARRAY_LIT` is the exception — the semantic pass allocates its `n->type` via `make_array_type()`, so it gets an explicit `type_free`.
- **`token_array_free(TokenArray *ta)`** — frees each token's `value` string and the token array itself.

### Codegen cleanup

Added at end of `codegen()`: frees all string literals, local names, local array, and loop label arrays.

### Semantic cleanup

- `pop_scope()` frees all symbol names and the entries array for each scope when it's popped.
- The struct pointer array (`ctx.struct_defs`) is freed at the end of `semantic_check()`. The StructDef entries themselves are not freed here — they're embedded in AST nodes (see below).

### StructDef ownership fix

The semantic pass previously `malloc`'d a separate `StructDef` wrapper for each struct declaration, copying pointers from the AST node. This wrapper was referenced by `HtbType.sdef` throughout the AST and needed to outlive both the semantic pass and codegen. Freeing it in `semantic_check()` caused use-after-free in codegen.

Fix: changed `NODE_STRUCT_DECL` in `ast.h` to embed a `StructDef` directly:

```c
// Before
struct { char *name; Param *fields; int field_count; } struct_decl;

// After
struct { StructDef def; } struct_decl;
```

The semantic pass now registers `&d->struct_decl.def` (a pointer into the AST node) instead of allocating a wrapper. The StructDef lives as long as the AST does. Zero separate allocations, zero leaks.

### Parser leak fixes

`parse_assign_or_expr()` creates a temporary `NODE_INDEX_EXPR` or `NODE_FIELD_EXPR` when parsing the LHS of `arr[i] = val` or `obj.field = val`. It then moves the children into a new `NODE_INDEX_ASSIGN` / `NODE_FIELD_ASSIGN` node. The temporary shell node was not freed. Added `free(expr)` after moving children.

`resolve_type()` in `semantic.c` replaces parser-created stub StructDefs with the real registered ones. The stub (a `calloc`'d StructDef with a `str_dup`'d name) was leaked. Added `free(t->sdef->name); free(t->sdef);` before the replacement.

### main.c cleanup

Every exit path (lex error, parse error, dump-ast, semantic error, normal success) now calls `ast_free`, `token_array_free`, `error_list_free`, `free(out_buf)`, and `free(source)` as appropriate.

### Validation

```
$ valgrind --leak-check=full ./hatoba tests/<every_test>.htb
...
All heap blocks were freed -- no leaks are possible
ERROR SUMMARY: 0 errors from 0 contexts
```

All 18 tests: 0 bytes leaked, 0 errors. No invalid reads, no invalid writes, no use-after-free.
