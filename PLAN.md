# Hatoba Compiler — Design & Implementation Plan

## Language Overview

**Hatoba** is a compiled, statically-typed, procedural programming language.

| Property | Value |
|---|---|
| Paradigm | Procedural (designed for future multi-paradigm expansion) |
| Type system | Static + explicit |
| Syntax style | Python-like (indentation-based, no braces or semicolons) |
| File extension | `.htb` |
| Compiler language | C (C11) |
| Target | x86_64 Linux |
| Output | NASM assembly → assembled with `nasm` + `gcc` |

---

## Syntax Example

```hatoba
fn add(a: int, b: int) -> int:
    return a + b

fn main() -> int:
    let x: int = 5
    let msg: str = "Hello, world!"
    print(msg)
    print(add(x, 3))

    if x > 3:
        print("big")
    else:
        print("small")

    while x > 0:
        x = x - 1

    return 0
```

### Types (initial)
| Type | Description |
|---|---|
| `int` | 64-bit signed integer |
| `str` | Null-terminated string literal |
| `bool` | `true` or `false` |

### Keywords
`let`, `fn`, `return`, `if`, `else`, `while`, `print`, `true`, `false`, `and`, `or`, `not`

---

## Project Structure

```
hatoba/
├── Makefile
├── PLAN.md               ← this file
├── src/
│   ├── main.c            # CLI entry point; drives the pipeline
│   ├── util.h / util.c   # Error reporting, string helpers
│   ├── lexer.h / lexer.c # Tokenizer; emits INDENT/DEDENT tokens
│   ├── ast.h             # AST node type definitions
│   ├── parser.h / parser.c  # Recursive-descent parser → AST
│   ├── semantic.h / semantic.c  # Symbol table + type checker
│   └── codegen.h / codegen.c   # NASM x86_64 code emitter
└── examples/
    ├── hello.htb         # Hello world
    └── fib.htb           # Fibonacci (tests functions + recursion)
```

---

## Compiler Pipeline

### Phase 1 — Lexer (`src/lexer.h`, `src/lexer.c`)

Reads source text and produces a flat list of tokens.

**Indentation handling:**
- Track current indentation level with an integer stack
- On line start, compare new indent to top of stack:
  - Increase → emit `TOK_INDENT`
  - Decrease → emit one `TOK_DEDENT` per level popped
  - Same → no token (just continue)

**Token types:**
```
Keywords:    LET  FN  RETURN  IF  ELSE  WHILE  PRINT  TRUE  FALSE  AND  OR  NOT
Type names:  INT_TYPE  STR_TYPE  BOOL_TYPE
Literals:    INT_LIT  STR_LIT
Operators:   PLUS  MINUS  STAR  SLASH  PERCENT
             EQ(==)  NEQ  LT  GT  LEQ  GEQ  ASSIGN(=)
Punctuation: LPAREN  RPAREN  COLON  COMMA  ARROW(->)
Structure:   NEWLINE  INDENT  DEDENT  EOF
Other:       IDENT
```

---

### Phase 2 — AST (`src/ast.h`)

Each node is a tagged union (`NodeKind` enum + union of structs).

**Node kinds:**
```
Program        → list of top-level declarations
FunctionDecl   → name, params, return_type, body (Block)
Block          → list of statements
VarDecl        → name, declared_type, initializer (Expr)
Assign         → name, value (Expr)
IfStmt         → condition, then_block, else_block (optional)
WhileStmt      → condition, body (Block)
ReturnStmt     → value (Expr)
PrintStmt      → value (Expr)
ExprStmt       → expr (for function call statements)

BinaryExpr     → op, left, right
UnaryExpr      → op, operand
IntLiteral     → int64_t value
StrLiteral     → char* value
BoolLiteral    → int value (0 or 1)
Identifier     → char* name
CallExpr       → name, args list
```

Each node stores a `HtbType` (int/str/bool/void) filled in by the semantic pass.

---

### Phase 3 — Parser (`src/parser.h`, `src/parser.c`)

Recursive-descent, one function per grammar rule.

