#ifndef CODEGEN_H
#define CODEGEN_H

#include "ast.h"

/* Emit NASM x86_64 assembly for the given AST into `output_path`. */
void codegen(Node *program, const char *output_path);

#endif
