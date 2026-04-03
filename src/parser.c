#include "parser.h"

/* ------------------------------------------------------------------ */
/*  Parser state                                                       */
/* ------------------------------------------------------------------ */

typedef struct {
    Token     *tokens;
    int        count;
    int        pos;
    ErrorList *errors;
    int        had_error;
} Parser;

/* ------------------------------------------------------------------ */
/*  Helpers                                                            */
/* ------------------------------------------------------------------ */

static Token *cur(Parser *p) {
    return &p->tokens[p->pos];
}

static int at(Parser *p, TokenType t) {
    return cur(p)->type == t;
}

static Token *eat(Parser *p, TokenType t) {
    if (cur(p)->type != t) {
        error_add(p->errors, cur(p)->line, "expected '%s', got '%s'",
                  token_name(t), token_name(cur(p)->type));
        p->had_error = 1;
        return cur(p);  /* don't advance — caller gets wrong token */
    }
    return &p->tokens[p->pos++];
}

static void synchronize(Parser *p) {
    while (!at(p, TOK_EOF)) {
        if (at(p, TOK_NEWLINE)) { p->pos++; return; }
        if (at(p, TOK_DEDENT))  { return; }
        p->pos++;
    }
}

static int match_tok(Parser *p, TokenType t) {
    if (at(p, t)) { p->pos++; return 1; }
    return 0;
}

static void skip_newlines(Parser *p) {
    while (at(p, TOK_NEWLINE)) p->pos++;
}

/* ------------------------------------------------------------------ */
/*  Forward declarations                                               */
/* ------------------------------------------------------------------ */

static Node *parse_expr(Parser *p);
static Node *parse_stmt(Parser *p);
static Node *parse_block(Parser *p);

/* ------------------------------------------------------------------ */
/*  Type parsing                                                       */
/* ------------------------------------------------------------------ */

static HtbType parse_type(Parser *p) {
    HtbType base;
    if (match_tok(p, TOK_INT_TYPE))       base = make_type(TYPE_INT);
    else if (match_tok(p, TOK_FLOAT_TYPE)) base = make_type(TYPE_FLOAT);
    else if (match_tok(p, TOK_STR_TYPE))  base = make_type(TYPE_STR);
    else if (match_tok(p, TOK_BOOL_TYPE)) base = make_type(TYPE_BOOL);
    else if (at(p, TOK_IDENT)) {
        /* struct type name — create a stub StructDef; semantic pass resolves */
        StructDef *stub = calloc(1, sizeof(StructDef));
        stub->name = str_dup(eat(p, TOK_IDENT)->value);
        base = make_struct_type(stub);
    } else {
        error_add(p->errors, cur(p)->line, "expected type name, got '%s'",
                  token_name(cur(p)->type));
        p->had_error = 1;
        base = make_type(TYPE_VOID);
    }
    /* optional [] suffix for array types: int[], str[], bool[] */
    if (at(p, TOK_LBRACKET) && p->pos + 1 < p->count &&
        p->tokens[p->pos + 1].type == TOK_RBRACKET) {
        eat(p, TOK_LBRACKET);
        eat(p, TOK_RBRACKET);
        base = make_array_type(base);
    }
    return base;
}

/* ------------------------------------------------------------------ */
/*  Expression parsing  (precedence climbing)                          */
/* ------------------------------------------------------------------ */

