#ifndef SEMANTIC_H
#define SEMANTIC_H

#include "ast.h"

/* Walk the AST, resolve symbols, and annotate every node's HtbType.
   Exits with an error message on any type violation. */
void semantic_check(Node *program);

#endif
