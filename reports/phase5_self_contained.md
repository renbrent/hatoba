# Phase 5: Self-Contained Compilation

## Overview

Phase 5 replaces the external `nasm` + `gcc` toolchain with a built-in x86_64 machine code encoder and ELF64 binary writer. The compiler now produces standalone Linux executables directly — no assembler, no linker, no libc.

**Pipeline:**
```
source → lex → parse → semantic → lower → [opt] → emit_elf → binary
                                                 \→ emit_nasm → .asm (--emit-asm)
```

Four new modules totaling ~1,500 lines. All 36 tests pass (18 tests × 2 opt levels). Valgrind-clean. Output binaries are ~4KB static executables using only Linux syscalls.

---

## 5B.1 — x86_64 Instruction Encoder

**Files**: `src/x86enc.h` (92 lines), `src/x86enc.c` (428 lines)

### Design

A minimal x86_64 machine code encoder exposing one function per instruction pattern. All encoding details (REX prefixes, ModR/M bytes, SIB bytes, displacement sizing) are handled internally.

### Addressing modes

The encoder handles six addressing modes needed by the codegen:

| Mode | Example | Used for |
|------|---------|----------|
| reg, reg | `mov rax, rcx` | register-to-register moves |
| reg, [base+disp] | `mov rax, [rbp-24]` | loading temp slots |
| [base+disp], reg | `mov [rbp-24], rax` | storing temp slots |
| [base+disp], imm32 | `mov qword [rbp-24], 42` | small constant stores |
| reg, imm64 | `mov rax, 0x600000` | large constants, data addresses |
| [reg], reg / reg, [reg] | `mov [rax], rdx` | pointer load/store |

### Internal helpers (static)

- `rex(w, r, x, b)` — constructs REX prefix byte
- `is_ext(reg)` — tests if register needs REX.B/R extension (r8–r11)
- `emit_rex_w(c, reg, rm)` — emits REX.W with correct R/B bits
- `emit_modrm_rr(c, reg, rm)` — ModR/M for register-register (mod=11)
- `emit_modrm_mem(c, reg, base, disp)` — ModR/M for [base+disp32] with SIB handling for RSP-based addressing
- `emit_modrm_ind(c, reg, base)` — ModR/M for [base] indirect (mod=00)

### Public API (38 functions)

| Category | Instructions |
|----------|-------------|
| MOV | `reg_mem`, `mem_reg`, `mem_imm32`, `reg_imm64`, `reg_reg`, `reg_ind`, `ind_reg` |
| LEA | `reg_mem` |
| Arithmetic | `add_reg_mem`, `add_reg_reg`, `add_reg_imm`, `sub_reg_mem`, `sub_reg_reg`, `sub_reg_imm`, `imul_reg_mem`, `cqo`, `idiv_mem`, `div_reg`, `neg_reg`, `inc_reg`, `dec_reg` |
| Compare | `cmp_reg_mem`, `cmp_reg_imm`, `test_reg_reg` |
| Setcc | `setcc`, `movzx_reg_reg8` |
| Logic | `and_reg_mem`, `or_reg_mem`, `xor_reg_imm`, `xor_reg_reg` |
| Stack | `push`, `pop` |
| Control | `call_rel32`, `jmp_rel32`, `je_rel32`, `jne_rel32`, `jge_rel32` |
| Misc | `leave`, `ret`, `syscall` |

---

## 5B.3 — ELF64 File Writer

**Files**: `src/elf64.h` (30 lines), `src/elf64.c` (145 lines)

### Layout

```
Offset    Contents
0x0000    ELF64 header           (64 bytes)
0x0040    PT_LOAD .text          (56 bytes)
0x0078    PT_LOAD .data          (56 bytes)
0x00B0    .text segment          (code bytes)
...       zero padding           (to page boundary)
0xN000    .data segment          (string data)
```

No section headers — the kernel only reads program headers. Total header overhead: 176 bytes.

### Virtual address map

```
0x400000    .text (R+X) — includes ELF headers, then code
0x600000    .data (R+W) — string literals, runtime data
```

Standard non-PIE static executable addresses. No GOT/PLT needed.

### Page alignment

The `.data` segment file offset is padded to the next 4KB page boundary. This satisfies the ELF requirement `(p_vaddr % p_align) == (p_offset % p_align)`, which the kernel enforces when mapping segments via `mmap`.

