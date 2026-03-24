#include "semantic.h"
#include "lexer.h"   /* for TokenType constants used as binary op tags */

/* ------------------------------------------------------------------ */
/*  Symbol table                                                       */
/* ------------------------------------------------------------------ */

#define MAX_SYMBOLS 256

typedef struct {
    char    name[128];
    HtbType type;

    /* only for functions */
    int      is_func;
    HtbType  return_type;
    Param   *params;
    int      param_count;
} Symbol;

typedef struct {
    Symbol entries[MAX_SYMBOLS];
    int    count;
} Scope;

typedef struct {
    Scope   global;
    Scope   local;
    int     in_function;
    HtbType current_return_type;
    int     loop_depth;   /* > 0 when inside a while/for body */
} SemCtx;

/* ------------------------------------------------------------------ */
/*  Symbol helpers                                                     */
/* ------------------------------------------------------------------ */

static Symbol *scope_find(Scope *s, const char *name) {
    for (int i = 0; i < s->count; i++)
        if (strcmp(s->entries[i].name, name) == 0)
            return &s->entries[i];
    return NULL;
}

static Symbol *ctx_find(SemCtx *ctx, const char *name) {
    if (ctx->in_function) {
        Symbol *s = scope_find(&ctx->local, name);
        if (s) return s;
    }
    return scope_find(&ctx->global, name);
}

static void scope_add(Scope *s, int line, const char *name, HtbType type) {
    if (scope_find(s, name))
        error(line, "redeclaration of '%s'", name);
    if (s->count >= MAX_SYMBOLS)
        error(line, "too many symbols in scope");
    Symbol *sym = &s->entries[s->count++];
    strncpy(sym->name, name, sizeof(sym->name) - 1);
    sym->type    = type;
    sym->is_func = 0;
}

static void scope_add_func(Scope *s, int line, const char *name,
                            HtbType ret, Param *params, int pc) {
    if (scope_find(s, name))
        error(line, "redeclaration of function '%s'", name);
    if (s->count >= MAX_SYMBOLS)
        error(line, "too many symbols in scope");
    Symbol *sym = &s->entries[s->count++];
    strncpy(sym->name, name, sizeof(sym->name) - 1);
    sym->type        = ret;
    sym->is_func     = 1;
    sym->return_type = ret;
    sym->params      = params;
    sym->param_count = pc;
}

/* ------------------------------------------------------------------ */
/*  Forward declarations                                               */
/* ------------------------------------------------------------------ */

static void check_node(SemCtx *ctx, Node *n);
static void check_expr(SemCtx *ctx, Node *n);

/* ------------------------------------------------------------------ */
/*  Expression type checking                                           */
/* ------------------------------------------------------------------ */