static Node *parse_primary(Parser *p) {
    int line = cur(p)->line;

    /* integer literal */
    if (at(p, TOK_INT_LIT)) {
        Token *t = eat(p, TOK_INT_LIT);
        Node *n = new_node(NODE_INT_LIT, line);
        n->int_lit.value = atoll(t->value);
        return n;
    }

    /* float literal */
    if (at(p, TOK_FLOAT_LIT)) {
        Token *t = eat(p, TOK_FLOAT_LIT);
        Node *n = new_node(NODE_FLOAT_LIT, line);
        n->float_lit.value = strtod(t->value, NULL);
        return n;
    }

    /* string literal */
    if (at(p, TOK_STR_LIT)) {
        Token *t = eat(p, TOK_STR_LIT);
        Node *n = new_node(NODE_STR_LIT, line);
        n->str_lit.value = str_dup(t->value);
        return n;
    }

    /* boolean literal */
    if (at(p, TOK_TRUE) || at(p, TOK_FALSE)) {
        int val = at(p, TOK_TRUE) ? 1 : 0;
        p->pos++;
        Node *n = new_node(NODE_BOOL_LIT, line);
        n->bool_lit.value = val;
        return n;
    }

    /* identifier or function call */
    if (at(p, TOK_IDENT)) {
        Token *t = eat(p, TOK_IDENT);
        char *name = str_dup(t->value);

        /* function call: IDENT '(' args ')' */
        if (at(p, TOK_LPAREN)) {
            eat(p, TOK_LPAREN);
            Node **args = NULL;
            int argc = 0, cap = 0;
            if (!at(p, TOK_RPAREN)) {
                do {
                    if (argc >= cap) {
                        cap = cap ? cap * 2 : 4;
                        args = realloc(args, cap * sizeof(Node *));
                    }
                    args[argc++] = parse_expr(p);
                } while (match_tok(p, TOK_COMMA));
            }
            eat(p, TOK_RPAREN);
            Node *n = new_node(NODE_CALL_EXPR, line);
            n->call.name      = name;
            n->call.args      = args;
            n->call.arg_count = argc;
            return n;
        }

        Node *n = new_node(NODE_IDENT, line);
        n->ident.name = name;
        return n;
    }

    /* parenthesised expression */
    if (match_tok(p, TOK_LPAREN)) {
        Node *n = parse_expr(p);
        eat(p, TOK_RPAREN);
        return n;
    }

    /* array literal: [expr, expr, ...] */
    if (at(p, TOK_LBRACKET)) {
        eat(p, TOK_LBRACKET);
        Node **elems = NULL;
        int ec = 0, ecap = 0;
        if (!at(p, TOK_RBRACKET)) {
            do {
                if (ec >= ecap) {
                    ecap = ecap ? ecap * 2 : 4;
                    elems = realloc(elems, ecap * sizeof(Node *));
                }
                elems[ec++] = parse_expr(p);
            } while (match_tok(p, TOK_COMMA));
        }
        eat(p, TOK_RBRACKET);
        Node *n = new_node(NODE_ARRAY_LIT, line);
        n->array_lit.elems = elems;
        n->array_lit.count = ec;
        return n;
    }

    error_add(p->errors, line, "unexpected token '%s' in expression",
              token_name(cur(p)->type));
    p->had_error = 1;
    /* return a dummy int literal so the parser can continue */
    return new_node(NODE_INT_LIT, line);
}

/* postfix: primary ('[' expr ']' | '.' IDENT)* — handles array indexing and field access */
static Node *parse_postfix(Parser *p) {
    Node *base = parse_primary(p);
    while (at(p, TOK_LBRACKET) || at(p, TOK_DOT)) {
        int line = cur(p)->line;
        if (at(p, TOK_LBRACKET)) {
            eat(p, TOK_LBRACKET);
            Node *idx = parse_expr(p);
            eat(p, TOK_RBRACKET);
            Node *n = new_node(NODE_INDEX_EXPR, line);
            n->index.array = base;
            n->index.idx   = idx;
            base = n;
        } else {
            eat(p, TOK_DOT);
            char *field = str_dup(eat(p, TOK_IDENT)->value);
            /* qualified call: IDENT.IDENT(args) — e.g., math.abs(x) */
            if (base->kind == NODE_IDENT && at(p, TOK_LPAREN)) {
                char *qname = malloc(strlen(base->ident.name) + 1 +
                                     strlen(field) + 1);
                sprintf(qname, "%s.%s", base->ident.name, field);
                free(base->ident.name);
                free(base);
                free(field);
                eat(p, TOK_LPAREN);
                Node **args = NULL;
                int argc = 0, cap = 0;
                if (!at(p, TOK_RPAREN)) {
                    do {
                        if (argc >= cap) {
                            cap = cap ? cap * 2 : 4;
                            args = realloc(args, cap * sizeof(Node *));
                        }
                        args[argc++] = parse_expr(p);
                    } while (match_tok(p, TOK_COMMA));
                }
                eat(p, TOK_RPAREN);
                Node *n = new_node(NODE_CALL_EXPR, line);
                n->call.name      = qname;
                n->call.args      = args;
                n->call.arg_count = argc;
                base = n;
            } else {
                /* struct field access (existing behavior) */
                Node *n = new_node(NODE_FIELD_EXPR, line);
                n->field.object = base;
                n->field.field  = field;
                base = n;
            }
        }
    }
    return base;
}

