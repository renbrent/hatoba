#ifndef DEBUG_H
#define DEBUG_H

#include "ast.h"
#include "lexer.h"

/* Print a human-readable AST dump to stdout. */
void ast_dump(Node *n, int indent);

/* Free a type's heap-owned elem chain (for array types). */
void type_free(HtbType *t);

/* Recursively free an entire AST tree. */
void ast_free(Node *n);

/* Free all tokens in a TokenArray. */
void token_array_free(TokenArray *ta);

#endif
