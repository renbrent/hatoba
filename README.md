# Hatoba

A statically-typed, compiled programming language targeting x86_64 Linux. The compiler is written in C11 and produces standalone ELF64 binaries directly — no assembler, linker, or libc required.

```hatoba
import math

fn main() -> int:
    print(math.pow(2, 10))
    return 0
```

```
$ ./hatoba program.htb -o program
$ ./program
1024
```

## Features

- **Statically typed** — `int`, `str`, `bool`, arrays (`int[]`), structs
- **Indentation-based syntax** — no braces or semicolons
- **Self-contained compiler** — emits ELF64 binaries directly, zero external dependencies at compile time
- **Module system** — `import math` with qualified access (`math.abs()`)
- **Optimizing** — IR-based pipeline with constant folding, copy propagation, and dead code elimination
- **40 tests** across two optimization levels (`-O0`, `-O1`), valgrind-clean

## Quick Start

### Build the compiler

```bash
make
```

Requires a C compiler (gcc or clang). No other dependencies.

### Compile and run a program

```bash
./hatoba examples/hello.htb -o hello
./hello
```

## Language Overview

### Variables and types

```hatoba
let x: int = 42
let name: str = "hatoba"
let flag: bool = true
```

### Functions

```hatoba
fn fib(n: int) -> int:
    if n <= 1:
        return n
    return fib(n - 1) + fib(n - 2)

fn greet() -> void:
    print("hello")

fn main() -> int:
    print(fib(10))
    greet()
    return 0
```

### Control flow

```hatoba
if x > 10:
    print("big")
elif x > 5:
    print("medium")
else:
    print("small")

while x > 0:
    x = x - 1

for i in range(0, 10):
    print(i)
```

`break` and `continue` work inside loops.

### Arrays

```hatoba
let nums: int[] = [10, 20, 30]
print(nums[0])
print(len(nums))
nums[1] = 99
```

### Structs

```hatoba
struct Point:
    x: int
    y: int

fn main() -> int:
    let p: Point = Point(3, 4)
    print(p.x)
    p.y = 10
    return 0
```

### Modules

```hatoba
import math

fn main() -> int:
    print(math.abs(0 - 5))
    print(math.min(3, 7))
    print(math.pow(2, 8))
    return 0
```

The standard library lives in `lib/`. Currently includes `math.htb` with `abs`, `min`, `max`, and `pow`.

### Builtins

| Function | Description |
|----------|-------------|
| `print(value)` | Print an int, string, or bool to stdout |
| `len(array)` | Return the length of an array |
| `exit(code)` | Terminate with the given exit code |

## CLI Usage

```
hatoba <source.htb> [-o output] [--emit-asm] [--dump-ast] [--dump-ir] [--check] [--fmt] [-O0] [-O1]
```

| Flag | Description |
|------|-------------|
| `-o output` | Set output file path (default: input name without `.htb`) |
| `--emit-asm` | Output NASM assembly text instead of an ELF binary |
| `--dump-ast` | Print the AST and exit |
| `--dump-ir` | Print the IR and exit |
| `--check` | Type-check without compiling (prints `OK` or errors) |
| `--fmt` | Pretty-print the source and exit |
| `-O1` | Enable optimizations (constant folding, copy propagation, DCE) |

## Architecture

```
source → lex → parse → [process imports] → semantic → lower → [optimize] → emit → ELF64 binary
```

The compiler is ~6,500 lines of C across 14 source files:

| Component | Files | Role |
|-----------|-------|------|
| Lexer | `lexer.c` | Tokenization with indentation tracking |
| Parser | `parser.c` | Recursive-descent, precedence climbing |
| Modules | `module.c` | Import resolution and declaration merging |
| Semantic | `semantic.c` | Type checking, scope analysis |
| IR | `ir.c`, `lower.c` | Three-address code with basic blocks |
| Optimizer | `opt.c` | Constant folding, copy propagation, DCE |
| NASM emitter | `emit_nasm.c` | x86_64 assembly text output |
| ELF emitter | `emit_elf.c`, `x86enc.c`, `elf64.c` | Direct machine code and ELF binary |
| Utilities | `util.c`, `debug.c` | Error handling, AST printing/formatting |

## Tests

```bash
make test
```

Runs 20 test cases at both `-O0` and `-O1` (40 total). Each test compiles a `.htb` file, runs the binary, and diffs stdout against a `.expected` file.

## Project Structure

```
hatoba/
  src/           # Compiler source (C11)
  lib/           # Standard library (Hatoba source)
  tests/         # Test cases (.htb + .expected)
  examples/      # Example programs
  reports/       # Development reports
  Makefile
```
