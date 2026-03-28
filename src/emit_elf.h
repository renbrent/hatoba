#ifndef EMIT_ELF_H
#define EMIT_ELF_H

#include "ir.h"

/* Emit a standalone ELF64 binary from the IR program. */
void emit_elf(IRProg *prog, const char *output_path);

#endif