/* unary: ('-' | 'not' | '~') unary | postfix */
static Node *parse_unary(Parser *p) {
    int line = cur(p)->line;
    if (at(p, TOK_MINUS) || at(p, TOK_NOT) || at(p, TOK_TILDE)) {
        int op = cur(p)->type;
        p->pos++;
        Node *n = new_node(NODE_UNARY_EXPR, line);
        n->unary.op      = op;
        n->unary.operand = parse_unary(p);
        return n;
    }
    return parse_postfix(p);
}

/* multiplication: unary (('*' | '/' | '%') unary)* */
static Node *parse_multiplication(Parser *p) {
    Node *left = parse_unary(p);
    while (at(p, TOK_STAR) || at(p, TOK_SLASH) || at(p, TOK_PERCENT)) {
        int op = cur(p)->type;
        int line = cur(p)->line;
        p->pos++;
        Node *n  = new_node(NODE_BINARY_EXPR, line);
        n->binary.op    = op;
        n->binary.left  = left;
        n->binary.right = parse_unary(p);
        left = n;
    }
    return left;
}

/* addition: multiplication (('+' | '-') multiplication)* */
static Node *parse_addition(Parser *p) {
    Node *left = parse_multiplication(p);
    while (at(p, TOK_PLUS) || at(p, TOK_MINUS)) {
        int op = cur(p)->type;
        int line = cur(p)->line;
        p->pos++;
        Node *n  = new_node(NODE_BINARY_EXPR, line);
        n->binary.op    = op;
        n->binary.left  = left;
        n->binary.right = parse_multiplication(p);
        left = n;
    }
    return left;
}

/* shift: addition (('<<' | '>>') addition)* */
static Node *parse_shift(Parser *p) {
    Node *left = parse_addition(p);
    while (at(p, TOK_SHL) || at(p, TOK_SHR)) {
        int op = cur(p)->type;
        int line = cur(p)->line;
        p->pos++;
        Node *n  = new_node(NODE_BINARY_EXPR, line);
        n->binary.op    = op;
        n->binary.left  = left;
        n->binary.right = parse_addition(p);
        left = n;
    }
    return left;
}

/* comparison: shift (('==' | '!=' | '<' | '>' | '<=' | '>=') shift)? */
static Node *parse_comparison(Parser *p) {
    Node *left = parse_shift(p);
    if (at(p, TOK_EQ) || at(p, TOK_NEQ) ||
        at(p, TOK_LT) || at(p, TOK_GT)  ||
        at(p, TOK_LEQ)|| at(p, TOK_GEQ)) {
        int op = cur(p)->type;
        int line = cur(p)->line;
        p->pos++;
        Node *n  = new_node(NODE_BINARY_EXPR, line);
        n->binary.op    = op;
        n->binary.left  = left;
        n->binary.right = parse_shift(p);
        return n;
    }
    return left;
}

/* bitand: comparison ('&' comparison)* */
static Node *parse_bitand(Parser *p) {
    Node *left = parse_comparison(p);
    while (at(p, TOK_AMP)) {
        int op = cur(p)->type;
        int line = cur(p)->line;
        p->pos++;
        Node *n  = new_node(NODE_BINARY_EXPR, line);
        n->binary.op    = op;
        n->binary.left  = left;
        n->binary.right = parse_comparison(p);
        left = n;
    }
    return left;
}

/* bitxor: bitand ('^' bitand)* */
static Node *parse_bitxor(Parser *p) {
    Node *left = parse_bitand(p);
    while (at(p, TOK_CARET)) {
        int op = cur(p)->type;
        int line = cur(p)->line;
        p->pos++;
        Node *n  = new_node(NODE_BINARY_EXPR, line);
        n->binary.op    = op;
        n->binary.left  = left;
        n->binary.right = parse_bitand(p);
        left = n;
    }
    return left;
}

/* bitor: bitxor ('|' bitxor)* */
static Node *parse_bitor(Parser *p) {
    Node *left = parse_bitxor(p);
    while (at(p, TOK_PIPE)) {
        int op = cur(p)->type;
        int line = cur(p)->line;
        p->pos++;
        Node *n  = new_node(NODE_BINARY_EXPR, line);
        n->binary.op    = op;
        n->binary.left  = left;
        n->binary.right = parse_bitxor(p);
        left = n;
    }
    return left;
}

