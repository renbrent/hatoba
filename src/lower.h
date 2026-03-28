#ifndef LOWER_H
#define LOWER_H

#include "ast.h"
#include "ir.h"

/* Lower a type-annotated AST into an IR program.
   Caller owns the returned IRProg (free with ir_free). */
IRProg *lower(Node *program);

#endif