### API

```c
void elf64_write(const char *path,
                 const uint8_t *text, int text_len,
                 const uint8_t *data, int data_len,
                 int entry_offset);
```

The function writes the complete ELF file and sets the executable bit.

---

## 5B.2 + 5B.4 — Runtime Routines & IR-to-ELF Emitter

**Files**: `src/emit_elf.h` (9 lines), `src/emit_elf.c` (816 lines)

### Architecture

The emitter translates IR instructions to machine code using a two-pass approach:

**Pass 1 (emission):** Walk all IR functions and emit machine code into a `CodeBuf`. Forward references (function calls, block jumps, data addresses) use placeholder values and record their positions in a patch list.

**Pass 2 (patching):** Once all code positions are known, resolve every patch by writing the correct relative offset or absolute address.

### Patch types

| Type | Encoding | Resolution |
|------|----------|------------|
| `PATCH_FUNC_CALL` | rel32 | `target_func_offset - (patch_pos + 4)` |
| `PATCH_BLOCK_JMP` | rel32 | `target_block_offset - (patch_pos + 4)` |
| `PATCH_RUNTIME` | rel32 | `runtime_routine_offset - (patch_pos + 4)` |
| `PATCH_DATA_ADDR` | imm64 | `0x600000 + data_offset` |
| `PATCH_STRING_ADDR` | imm64 | `0x600000 + string_pool_offset` |

### Runtime routines

Three runtime routines are emitted as machine code at the start of `.text`, before user functions. They replace libc's `printf`:

**`_htb_print_int(rdi=value)`** — Converts int64 to decimal ASCII on the stack via repeated division by 10. Handles negative numbers (writes '-' prefix). Emits digits via `sys_write(1, buf, len)` followed by a newline.

**`_htb_print_str(rdi=pointer)`** — Finds string length by scanning for null terminator, then calls `sys_write(1, ptr, len)` followed by `sys_write(1, "\n", 1)` using the newline stored in `.data`.

**`_htb_print_bool(rdi=value)`** — Branches on the value: writes "true\n" (5 bytes) or "false\n" (6 bytes) from `.data` via `sys_write`.

### Entry point `_start`

Emitted after all user functions:
```
_start:
    call main           ; returns exit code in rax
    mov rdi, rax        ; exit code argument
    mov rax, 60         ; sys_exit
    syscall
```

### Data segment layout

```
Offset  Contents
0       "\n"              (1 byte, for print_str newline)
1       "true\n"          (5 bytes, for print_bool)
6       "false\n"         (6 bytes, for print_bool)
12      user string pool  (null-terminated, escape-processed)
```

### Stack frame layout

Same as the NASM emitter — temp slot `t` lives at `[rbp - (t+1)*8]`. Frame size is `(temp_count * 8 + alloca_size)`, rounded up to 16-byte alignment.

### IR opcode mapping

Each IR opcode produces the same x86 instruction sequence as `emit_nasm.c`, encoded as bytes:

| IR opcode | Machine code |
|-----------|-------------|
| `CONST_INT` | `mov qword [rbp-D], imm32` or `mov rax, imm64; mov [rbp-D], rax` |
| `CONST_STR` | `mov rax, imm64` (patched data address) + store |
| `COPY` | load src → rax → store dest |
| `ADD/SUB/MUL` | load src1, op with src2 mem, store dest |
| `DIV/MOD` | load src1, `cqo`, `idiv [rbp-src2]`, store rax/rdx |
| `CMP_*` | `cmp` + `setcc` + `movzx` + store |
| `ALLOCA` | `lea rax, [rbp-off]` + store |
| `LOAD/STORE` | compute address (base + dynamic offset + static offset), indirect access |
| `CALL` | load args into rdi/rsi/rdx/rcx/r8/r9, `call rel32` |
| `BRANCH` | `cmp rax, 0; je false_block; jmp true_block` |
| `JUMP` | `jmp rel32` |
| `RET` | load rax (if non-void), `leave; ret` |

---

## 5D — Integration

**Files modified**: `src/main.c` (169 lines), `Makefile` (20 lines), `tests/run_tests.sh` (75 lines)

### CLI

```
hatoba <source.htb> [-o output] [--emit-asm] [--dump-ast] [--dump-ir] [-O0] [-O1]
```