/* expr: bitor (('and' | 'or') bitor)* */
static Node *parse_expr(Parser *p) {
    Node *left = parse_bitor(p);
    while (at(p, TOK_AND) || at(p, TOK_OR)) {
        int op = cur(p)->type;
        int line = cur(p)->line;
        p->pos++;
        Node *n  = new_node(NODE_BINARY_EXPR, line);
        n->binary.op    = op;
        n->binary.left  = left;
        n->binary.right = parse_bitor(p);
        left = n;
    }
    return left;
}

/* ------------------------------------------------------------------ */
/*  Block                                                              */
/* ------------------------------------------------------------------ */

static Node *parse_block(Parser *p) {
    int line = cur(p)->line;
    eat(p, TOK_INDENT);
    Node **stmts = NULL;
    int count = 0, cap = 0;

    while (!at(p, TOK_DEDENT) && !at(p, TOK_EOF)) {
        skip_newlines(p);
        if (at(p, TOK_DEDENT) || at(p, TOK_EOF)) break;
        if (count >= cap) {
            cap = cap ? cap * 2 : 8;
            stmts = realloc(stmts, cap * sizeof(Node *));
        }
        p->had_error = 0;
        stmts[count++] = parse_stmt(p);
        if (p->had_error) {
            synchronize(p);
        }
    }
    eat(p, TOK_DEDENT);

    Node *n = new_node(NODE_BLOCK, line);
    n->block.stmts = stmts;
    n->block.count = count;
    return n;
}

/* ------------------------------------------------------------------ */
/*  Statements                                                         */
/* ------------------------------------------------------------------ */

static Node *parse_var_decl(Parser *p) {
    int line = cur(p)->line;
    eat(p, TOK_LET);
    char *name = str_dup(eat(p, TOK_IDENT)->value);
    eat(p, TOK_COLON);
    HtbType dt = parse_type(p);
    eat(p, TOK_ASSIGN);
    Node *init = parse_expr(p);
    eat(p, TOK_NEWLINE);

    Node *n = new_node(NODE_VAR_DECL, line);
    n->var_decl.name      = name;
    n->var_decl.decl_type = dt;
    n->var_decl.init      = init;
    return n;
}

static Node *parse_if_stmt(Parser *p) {
    int line = cur(p)->line;

    /* accept both 'if' and 'elif' — the parser calls this recursively
       for elif chains.  In the AST, elif is just a nested IfStmt. */
    if (at(p, TOK_IF)) eat(p, TOK_IF);
    else                eat(p, TOK_ELIF);

    Node *cond = parse_expr(p);
    eat(p, TOK_COLON);
    eat(p, TOK_NEWLINE);
    Node *then_b = parse_block(p);
    Node *else_b = NULL;

    skip_newlines(p);
    if (at(p, TOK_ELIF)) {
        /* elif → recursive call produces a nested IfStmt.
           Wrap it in a Block so the AST shape is consistent:
           else_block is always a Block node. */
        Node *elif_if = parse_if_stmt(p);  /* recurse */
        Node *wrapper = new_node(NODE_BLOCK, elif_if->line);
        wrapper->block.stmts = malloc(sizeof(Node *));
        wrapper->block.stmts[0] = elif_if;
        wrapper->block.count = 1;
        else_b = wrapper;
    } else if (at(p, TOK_ELSE)) {
        eat(p, TOK_ELSE);
        eat(p, TOK_COLON);
        eat(p, TOK_NEWLINE);
        else_b = parse_block(p);
    }

    Node *n = new_node(NODE_IF_STMT, line);
    n->if_stmt.cond       = cond;
    n->if_stmt.then_block = then_b;
    n->if_stmt.else_block = else_b;
    return n;
}

static Node *parse_while_stmt(Parser *p) {
    int line = cur(p)->line;
    eat(p, TOK_WHILE);
    Node *cond = parse_expr(p);
    eat(p, TOK_COLON);
    eat(p, TOK_NEWLINE);
    Node *body = parse_block(p);

    Node *n = new_node(NODE_WHILE_STMT, line);
    n->while_stmt.cond = cond;
    n->while_stmt.body = body;
    return n;
}

/* for <var> in range(<start>, <end>):
       <body>

   The parser reads a specific syntax: the 'range(start, end)' form.
   This gives us clear start/end expressions for codegen to emit
   an init-compare-increment loop. */
