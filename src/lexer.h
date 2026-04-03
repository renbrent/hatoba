#ifndef LEXER_H
#define LEXER_H

#include "util.h"

typedef enum {
    /* keywords */
    TOK_LET, TOK_FN, TOK_RETURN, TOK_IF, TOK_ELIF, TOK_ELSE,
    TOK_WHILE, TOK_FOR, TOK_IN, TOK_RANGE, TOK_BREAK, TOK_CONTINUE,
    TOK_PRINT, TOK_TRUE, TOK_FALSE, TOK_AND, TOK_OR, TOK_NOT,
    TOK_STRUCT, TOK_IMPORT,
    /* type names */
    TOK_INT_TYPE, TOK_STR_TYPE, TOK_BOOL_TYPE, TOK_FLOAT_TYPE,
    /* literals / identifiers */
    TOK_IDENT, TOK_INT_LIT, TOK_STR_LIT, TOK_FLOAT_LIT,
    /* operators */
    TOK_PLUS, TOK_MINUS, TOK_STAR, TOK_SLASH, TOK_PERCENT,
    TOK_EQ, TOK_NEQ, TOK_LT, TOK_GT, TOK_LEQ, TOK_GEQ,
    TOK_ASSIGN,
    /* bitwise operators */
    TOK_AMP, TOK_PIPE, TOK_CARET, TOK_TILDE, TOK_SHL, TOK_SHR,
    /* punctuation */
    TOK_LPAREN, TOK_RPAREN, TOK_LBRACKET, TOK_RBRACKET,
    TOK_COLON, TOK_COMMA, TOK_ARROW, TOK_DOT,
    /* structure */
    TOK_NEWLINE, TOK_INDENT, TOK_DEDENT, TOK_EOF
} TokenType;

typedef struct {
    TokenType type;
    char     *value;   /* text for IDENT / INT_LIT / STR_LIT; NULL otherwise */
    int       line;
} Token;

typedef struct {
    Token *tokens;
    int    count;
} TokenArray;

/* Tokenize source text.  Caller owns the returned array. */
TokenArray lex(const char *source, ErrorList *errors);

/* Token-type name (for debug / error messages) */
const char *token_name(TokenType t);

#endif
