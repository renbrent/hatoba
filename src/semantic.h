#ifndef SEMANTIC_H
#define SEMANTIC_H

#include "ast.h"

/* Walk the AST, resolve symbols, and annotate every node's HtbType.
   Accumulates errors into the provided ErrorList. */
void semantic_check(Node *program, ErrorList *errors);

#endif
