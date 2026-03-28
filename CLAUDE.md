# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Build & Run

```bash
# Build the compiler
make

# Compile a .htb source file to a standalone ELF64 binary
./hatoba source.htb -o output
./output

# Or emit NASM assembly text instead
./hatoba source.htb --emit-asm -o output.asm
```

Run tests: `make test` (20 tests x 2 opt levels = 40 total)

Clean: `make clean`

## CLI

```
hatoba <source.htb> [-o output] [--emit-asm] [--dump-ast] [--dump-ir] [--check] [--fmt] [-O0] [-O1]
```

## Architecture

The Hatoba compiler is a multi-stage pipeline written in C11:

```
source → lex → parse → [process imports] → semantic → lower → [optimize] → emit → ELF64 binary
```

### Pipeline stages

| Stage | Files | Description |
|-------|-------|-------------|
| Lexer | `lexer.h/.c` | Tokenization with indent/dedent tracking |
| Parser | `parser.h/.c`, `ast.h` | Recursive-descent, precedence climbing → AST |
| Modules | `module.h/.c` | Import resolution, declaration merging with qualified names |
| Semantic | `semantic.h/.c` | Scoped symbol table, type checking, error recovery |
| Lowering | `lower.h/.c` | AST → three-address IR with basic blocks |
| Optimizer | `opt.h/.c` | Constant folding, copy propagation, DCE (at `-O1`) |
| ELF emitter | `emit_elf.h/.c`, `x86enc.h/.c`, `elf64.h/.c` | IR → x86_64 machine code → standalone ELF64 binary |
| NASM emitter | `emit_nasm.h/.c` | IR → NASM assembly text (via `--emit-asm`) |
| Utilities | `util.h/.c`, `debug.h/.c` | Error list, AST dump/format/free, token cleanup |
| IR | `ir.h/.c` | IR data structures, printer, cleanup |

All stages are invoked sequentially in `src/main.c`.

### Key conventions

- **Calling convention:** System V AMD64 ABI — args in `rdi, rsi, rdx, rcx, r8, r9`; return in `rax`.
- **Locals:** IR temps stored as 8-byte slots at `[rbp - offset]`.
- **No libc:** The ELF emitter includes built-in runtime routines for printing (via `sys_write`) and exit (via `sys_exit`).
- **Builtins:** `print()`, `len()`, and `exit()` are name-dispatched in semantic check and lowering.
- **Modules:** `import math` loads `lib/math.htb`, prefixes declarations with `math.` — calls use `math.abs()` syntax. Dots in NASM labels are sanitized to underscores.

## Language Quick Reference

File extension: `.htb`

```hatoba
import math

struct Point:
    x: int
    y: int

fn distance(p: Point) -> int:
    return math.abs(p.x) + math.abs(p.y)

fn main() -> int:
    let nums: int[] = [1, 2, 3]
    print(len(nums))

    for i in range(0, 5):
        print(i)

    let p: Point = Point(3, 4)
    print(distance(p))
    return 0
```

Types: `int` (64-bit), `str` (null-terminated), `bool` (`true`/`false`), arrays (`int[]`, `bool[]`), structs
Keywords: `let fn return if elif else while for in range break continue print true false and or not import struct`
Builtins: `print(value)`, `len(array)`, `exit(code)`
No semicolons; blocks delimited by indentation.
