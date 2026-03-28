#ifndef EMIT_NASM_H
#define EMIT_NASM_H

#include "ir.h"

/* Emit NASM x86_64 assembly for an IR program into `output_path`. */
void emit_nasm(IRProg *prog, const char *output_path);

#endif