static void check_expr(SemCtx *ctx, Node *n) {
    switch (n->kind) {

    case NODE_INT_LIT:
        n->type = TYPE_INT;
        break;

    case NODE_STR_LIT:
        n->type = TYPE_STR;
        break;

    case NODE_BOOL_LIT:
        n->type = TYPE_BOOL;
        break;

    case NODE_IDENT: {
        Symbol *s = ctx_find(ctx, n->ident.name);
        if (!s) error(n->line, "undeclared variable '%s'", n->ident.name);
        if (s->is_func) error(n->line, "'%s' is a function, not a variable", n->ident.name);
        n->type = s->type;
        break;
    }

    case NODE_CALL_EXPR: {
        Symbol *s = ctx_find(ctx, n->call.name);
        if (!s) error(n->line, "undeclared function '%s'", n->call.name);
        if (!s->is_func) error(n->line, "'%s' is not a function", n->call.name);
        if (n->call.arg_count != s->param_count)
            error(n->line, "'%s' expects %d arguments, got %d",
                  n->call.name, s->param_count, n->call.arg_count);
        for (int i = 0; i < n->call.arg_count; i++) {
            check_expr(ctx, n->call.args[i]);
            if (n->call.args[i]->type != s->params[i].type)
                error(n->line,
                      "argument %d of '%s': expected %s, got %s",
                      i + 1, n->call.name,
                      type_name(s->params[i].type),
                      type_name(n->call.args[i]->type));
        }
        n->type = s->return_type;
        break;
    }

    case NODE_UNARY_EXPR:
        check_expr(ctx, n->unary.operand);
        if (n->unary.op == TOK_MINUS) {
            if (n->unary.operand->type != TYPE_INT)
                error(n->line, "unary '-' requires int operand");
            n->type = TYPE_INT;
        } else if (n->unary.op == TOK_NOT) {
            if (n->unary.operand->type != TYPE_BOOL &&
                n->unary.operand->type != TYPE_INT)
                error(n->line, "'not' requires bool or int operand");
            n->type = TYPE_BOOL;
        }
        break;

    case NODE_BINARY_EXPR: {
        check_expr(ctx, n->binary.left);
        check_expr(ctx, n->binary.right);
        HtbType lt = n->binary.left->type;
        HtbType rt = n->binary.right->type;
        int op = n->binary.op;

        /* arithmetic: int OP int -> int */
        if (op == TOK_PLUS || op == TOK_MINUS ||
            op == TOK_STAR || op == TOK_SLASH || op == TOK_PERCENT) {
            if (lt != TYPE_INT || rt != TYPE_INT)
                error(n->line, "arithmetic requires int operands, got %s and %s",
                      type_name(lt), type_name(rt));
            n->type = TYPE_INT;
        }
        /* comparison: int OP int -> bool */
        else if (op == TOK_LT || op == TOK_GT ||
                 op == TOK_LEQ || op == TOK_GEQ) {
            if (lt != TYPE_INT || rt != TYPE_INT)
                error(n->line, "comparison requires int operands");
            n->type = TYPE_BOOL;
        }
        /* equality: same type -> bool */
        else if (op == TOK_EQ || op == TOK_NEQ) {
            if (lt != rt)
                error(n->line, "equality requires matching types, got %s and %s",
                      type_name(lt), type_name(rt));
            n->type = TYPE_BOOL;
        }
        /* logical: bool OP bool -> bool */
        else if (op == TOK_AND || op == TOK_OR) {
            if ((lt != TYPE_BOOL && lt != TYPE_INT) ||
                (rt != TYPE_BOOL && rt != TYPE_INT))
                error(n->line, "'%s' requires bool or int operands",
                      op == TOK_AND ? "and" : "or");
            n->type = TYPE_BOOL;
        }
        break;
    }

    default:
        error(n->line, "unexpected node kind %d in expression", n->kind);
    }
}

/* ------------------------------------------------------------------ */
/*  Statement / declaration checking                                   */
/* ------------------------------------------------------------------ */

static void check_block(SemCtx *ctx, Node *blk) {
    for (int i = 0; i < blk->block.count; i++)
        check_node(ctx, blk->block.stmts[i]);
}