static Node *parse_for_stmt(Parser *p) {
    int line = cur(p)->line;
    eat(p, TOK_FOR);
    char *var = str_dup(eat(p, TOK_IDENT)->value);
    eat(p, TOK_IN);
    eat(p, TOK_RANGE);
    eat(p, TOK_LPAREN);
    Node *start = parse_expr(p);
    eat(p, TOK_COMMA);
    Node *end = parse_expr(p);
    eat(p, TOK_RPAREN);
    eat(p, TOK_COLON);
    eat(p, TOK_NEWLINE);
    Node *body = parse_block(p);

    Node *n = new_node(NODE_FOR_STMT, line);
    n->for_stmt.var   = var;
    n->for_stmt.start = start;
    n->for_stmt.end   = end;
    n->for_stmt.body  = body;
    return n;
}

static Node *parse_return_stmt(Parser *p) {
    int line = cur(p)->line;
    eat(p, TOK_RETURN);

    /* bare 'return' in void functions — no expression follows */
    Node *val = NULL;
    if (!at(p, TOK_NEWLINE)) {
        val = parse_expr(p);
    }
    eat(p, TOK_NEWLINE);

    Node *n = new_node(NODE_RETURN_STMT, line);
    n->return_stmt.value = val;
    return n;
}

static Node *parse_print_stmt(Parser *p) {
    int line = cur(p)->line;
    eat(p, TOK_PRINT);
    eat(p, TOK_LPAREN);
    Node *val = parse_expr(p);
    eat(p, TOK_RPAREN);
    eat(p, TOK_NEWLINE);

    Node *n = new_node(NODE_PRINT_STMT, line);
    n->print_stmt.value = val;
    return n;
}

/* assign or expr-statement (function call) */
static Node *parse_assign_or_expr(Parser *p) {
    int line = cur(p)->line;

    /* look ahead: IDENT '=' → simple assignment */
    if (at(p, TOK_IDENT) && p->pos + 1 < p->count &&
        p->tokens[p->pos + 1].type == TOK_ASSIGN) {
        char *name = str_dup(eat(p, TOK_IDENT)->value);
        eat(p, TOK_ASSIGN);
        Node *val = parse_expr(p);
        eat(p, TOK_NEWLINE);

        Node *n = new_node(NODE_ASSIGN, line);
        n->assign.name  = name;
        n->assign.value = val;
        return n;
    }

    /* parse a full expression — might be plain expr or arr[i] = val */
    Node *expr = parse_expr(p);

    /* index assignment: expr[idx] followed by '=' */
    if (expr->kind == NODE_INDEX_EXPR && at(p, TOK_ASSIGN)) {
        eat(p, TOK_ASSIGN);
        Node *val = parse_expr(p);
        eat(p, TOK_NEWLINE);
        Node *n = new_node(NODE_INDEX_ASSIGN, line);
        n->index_assign.array = expr->index.array;
        n->index_assign.idx   = expr->index.idx;
        n->index_assign.value = val;
        free(expr);  /* children moved to index_assign node */
        return n;
    }

    /* field assignment: expr.field followed by '=' */
    if (expr->kind == NODE_FIELD_EXPR && at(p, TOK_ASSIGN)) {
        eat(p, TOK_ASSIGN);
        Node *val = parse_expr(p);
        eat(p, TOK_NEWLINE);
        Node *n = new_node(NODE_FIELD_ASSIGN, line);
        n->field_assign.object = expr->field.object;
        n->field_assign.field  = expr->field.field;
        n->field_assign.value  = val;
        free(expr);  /* children moved to field_assign node */
        return n;
    }

    /* otherwise it's an expression statement (e.g. function call) */
    eat(p, TOK_NEWLINE);

    Node *n = new_node(NODE_EXPR_STMT, line);
    n->expr_stmt.expr = expr;
    return n;
}

static Node *parse_stmt(Parser *p) {
    skip_newlines(p);
    switch (cur(p)->type) {
        case TOK_LET:      return parse_var_decl(p);
        case TOK_IF:       return parse_if_stmt(p);
        case TOK_WHILE:    return parse_while_stmt(p);
        case TOK_FOR:      return parse_for_stmt(p);
        case TOK_RETURN:   return parse_return_stmt(p);
        case TOK_PRINT:    return parse_print_stmt(p);
        case TOK_BREAK: {
            int line = cur(p)->line;
            eat(p, TOK_BREAK);
            eat(p, TOK_NEWLINE);
            return new_node(NODE_BREAK_STMT, line);
        }
        case TOK_CONTINUE: {
            int line = cur(p)->line;
            eat(p, TOK_CONTINUE);
            eat(p, TOK_NEWLINE);
            return new_node(NODE_CONTINUE_STMT, line);
        }
        default:           return parse_assign_or_expr(p);
    }
}

