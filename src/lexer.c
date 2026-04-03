#include "lexer.h"
#include <ctype.h>

/* ------------------------------------------------------------------ */
/*  Internal lexer state                                               */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *src;
    int         len;
    int         pos;
    int         line;

    /* indentation stack (dynamic) */
    int *indent_stack;
    int  indent_top;
    int  indent_cap;

    /* output tokens (dynamic array) */
    Token *tokens;
    int    tok_count;
    int    tok_cap;

    /* error accumulation */
    ErrorList *errors;
} Lexer;

/* ------------------------------------------------------------------ */
/*  Helpers                                                            */
/* ------------------------------------------------------------------ */

static char peek(Lexer *l) {
    return l->pos < l->len ? l->src[l->pos] : '\0';
}

static char advance(Lexer *l) {
    return l->src[l->pos++];
}

static void push_tok(Lexer *l, TokenType type, const char *val) {
    if (l->tok_count >= l->tok_cap) {
        l->tok_cap = l->tok_cap ? l->tok_cap * 2 : 128;
        l->tokens  = realloc(l->tokens, l->tok_cap * sizeof(Token));
    }
    Token *t = &l->tokens[l->tok_count++];
    t->type  = type;
    t->value = val ? str_dup(val) : NULL;
    t->line  = l->line;
}

/* ------------------------------------------------------------------ */
/*  Keyword table                                                      */
/* ------------------------------------------------------------------ */

typedef struct { const char *kw; TokenType type; } Keyword;

static const Keyword keywords[] = {
    {"let",      TOK_LET},      {"fn",       TOK_FN},
    {"return",   TOK_RETURN},   {"if",       TOK_IF},
    {"elif",     TOK_ELIF},     {"else",     TOK_ELSE},
    {"while",    TOK_WHILE},    {"for",      TOK_FOR},
    {"in",       TOK_IN},       {"range",    TOK_RANGE},
    {"break",    TOK_BREAK},    {"continue", TOK_CONTINUE},
    {"print",    TOK_PRINT},    {"true",     TOK_TRUE},
    {"false",    TOK_FALSE},    {"and",      TOK_AND},
    {"or",       TOK_OR},       {"not",      TOK_NOT},
    {"int",      TOK_INT_TYPE}, {"str",      TOK_STR_TYPE},
    {"bool",     TOK_BOOL_TYPE},{"float",    TOK_FLOAT_TYPE},
    {"struct",   TOK_STRUCT},
    {"import",   TOK_IMPORT},
    {NULL, 0}
};

/* ------------------------------------------------------------------ */
/*  Scan one token (within a line — indentation already handled)       */
/* ------------------------------------------------------------------ */