- Default: produces a standalone ELF64 binary (strips `.htb` extension)
- `--emit-asm`: produces NASM text output via `emit_nasm()`
- `-o foo.asm` or `--emit-asm`: routes through NASM emitter

### Pipeline routing

```c
if (want_asm) {
    emit_nasm(ir, output);
} else {
    emit_elf(ir, output);
}
```

The NASM path is preserved for debugging — when the binary emitter produces wrong output, `--emit-asm` lets you inspect the assembly.

### Test runner

Updated to compile directly to binaries instead of going through nasm+gcc:

```bash
$HATOBA $opt_flag "$src" -o "$bin_file"
actual=$("$bin_file" 2>&1)
```

---

## Bug encountered: ELF data segment alignment

### Symptom

The compiler produced valid-looking ELF64 binaries that segfaulted immediately on execution.

### Root cause

The `.data` PT_LOAD program header violated the ELF alignment constraint:

```
(p_vaddr % p_align) == (p_offset % p_align)
```

With `.data` at virtual address `0x600000` (page-aligned) but file offset `0x2a3` (not page-aligned), the kernel's ELF loader refused to `mmap` the data segment. All string and data addresses pointed to unmapped memory.

### Fix

Pad the file between `.text` and `.data` with zeros so the data segment starts at a page-aligned file offset:

```c
int data_offset = (text_offset + text_len + 0xFFF) & ~0xFFF;
int padding = data_offset - (text_offset + text_len);
```

The text PT_LOAD's `p_filesz` extends to cover the padding. This wastes at most 4KB per binary but is the standard approach used by real linkers.

---

## Design decisions

### Why no libc?

Using libc would require producing relocatable `.o` files with relocation entries and symbol tables, then invoking a linker. A static ELF with direct syscalls is simpler — `sys_write` and `sys_exit` are the only two syscalls needed.

### Why separate .text and .data segments?

A single RWX segment would work but violates W^X (write XOR execute). Separate segments with proper permissions (`R+X` for code, `R+W` for data) follow security best practices even for a toy compiler.

### Why fixed virtual addresses?

`0x400000` and `0x600000` are conventional for non-PIE static executables on Linux. Fixed addresses avoid the complexity of position-independent code (PIC/PIE), which would need a GOT and PLT.

### Why keep emit_nasm.c?

The NASM text output serves as a reference and debugging tool. When the binary emitter produces a segfault, `--emit-asm` produces human-readable assembly that can be compared against the generated machine code byte-by-byte.

### Why page-aligned data segment?

The simpler alternative (`p_align = 1`) would technically work on Linux but is non-standard. Page-aligned segments with proper congruence are what real linkers produce and are portable across ELF loaders.

---

## Verification

```
$ make clean && make
# zero warnings

$ make test
Results: 36 passed, 0 failed

$ file /tmp/hello
ELF 64-bit LSB executable, x86-64, version 1 (SYSV), statically linked, no section header

$ ./hatoba tests/hello.htb -o /tmp/hello && /tmp/hello
Hello, world!

$ valgrind --leak-check=full ./hatoba tests/hello.htb -o /tmp/test
All heap blocks were freed -- no leaks are possible
ERROR SUMMARY: 0 errors from 0 contexts

$ valgrind --leak-check=full ./hatoba tests/functions.htb -o /tmp/test
All heap blocks were freed -- no leaks are possible
ERROR SUMMARY: 0 errors from 0 contexts

$ wc -c /tmp/hello /tmp/functions /tmp/arrays /tmp/structs
4122 /tmp/hello
4108 /tmp/functions
4108 /tmp/arrays
4108 /tmp/structs
```

Binary sizes are ~4KB. Most of that is the 4KB page-alignment padding between `.text` and `.data`. Actual code is typically 200–500 bytes.

---

## Files summary

| File | Action | Lines |
|------|--------|-------|
| `src/x86enc.h` | **new** | 92 |
| `src/x86enc.c` | **new** | 428 |
| `src/elf64.h` | **new** | 30 |
| `src/elf64.c` | **new** | 145 |
| `src/emit_elf.h` | **new** | 9 |
| `src/emit_elf.c` | **new** | 816 |
| `src/main.c` | modified | 169 |
| `Makefile` | modified | 20 |
| `tests/run_tests.sh` | modified | 75 |
