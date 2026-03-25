#ifndef PARSER_H
#define PARSER_H

#include "lexer.h"
#include "ast.h"

/* Parse a token array into an AST.  Returns the root Program node. */
Node *parse(TokenArray tokens, ErrorList *errors);

#endif