static void check_node(SemCtx *ctx, Node *n) {
    switch (n->kind) {

    case NODE_VAR_DECL: {
        check_expr(ctx, n->var_decl.init);
        if (n->var_decl.init->type != n->var_decl.decl_type)
            error(n->line, "type mismatch: variable '%s' declared as %s, initialised with %s",
                  n->var_decl.name,
                  type_name(n->var_decl.decl_type),
                  type_name(n->var_decl.init->type));
        Scope *s = ctx->in_function ? &ctx->local : &ctx->global;
        scope_add(s, n->line, n->var_decl.name, n->var_decl.decl_type);
        n->type = n->var_decl.decl_type;
        break;
    }

    case NODE_ASSIGN: {
        Symbol *sym = ctx_find(ctx, n->assign.name);
        if (!sym) error(n->line, "undeclared variable '%s'", n->assign.name);
        if (sym->is_func) error(n->line, "cannot assign to function '%s'", n->assign.name);
        check_expr(ctx, n->assign.value);
        if (n->assign.value->type != sym->type)
            error(n->line, "type mismatch: '%s' is %s, assigned %s",
                  n->assign.name, type_name(sym->type),
                  type_name(n->assign.value->type));
        n->type = sym->type;
        break;
    }

    case NODE_IF_STMT:
        check_expr(ctx, n->if_stmt.cond);
        if (n->if_stmt.cond->type != TYPE_BOOL && n->if_stmt.cond->type != TYPE_INT)
            error(n->line, "if condition must be bool or int, got %s",
                  type_name(n->if_stmt.cond->type));
        check_block(ctx, n->if_stmt.then_block);
        if (n->if_stmt.else_block)
            check_block(ctx, n->if_stmt.else_block);
        break;

    case NODE_WHILE_STMT:
        check_expr(ctx, n->while_stmt.cond);
        if (n->while_stmt.cond->type != TYPE_BOOL && n->while_stmt.cond->type != TYPE_INT)
            error(n->line, "while condition must be bool or int, got %s",
                  type_name(n->while_stmt.cond->type));
        ctx->loop_depth++;
        check_block(ctx, n->while_stmt.body);
        ctx->loop_depth--;
        break;

    case NODE_FOR_STMT: {
        /* for i in range(start, end): body
           - start and end must be int
           - declares 'i' as int in the local scope */
        check_expr(ctx, n->for_stmt.start);
        check_expr(ctx, n->for_stmt.end);
        if (n->for_stmt.start->type != TYPE_INT)
            error(n->line, "range() start must be int, got %s",
                  type_name(n->for_stmt.start->type));
        if (n->for_stmt.end->type != TYPE_INT)
            error(n->line, "range() end must be int, got %s",
                  type_name(n->for_stmt.end->type));
        Scope *fs = ctx->in_function ? &ctx->local : &ctx->global;
        scope_add(fs, n->line, n->for_stmt.var, TYPE_INT);
        ctx->loop_depth++;
        check_block(ctx, n->for_stmt.body);
        ctx->loop_depth--;
        break;
    }

    case NODE_BREAK_STMT:
        if (ctx->loop_depth <= 0)
            error(n->line, "'break' outside of loop");
        break;

    case NODE_CONTINUE_STMT:
        if (ctx->loop_depth <= 0)
            error(n->line, "'continue' outside of loop");
        break;

    case NODE_RETURN_STMT:
        if (!ctx->in_function)
            error(n->line, "return outside of function");
        if (n->return_stmt.value == NULL) {
            /* bare 'return' — only valid in void functions */
            if (ctx->current_return_type != TYPE_VOID)
                error(n->line, "bare 'return' in function returning %s",
                      type_name(ctx->current_return_type));
        } else {
            /* 'return expr' — invalid in void functions */
            if (ctx->current_return_type == TYPE_VOID)
                error(n->line, "cannot return a value from void function");
            check_expr(ctx, n->return_stmt.value);
            if (n->return_stmt.value->type != ctx->current_return_type)
                error(n->line, "return type mismatch: expected %s, got %s",
                      type_name(ctx->current_return_type),
                      type_name(n->return_stmt.value->type));
        }
        break;

    case NODE_PRINT_STMT:
        check_expr(ctx, n->print_stmt.value);
        if (n->print_stmt.value->type != TYPE_INT &&
            n->print_stmt.value->type != TYPE_STR &&
            n->print_stmt.value->type != TYPE_BOOL)
            error(n->line, "print requires int, str, or bool argument");
        break;

    case NODE_EXPR_STMT:
        check_expr(ctx, n->expr_stmt.expr);
        break;

    case NODE_FUNC_DECL:
        /* handled in two-pass approach (see semantic_check) */
        break;

    default:
        error(n->line, "unexpected statement kind %d", n->kind);
    }
}

/* ------------------------------------------------------------------ */
/*  Top-level entry                                                    */
/* ------------------------------------------------------------------ */

void semantic_check(Node *program) {
    SemCtx ctx = {0};
    ctx.in_function = 0;

    /* Pass 1: register all function signatures in global scope */
    for (int i = 0; i < program->program.count; i++) {
        Node *d = program->program.decls[i];
        if (d->kind == NODE_FUNC_DECL) {
            scope_add_func(&ctx.global, d->line,
                           d->func_decl.name,
                           d->func_decl.return_type,
                           d->func_decl.params,
                           d->func_decl.param_count);
        }
    }

    /* Pass 2: type-check bodies */
    for (int i = 0; i < program->program.count; i++) {
        Node *d = program->program.decls[i];
        if (d->kind == NODE_FUNC_DECL) {
            /* open local scope */
            ctx.in_function = 1;
            ctx.local.count = 0;
            ctx.current_return_type = d->func_decl.return_type;

            /* add params to local scope */
            for (int j = 0; j < d->func_decl.param_count; j++) {
                scope_add(&ctx.local, d->line,
                          d->func_decl.params[j].name,
                          d->func_decl.params[j].type);
            }

            check_block(&ctx, d->func_decl.body);
            ctx.in_function = 0;
        } else {
            /* top-level statement */
            check_node(&ctx, d);
        }
    }
}
