# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Build & Run

```bash
# Build the compiler
make

# Compile a .htb source file to NASM assembly
./hatoba <source.htb> [-o output.asm]

# Assemble and link (requires nasm + gcc)
nasm -f elf64 output.asm -o output.o
gcc output.o -o output

# Run
./output
```

Clean: `make clean`

## Architecture

The Hatoba compiler is a single-pass pipeline written in C11:

```
source (.htb) → Lexer → Parser → Semantic → Codegen → NASM assembly (.asm)
```

Each phase lives in its own `src/` file pair (`*.h` / `*.c`). Phases are invoked sequentially in `src/main.c`.

### Lexer (`src/lexer.h/.c`)
Converts source text to a flat token array. Indentation is significant: the lexer maintains an indent-level stack and emits `TOK_INDENT` / `TOK_DEDENT` tokens when indentation increases or decreases. Blank lines and comments are silently skipped. Every logical line ends with `TOK_NEWLINE`.

### AST (`src/ast.h`)
All nodes are a tagged union — a `NodeKind` enum selects which struct member of the union is active. Every node carries a `HtbType` field (`TYPE_INT`, `TYPE_STR`, `TYPE_BOOL`, `TYPE_VOID`) which is `TYPE_VOID` until the semantic pass fills it in.

### Parser (`src/parser.h/.c`)
Recursive-descent. One C function per grammar rule. Consumes the token array from the lexer and returns a heap-allocated AST rooted at a `Program` node. The grammar is expression-precedence-climbing for arithmetic/boolean operators:
```
expr > comparison > addition > multiplication > unary > primary
```

### Semantic (`src/semantic.h/.c`)
Two-level scoped symbol table (global scope + per-function scope). Walks the AST, resolves identifiers, annotates every node's `HtbType`, and hard-exits with a line-numbered error on any type mismatch or undeclared variable.

### Codegen (`src/codegen.h/.c`)
Walks the type-annotated AST and emits NASM x86_64 ELF64 assembly. Key conventions:
- **Calling convention:** System V AMD64 ABI — args in `rdi, rsi, rdx, rcx, r8, r9`; return in `rax`.
- **Locals:** 8-byte slots at `[rbp - offset]`; total size rounded up to 16-byte alignment.
- **String literals:** collected into a `.data` section, labelled `_str0`, `_str1`, …
- **`print(int)`** emits a `printf` call with format `"%ld\n"`; **`print(str)`** uses `"%s\n"`.
- Hatoba functions are emitted as `_fn_<name>` labels; `main` is emitted as `main`.

## Language Quick Reference

File extension: `.htb`

```hatoba
fn add(a: int, b: int) -> int:
    return a + b

fn main() -> int:
    let x: int = 5
    let msg: str = "hello"
    print(msg)
    if x > 3:
        print(add(x, 1))
    while x > 0:
        x = x - 1
    return 0
```

Types: `int` (64-bit), `str` (null-terminated), `bool` (`true`/`false`)
Keywords: `let fn return if else while print true false and or not`
No semicolons; blocks delimited by indentation.