**Grammar (abbreviated):**
```
program        → (fn_decl | stmt)* EOF
fn_decl        → 'fn' IDENT '(' params ')' '->' type ':' NEWLINE block
params         → (IDENT ':' type (',' IDENT ':' type)*)?
block          → INDENT stmt+ DEDENT
stmt           → var_decl | assign | if_stmt | while_stmt
               | return_stmt | print_stmt | expr_stmt
var_decl       → 'let' IDENT ':' type '=' expr NEWLINE
assign         → IDENT '=' expr NEWLINE
if_stmt        → 'if' expr ':' NEWLINE block ('else' ':' NEWLINE block)?
while_stmt     → 'while' expr ':' NEWLINE block
return_stmt    → 'return' expr NEWLINE
print_stmt     → 'print' '(' expr ')' NEWLINE
expr_stmt      → call NEWLINE

expr           → comparison (('and'|'or') comparison)*
comparison     → addition (('=='|'!='|'<'|'>'|'<='|'>=') addition)?
addition       → multiplication (('+' | '-') multiplication)*
multiplication → unary (('*' | '/' | '%') unary)*
unary          → ('-' | 'not') unary | primary
primary        → INT_LIT | STR_LIT | BOOL_LIT | call | IDENT | '(' expr ')'
call           → IDENT '(' (expr (',' expr)*)? ')'
type           → 'int' | 'str' | 'bool'
```

---

### Phase 4 — Semantic Analysis (`src/semantic.h`, `src/semantic.c`)

**Symbol table:** Two-level scoping (global + per-function). Each entry stores name + type.

**Checks performed:**
- Variable declared before use
- No redeclaration in same scope
- Initializer type matches declared type
- Assignment RHS type matches LHS declared type
- Binary operator operand types are compatible
- Function call argument count and types match signature
- Return expression type matches function return type
- `if`/`while` condition is bool-compatible
- `print` accepts `int` or `str`

Errors are reported with source line numbers and exit the compiler.

---

### Phase 5 — Code Generation (`src/codegen.h`, `src/codegen.c`)

**Output:** NASM x86_64 assembly (ELF64), linked via `gcc` (pulls in libc).

**Calling convention:** System V AMD64 ABI
- Integer args passed in: `rdi`, `rsi`, `rdx`, `rcx`, `r8`, `r9`
- Return value in `rax`
- Stack aligned to 16 bytes before `call`

**Memory layout:**
- Local variables: 8-byte slots at `[rbp - offset]`
- String literals: in `.data` section, labelled `_str0`, `_str1`, …
- `print(int)` → `printf("%ld\n", value)`
- `print(str)` → `printf("%s\n", value)`

**Generated file skeleton:**
```asm
section .data
    _str0      db "Hello, world!", 10, 0
    _fmt_int   db "%ld", 10, 0
    _fmt_str   db "%s", 10, 0

section .text
    global main
    extern printf

_fn_add:
    push rbp
    mov  rbp, rsp
    sub  rsp, <locals_size>   ; 8 bytes per local, rounded to 16
    ; ... body ...
    leave
    ret

main:
    push rbp
    mov  rbp, rsp
    sub  rsp, <locals_size>
    ; ... body ...
    leave
    ret
```

---

### Phase 6 — CLI Driver (`src/main.c`)

```
Usage: hatoba <source.htb> [-o output.asm]
```

Pipeline: `source file` → `lex` → `parse` → `semantic check` → `codegen` → `.asm file`

---

## Build System (`Makefile`)

```makefile
CC     = gcc
CFLAGS = -Wall -Wextra -std=c11 -g
SRC    = src/main.c src/util.c src/lexer.c src/parser.c src/semantic.c src/codegen.c
TARGET = hatoba

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) -o $@ $^

clean:
	rm -f $(TARGET)

.PHONY: clean
```

---

## Implementation Order

| Step | File(s) | What it enables |
|---|---|---|
| 1 | `util.h/.c` | Error reporting used by all phases |
| 2 | `lexer.h/.c` + `ast.h` | Tokenize source; define AST nodes |
| 3 | `parser.h/.c` | Build AST from tokens; test with AST printer |
| 4 | `semantic.h/.c` | Type-safe AST; catch errors early |
| 5 | `codegen.h/.c` | Emit runnable NASM assembly |
| 6 | `main.c` + `Makefile` + `examples/` | Full end-to-end compiler binary |

---

## Verification

```bash
# 1. Build the compiler
make

# 2. Compile a Hatoba source file
./hatoba examples/hello.htb -o hello.asm

# 3. Assemble and link
nasm -f elf64 hello.asm -o hello.o
gcc hello.o -o hello

# 4. Run
./hello
# Expected output: Hello, world!

# 5. Test functions + recursion
./hatoba examples/fib.htb -o fib.asm
nasm -f elf64 fib.asm -o fib.o && gcc fib.o -o fib
./fib
```

---

## Future Expansion (post-MVP)

- Arrays / slices
- `struct` types
- Multiple return values
- `for` loops with ranges
- Object-oriented features (methods, vtables)
- Standard library modules
- Direct ELF binary emission (remove NASM dependency)
