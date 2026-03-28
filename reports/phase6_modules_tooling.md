# Phase 6: Modules, Standard Library & Tooling

## Overview

Phase 6 adds multi-file compilation via `import`, a standard library written in Hatoba, an `exit()` builtin, and compiler tooling (`--check`, `--fmt`). The module system supports qualified access — `math.abs()` instead of flat namespace merging.

**Pipeline:**
```
source → lex → parse → [process imports] → semantic → lower → [opt] → emit → binary
```

Four sub-phases (6A–6D), three new source files totaling ~550 lines of C, plus a standard library and two new test cases. All 40 tests pass (20 tests x 2 opt levels). Valgrind-clean.

---

## 6A — Module System

**Files**: `src/module.h` (24 lines), `src/module.c` (264 lines)

### Syntax

```hatoba
import math

fn main() -> int:
    print(math.abs(0 - 5))
    print(math.pow(2, 8))
    return 0
```

`import <name>` loads `lib/<name>.htb`, parses it, and merges its function and struct declarations into the importing program. Imported names are automatically qualified with the module name — `abs` becomes `math.abs` in the symbol table.

### Module resolution

Two-tier search for `lib/<name>.htb`:

1. Relative to the source file directory
2. Relative to the compiler binary directory

```c
char *module_resolve(const char *module_name,
                     const char *source_path,
                     const char *argv0);
```

### Circular import prevention

A dynamic array of `realpath()`-resolved paths tracks every loaded module. Before loading, the resolver checks if the path is already in the set:

```c
static int loaded_check_and_add(const char *path) {
    char resolved[PATH_MAX];
    if (!realpath(path, resolved)) return 0;
    for (int i = 0; i < loaded_count; i++)
        if (strcmp(loaded_paths[i], resolved) == 0)
            return 1;  /* already loaded */
    /* ... record and return 0 ... */
}
```

### Import processing

After parsing the root source file, `process_imports()` walks the program's declarations:

1. For each `NODE_IMPORT`, resolve the module path
2. Load and parse the module file
3. Recursively process any imports within the loaded module (transitive imports)
4. Extract `NODE_FUNC_DECL` and `NODE_STRUCT_DECL` nodes
5. Prefix each declaration's name with `"module."` (e.g., `abs` becomes `math.abs`)
6. Prepend them to the root program's declarations array
7. Remove the `NODE_IMPORT` node

After processing, the semantic checker sees one flat program with all imported declarations already merged and qualified.

### Qualified call parsing

In `parse_postfix()`, after eating `DOT` + `IDENT`, the parser checks if the base is a plain `NODE_IDENT` and the next token is `TOK_LPAREN`. If so, it builds a qualified name and creates a `NODE_CALL_EXPR`:

```c
if (base->kind == NODE_IDENT && at(p, TOK_LPAREN)) {
    char *qname = malloc(strlen(base->ident.name) + 1 +
                         strlen(field) + 1);
    sprintf(qname, "%s.%s", base->ident.name, field);
    /* ... parse args, create NODE_CALL_EXPR ... */
} else {
    /* struct field access (existing behavior) */
}
```

This correctly distinguishes `math.abs(x)` (qualified call) from `point.x` (struct field access).

### NASM label sanitization

NASM treats `.` at the start of a label as local-label syntax, and dots mid-label can be misinterpreted. A helper replaces dots with underscores for emitted labels:

```c
static char *sanitize_label(const char *name) {
    char *buf = str_dup(name);
    for (char *p = buf; *p; p++)
        if (*p == '.') *p = '_';
    return buf;
}
```

Applied at both function definition labels (`_fn_math_abs:`) and call sites (`call _fn_math_abs`). The ELF emitter uses `strcmp` matching on raw strings and doesn't produce text labels, so no sanitization is needed there.

---

## 6B — Standard Library

**Files**: `lib/math.htb` (21 lines)

Four utility functions written in pure Hatoba:

```hatoba
fn abs(x: int) -> int:
    if x < 0:
        return 0 - x
    return x

fn min(a: int, b: int) -> int:
    if a < b:
        return a
    return b

fn max(a: int, b: int) -> int:
    if a > b:
        return a
    return b

fn pow(base: int, exp: int) -> int:
    let result: int = 1
    for i in range(0, exp):
        result = result * base
    return result
```

Functions use short names (`abs`, `min`) because the module system handles qualification. When imported via `import math`, they appear as `math.abs`, `math.min`, etc.

---

## 6C — `exit()` Builtin

`exit(code)` terminates the program with the given exit code. It follows the same pattern as `len()` — name-dispatched in semantic check and lowering, with a dedicated IR opcode.

### Semantic validation

```c
if (strcmp(n->call.name, "exit") == 0) {
    if (n->call.arg_count != 1)
        error_add(ctx->errors, n->line,
                  "exit() takes exactly 1 argument, got %d", n->call.arg_count);
    check_expr(ctx, n->call.args[0]);
    if (n->call.args[0]->type.kind != TYPE_INT)
        error_add(ctx->errors, n->line,
                  "exit() requires int argument, got %s",
                  type_name(n->call.args[0]->type));
    n->type = make_type(TYPE_VOID);
    break;
}
```

### IR opcode

```c
IR_EXIT  /* sys_exit(src1) */
```

Added to `IROp` enum in `ir.h`. Treated as both a terminator and a side-effecting instruction in the optimizer — DCE never removes it, and after-terminator removal truncates any code following it.

### Lowering

```c
if (strcmp(n->call.name, "exit") == 0) {
    int t = lower_expr(ctx, n->call.args[0]);
    IRInst inst = mkinst(IR_EXIT);
    inst.src1 = t;
    emit(ctx, inst);
    return new_temp(ctx);  /* dummy — exit never returns */
}
```