/* ------------------------------------------------------------------ */
/*  Struct declaration                                                 */
/* ------------------------------------------------------------------ */

static Node *parse_struct_decl(Parser *p) {
    int line = cur(p)->line;
    eat(p, TOK_STRUCT);
    char *name = str_dup(eat(p, TOK_IDENT)->value);
    eat(p, TOK_COLON);
    eat(p, TOK_NEWLINE);

    eat(p, TOK_INDENT);
    Param *fields = NULL;
    int fc = 0, fcap = 0;
    while (!at(p, TOK_DEDENT) && !at(p, TOK_EOF)) {
        skip_newlines(p);
        if (at(p, TOK_DEDENT) || at(p, TOK_EOF)) break;
        if (fc >= fcap) {
            fcap = fcap ? fcap * 2 : 4;
            fields = realloc(fields, fcap * sizeof(Param));
        }
        fields[fc].name = str_dup(eat(p, TOK_IDENT)->value);
        eat(p, TOK_COLON);
        fields[fc].type = parse_type(p);
        fc++;
        eat(p, TOK_NEWLINE);
    }
    eat(p, TOK_DEDENT);

    Node *n = new_node(NODE_STRUCT_DECL, line);
    n->struct_decl.def.name        = name;
    n->struct_decl.def.fields      = fields;
    n->struct_decl.def.field_count = fc;
    return n;
}

/* ------------------------------------------------------------------ */
/*  Function declaration                                               */
/* ------------------------------------------------------------------ */

static Node *parse_func_decl(Parser *p) {
    int line = cur(p)->line;
    eat(p, TOK_FN);
    char *name = str_dup(eat(p, TOK_IDENT)->value);
    eat(p, TOK_LPAREN);

    Param *params = NULL;
    int pc = 0, pcap = 0;
    if (!at(p, TOK_RPAREN)) {
        do {
            if (pc >= pcap) {
                pcap = pcap ? pcap * 2 : 4;
                params = realloc(params, pcap * sizeof(Param));
            }
            params[pc].name = str_dup(eat(p, TOK_IDENT)->value);
            eat(p, TOK_COLON);
            params[pc].type = parse_type(p);
            pc++;
        } while (match_tok(p, TOK_COMMA));
    }
    eat(p, TOK_RPAREN);

    /* return type is optional — if no '->' is present, default to void */
    HtbType ret = make_type(TYPE_VOID);
    if (match_tok(p, TOK_ARROW)) {
        ret = parse_type(p);
    }
    eat(p, TOK_COLON);
    eat(p, TOK_NEWLINE);
    Node *body = parse_block(p);

    Node *n = new_node(NODE_FUNC_DECL, line);
    n->func_decl.name        = name;
    n->func_decl.params      = params;
    n->func_decl.param_count = pc;
    n->func_decl.return_type = ret;
    n->func_decl.body        = body;
    return n;
}

/* ------------------------------------------------------------------ */
/*  Program (top level)                                                */
/* ------------------------------------------------------------------ */

Node *parse(TokenArray tokens, ErrorList *errors) {
    Parser p = { tokens.tokens, tokens.count, 0, errors, 0 };

    Node **decls = NULL;
    int count = 0, cap = 0;

    skip_newlines(&p);
    while (!at(&p, TOK_EOF)) {
        if (count >= cap) {
            cap = cap ? cap * 2 : 8;
            decls = realloc(decls, cap * sizeof(Node *));
        }
        if (at(&p, TOK_IMPORT)) {
            int line = cur(&p)->line;
            eat(&p, TOK_IMPORT);
            char *name = str_dup(eat(&p, TOK_IDENT)->value);
            eat(&p, TOK_NEWLINE);
            Node *n = new_node(NODE_IMPORT, line);
            n->import_stmt.module_name = name;
            decls[count++] = n;
        } else if (at(&p, TOK_STRUCT))
            decls[count++] = parse_struct_decl(&p);
        else if (at(&p, TOK_FN))
            decls[count++] = parse_func_decl(&p);
        else
            decls[count++] = parse_stmt(&p);
        skip_newlines(&p);
    }

    Node *prog = new_node(NODE_PROGRAM, 1);
    prog->program.decls = decls;
    prog->program.count = count;
    return prog;
}