static void scan_token(Lexer *l) {
    /* skip spaces and tabs within a line */
    while (peek(l) == ' ' || peek(l) == '\t') advance(l);

    char c = peek(l);
    if (c == '\0' || c == '\n' || c == '#') return;  /* end of line / comment */

    /* string literal */
    if (c == '"') {
        advance(l);  /* opening quote */
        int start = l->pos;
        while (peek(l) != '"' && peek(l) != '\0' && peek(l) != '\n') advance(l);
        if (peek(l) != '"') {
            error_add(l->errors, l->line, "unterminated string literal");
            return;
        }
        char *val = str_ndup(l->src + start, l->pos - start);
        advance(l);  /* closing quote */
        push_tok(l, TOK_STR_LIT, val);
        free(val);
        return;
    }

    /* integer or float literal */
    if (isdigit(c)) {
        int start = l->pos;
        while (isdigit(peek(l))) advance(l);
        /* check for decimal point → float literal */
        if (peek(l) == '.' && l->pos + 1 < l->len && isdigit(l->src[l->pos + 1])) {
            advance(l);  /* consume '.' */
            while (isdigit(peek(l))) advance(l);
            char *val = str_ndup(l->src + start, l->pos - start);
            push_tok(l, TOK_FLOAT_LIT, val);
            free(val);
            return;
        }
        char *val = str_ndup(l->src + start, l->pos - start);
        push_tok(l, TOK_INT_LIT, val);
        free(val);
        return;
    }

    /* identifier or keyword */
    if (isalpha(c) || c == '_') {
        int start = l->pos;
        while (isalnum(peek(l)) || peek(l) == '_') advance(l);
        int len = l->pos - start;
        char *word = str_ndup(l->src + start, len);

        /* check keywords */
        for (const Keyword *k = keywords; k->kw; k++) {
            if (strcmp(word, k->kw) == 0) {
                push_tok(l, k->type, NULL);
                free(word);
                return;
            }
        }
        push_tok(l, TOK_IDENT, word);
        free(word);
        return;
    }

    /* two-character operators */
    if (c == '-' && l->pos + 1 < l->len && l->src[l->pos + 1] == '>') {
        advance(l); advance(l);
        push_tok(l, TOK_ARROW, NULL); return;
    }
    if (c == '=' && l->pos + 1 < l->len && l->src[l->pos + 1] == '=') {
        advance(l); advance(l);
        push_tok(l, TOK_EQ, NULL); return;
    }
    if (c == '!' && l->pos + 1 < l->len && l->src[l->pos + 1] == '=') {
        advance(l); advance(l);
        push_tok(l, TOK_NEQ, NULL); return;
    }
    if (c == '<' && l->pos + 1 < l->len && l->src[l->pos + 1] == '<') {
        advance(l); advance(l);
        push_tok(l, TOK_SHL, NULL); return;
    }
    if (c == '>' && l->pos + 1 < l->len && l->src[l->pos + 1] == '>') {
        advance(l); advance(l);
        push_tok(l, TOK_SHR, NULL); return;
    }
    if (c == '<' && l->pos + 1 < l->len && l->src[l->pos + 1] == '=') {
        advance(l); advance(l);
        push_tok(l, TOK_LEQ, NULL); return;
    }
    if (c == '>' && l->pos + 1 < l->len && l->src[l->pos + 1] == '=') {
        advance(l); advance(l);
        push_tok(l, TOK_GEQ, NULL); return;
    }

    /* single-character tokens */
    advance(l);
    switch (c) {
        case '+': push_tok(l, TOK_PLUS, NULL);    break;
        case '-': push_tok(l, TOK_MINUS, NULL);    break;
        case '*': push_tok(l, TOK_STAR, NULL);     break;
        case '/': push_tok(l, TOK_SLASH, NULL);    break;
        case '%': push_tok(l, TOK_PERCENT, NULL);  break;
        case '=': push_tok(l, TOK_ASSIGN, NULL);   break;
        case '<': push_tok(l, TOK_LT, NULL);       break;
        case '>': push_tok(l, TOK_GT, NULL);       break;
        case '(': push_tok(l, TOK_LPAREN, NULL);   break;
        case ')': push_tok(l, TOK_RPAREN, NULL);   break;
        case '[': push_tok(l, TOK_LBRACKET, NULL); break;
        case ']': push_tok(l, TOK_RBRACKET, NULL); break;
        case ':': push_tok(l, TOK_COLON, NULL);    break;
        case ',': push_tok(l, TOK_COMMA, NULL);    break;
        case '.': push_tok(l, TOK_DOT, NULL);      break;
        case '&': push_tok(l, TOK_AMP, NULL);      break;
        case '|': push_tok(l, TOK_PIPE, NULL);     break;
        case '^': push_tok(l, TOK_CARET, NULL);    break;
        case '~': push_tok(l, TOK_TILDE, NULL);    break;
        default:
            error_add(l->errors, l->line, "unexpected character: '%c'", c);
    }
}

/* ------------------------------------------------------------------ */
/*  Main lexer loop — processes line-by-line for indentation           */
/* ------------------------------------------------------------------ */