### Emission

**ELF (machine code):**
```c
case IR_EXIT:
    load_temp(e, X86_RDI, inst->src1);
    x86_mov_reg_imm64(c, X86_RAX, 60);  /* sys_exit */
    x86_syscall(c);
    break;
```

**NASM (assembly text):**
```c
case IR_EXIT:
    load_temp(e, "rdi", inst->src1);
    em(e, "    mov rax, 60");
    em(e, "    syscall");
    break;
```

---

## 6D — Compiler Tooling

### `--check` flag

Type-checks the source file without compiling. Prints `"OK"` to stdout and exits 0 on success, or prints errors to stderr and exits 1 on failure. Skips lowering, optimization, and emission entirely.

```c
if (check_only) {
    printf("OK\n");
    /* cleanup and return 0 */
}
```

### `--fmt` flag

Pretty-prints the AST back to valid Hatoba source on stdout. Runs after import processing but before semantic check, so imported declarations are visible. Useful for normalizing code style.

**Implementation**: `ast_format(Node *n, int indent, FILE *out)` in `src/debug.c` (~250 lines). Recursive function with two helpers:

- `fmt_indent(level, out)` — 4 spaces per indentation level
- `fmt_expr(n, out)` — formats all expression node types
- `ast_format(n, level, out)` — formats statements and declarations

Handles all node types including the elif chain (walks the if/else tree to emit `elif` instead of nested `else: if`).

### Updated CLI

```
hatoba <source.htb> [-o output] [--emit-asm] [--dump-ast] [--dump-ir] [--check] [--fmt] [-O0] [-O1]
```

---

## Lexer & AST changes

### New token

`TOK_IMPORT` added to keyword table in `src/lexer.c`.

### New AST node

```c
NODE_IMPORT   /* import <module_name> */

struct { char *module_name; } import_stmt;
```

Parsed at the top level before struct and function declarations. Consumed by `process_imports()` — never reaches the semantic checker.

---

## Design decisions

### Why qualified access (`math.abs`) instead of flat merge (`math_abs`)?

Qualified names are the standard approach in production languages. They make the import relationship explicit at every call site — when reading `math.abs(x)`, you know immediately where `abs` comes from. Flat merge with naming conventions (`math_abs`) requires the module author to manually prefix every function name, which is error-prone and produces less readable library code.

### Why is `exit()` a builtin instead of a library function?

`exit()` maps directly to syscall 60 — it can't be written in Hatoba because there's no way to invoke syscalls from user code. It follows the same dispatch pattern as `len()`: validated by name in the semantic checker, lowered to a dedicated IR opcode, and emitted as a direct syscall.

### Why process imports before semantic check?

The semantic checker needs to see all function and struct declarations in one flat program. By resolving imports and merging declarations before type-checking, the rest of the pipeline (semantic, lowering, emission) requires zero changes to support modules.

### Why sanitize dots in NASM labels?

NASM interprets labels starting with `.` as local labels scoped to the preceding non-local label. A label like `_fn_math.abs` would be parsed as non-local `_fn_math` followed by local `.abs`, which breaks cross-function calls. Replacing dots with underscores (`_fn_math_abs`) avoids this entirely without affecting the ELF emitter, which matches function names by `strcmp` and doesn't produce text labels.

---

## Verification

```
$ make clean && make
# zero warnings

$ make test
Results: 40 passed, 0 failed

$ ./hatoba tests/import_math.htb -o /tmp/test && /tmp/test
5
3
3
10
256

$ ./hatoba tests/exit_builtin.htb -o /tmp/test && /tmp/test; echo $?
1
2
42

$ ./hatoba --check tests/hello.htb
OK

$ ./hatoba --fmt tests/import_math.htb
fn math.abs(x: int) -> int:
    if x < 0:
        return 0 - x
    return x
...
fn main() -> int:
    print(math.abs(0 - 5))
    ...

$ ./hatoba --emit-asm tests/import_math.htb -o /tmp/test.asm && grep _fn_math /tmp/test.asm
_fn_math_abs:
_fn_math_min:
_fn_math_max:
_fn_math_pow:
    call _fn_math_abs
    ...
```

---

## Files summary

| File | Action | Lines |
|------|--------|-------|
| `src/module.h` | **new** | 24 |
| `src/module.c` | **new** | 264 |
| `lib/math.htb` | **new** | 21 |
| `tests/import_math.htb` + `.expected` | **new** | 15 |
| `tests/exit_builtin.htb` + `.expected` | **new** | 10 |
| `src/ast.h` | modified | +2 (NODE_IMPORT, import_stmt) |
| `src/lexer.h` / `src/lexer.c` | modified | +3 (TOK_IMPORT) |
| `src/parser.c` | modified | +41 (import parsing, qualified calls) |
| `src/semantic.c` | modified | +14 (exit() validation) |
| `src/lower.c` | modified | +7 (exit() lowering) |
| `src/ir.h` / `src/ir.c` | modified | +5 (IR_EXIT opcode) |
| `src/emit_elf.c` | modified | +5 (IR_EXIT emission) |
| `src/emit_nasm.c` | modified | +26 (IR_EXIT, sanitize_label) |
| `src/opt.c` | modified | +2 (IR_EXIT in terminator/side-effect lists) |
| `src/debug.c` / `src/debug.h` | modified | +250 (ast_format) |
| `src/main.c` | modified | +35 (--check, --fmt, import pipeline) |
| `Makefile` | modified | +1 (module.c in SRC) |