TokenArray lex(const char *source, ErrorList *errors) {
    Lexer l = {0};
    l.src = source;
    l.len = strlen(source);
    l.pos = 0;
    l.line = 1;
    l.indent_cap = 32;
    l.indent_stack = malloc(l.indent_cap * sizeof(int));
    l.indent_stack[0] = 0;
    l.indent_top = 0;
    l.errors = errors;

    while (l.pos < l.len) {
        /* ---- count leading spaces on this line ---- */
        int indent = 0;
        while (peek(&l) == ' ')  { advance(&l); indent++; }
        while (peek(&l) == '\t') { advance(&l); indent += 4; }

        /* blank line or comment-only line → skip */
        if (peek(&l) == '\n') { l.line++; advance(&l); continue; }
        if (peek(&l) == '#') {
            while (peek(&l) != '\n' && peek(&l) != '\0') advance(&l);
            if (peek(&l) == '\n') { l.line++; advance(&l); }
            continue;
        }
        if (peek(&l) == '\0') break;

        /* ---- emit INDENT / DEDENT tokens ---- */
        int cur = l.indent_stack[l.indent_top];
        if (indent > cur) {
            if (l.indent_top + 1 >= l.indent_cap) {
                l.indent_cap *= 2;
                l.indent_stack = realloc(l.indent_stack, l.indent_cap * sizeof(int));
            }
            l.indent_stack[++l.indent_top] = indent;
            push_tok(&l, TOK_INDENT, NULL);
        } else {
            while (indent < l.indent_stack[l.indent_top]) {
                l.indent_top--;
                push_tok(&l, TOK_DEDENT, NULL);
            }
            if (indent != l.indent_stack[l.indent_top])
                error_add(l.errors, l.line, "inconsistent indentation");
        }

        /* ---- tokenize the rest of the line ---- */
        while (peek(&l) != '\n' && peek(&l) != '\0' && peek(&l) != '#') {
            scan_token(&l);
        }

        /* skip inline comment */
        if (peek(&l) == '#') {
            while (peek(&l) != '\n' && peek(&l) != '\0') advance(&l);
        }

        push_tok(&l, TOK_NEWLINE, NULL);
        if (peek(&l) == '\n') { l.line++; advance(&l); }
    }

    /* close remaining indentation levels */
    while (l.indent_top > 0) {
        l.indent_top--;
        push_tok(&l, TOK_DEDENT, NULL);
    }

    push_tok(&l, TOK_EOF, NULL);

    free(l.indent_stack);

    TokenArray result;
    result.tokens = l.tokens;
    result.count  = l.tok_count;
    return result;
}

/* ------------------------------------------------------------------ */
/*  Debug helper                                                       */
/* ------------------------------------------------------------------ */

const char *token_name(TokenType t) {
    switch (t) {
        case TOK_LET:       return "let";
        case TOK_FN:        return "fn";
        case TOK_RETURN:    return "return";
        case TOK_IF:        return "if";
        case TOK_ELIF:      return "elif";
        case TOK_ELSE:      return "else";
        case TOK_WHILE:     return "while";
        case TOK_FOR:       return "for";
        case TOK_IN:        return "in";
        case TOK_RANGE:     return "range";
        case TOK_BREAK:     return "break";
        case TOK_CONTINUE:  return "continue";
        case TOK_PRINT:     return "print";
        case TOK_TRUE:      return "true";
        case TOK_FALSE:     return "false";
        case TOK_AND:       return "and";
        case TOK_OR:        return "or";
        case TOK_NOT:       return "not";
        case TOK_STRUCT:    return "struct";
        case TOK_IMPORT:    return "import";
        case TOK_INT_TYPE:  return "int";
        case TOK_STR_TYPE:  return "str";
        case TOK_BOOL_TYPE: return "bool";
        case TOK_FLOAT_TYPE: return "float";
        case TOK_IDENT:     return "IDENT";
        case TOK_INT_LIT:   return "INT";
        case TOK_STR_LIT:   return "STRING";
        case TOK_FLOAT_LIT: return "FLOAT";
        case TOK_PLUS:      return "+";
        case TOK_MINUS:     return "-";
        case TOK_STAR:      return "*";
        case TOK_SLASH:     return "/";
        case TOK_PERCENT:   return "%";
        case TOK_EQ:        return "==";
        case TOK_NEQ:       return "!=";
        case TOK_LT:        return "<";
        case TOK_GT:        return ">";
        case TOK_LEQ:       return "<=";
        case TOK_GEQ:       return ">=";
        case TOK_ASSIGN:    return "=";
        case TOK_AMP:       return "&";
        case TOK_PIPE:      return "|";
        case TOK_CARET:     return "^";
        case TOK_TILDE:     return "~";
        case TOK_SHL:       return "<<";
        case TOK_SHR:       return ">>";
        case TOK_LPAREN:    return "(";
        case TOK_RPAREN:    return ")";
        case TOK_LBRACKET:  return "[";
        case TOK_RBRACKET:  return "]";
        case TOK_COLON:     return ":";
        case TOK_COMMA:     return ",";
        case TOK_ARROW:     return "->";
        case TOK_DOT:       return ".";
        case TOK_NEWLINE:   return "NEWLINE";
        case TOK_INDENT:    return "INDENT";
        case TOK_DEDENT:    return "DEDENT";
        case TOK_EOF:       return "EOF";
    }
    return "?";
}
