#include "semantic.h"
#include "lexer.h"   /* for TokenType constants used as binary op tags */
#include "util.h"    /* for str_dup */

/* ------------------------------------------------------------------ */
/*  Symbol table                                                       */
/* ------------------------------------------------------------------ */

typedef struct {
    char    *name;
    HtbType type;

    /* only for functions */
    int      is_func;
    HtbType  return_type;
    Param   *params;
    int      param_count;
} Symbol;

typedef struct {
    Symbol *entries;
    int     count;
    int     capacity;
} Scope;

typedef struct {
    Scope  *scopes;
    int     depth;       /* number of active scopes; top = scopes[depth-1] */
    int     scope_cap;
    int     in_function;
    HtbType current_return_type;
    int     loop_depth;   /* > 0 when inside a while/for body */

    /* struct type registry */
    StructDef **struct_defs;
    int         struct_count;
    int         struct_cap;

    /* error accumulation */
    ErrorList *errors;
} SemCtx;

/* ------------------------------------------------------------------ */
/*  Symbol helpers                                                     */
/* ------------------------------------------------------------------ */

static void push_scope(SemCtx *ctx) {
    if (ctx->depth >= ctx->scope_cap) {
        ctx->scope_cap = ctx->scope_cap ? ctx->scope_cap * 2 : 8;
        ctx->scopes = realloc(ctx->scopes, ctx->scope_cap * sizeof(Scope));
    }
    Scope *s = &ctx->scopes[ctx->depth++];
    s->entries  = NULL;
    s->count    = 0;
    s->capacity = 0;
}

static void pop_scope(SemCtx *ctx) {
    ctx->depth--;
    Scope *s = &ctx->scopes[ctx->depth];
    for (int i = 0; i < s->count; i++)
        free(s->entries[i].name);
    free(s->entries);
    s->entries  = NULL;
    s->count    = 0;
    s->capacity = 0;
}

static Scope *current_scope(SemCtx *ctx) {
    return &ctx->scopes[ctx->depth - 1];
}

static Symbol *scope_find(Scope *s, const char *name) {
    for (int i = 0; i < s->count; i++)
        if (strcmp(s->entries[i].name, name) == 0)
            return &s->entries[i];
    return NULL;
}

static Symbol *ctx_find(SemCtx *ctx, const char *name) {
    for (int i = ctx->depth - 1; i >= 0; i--) {
        Symbol *s = scope_find(&ctx->scopes[i], name);
        if (s) return s;
    }
    return NULL;
}

static void scope_add(Scope *s, int line, const char *name, HtbType type,
                       ErrorList *errors) {
    if (scope_find(s, name)) {
        error_add(errors, line, "redeclaration of '%s'", name);
        return;
    }
    if (s->count >= s->capacity) {
        s->capacity = s->capacity ? s->capacity * 2 : 32;
        s->entries = realloc(s->entries, s->capacity * sizeof(Symbol));
    }
    Symbol *sym = &s->entries[s->count++];
    memset(sym, 0, sizeof(*sym));
    sym->name    = str_dup(name);
    sym->type    = type;
    sym->is_func = 0;
}

static void scope_add_func(Scope *s, int line, const char *name,
                            HtbType ret, Param *params, int pc,
                            ErrorList *errors) {
    if (scope_find(s, name)) {
        error_add(errors, line, "redeclaration of function '%s'", name);
        return;
    }
    if (s->count >= s->capacity) {
        s->capacity = s->capacity ? s->capacity * 2 : 32;
        s->entries = realloc(s->entries, s->capacity * sizeof(Symbol));
    }
    Symbol *sym = &s->entries[s->count++];
    memset(sym, 0, sizeof(*sym));
    sym->name        = str_dup(name);
    sym->type        = ret;
    sym->is_func     = 1;
    sym->return_type = ret;
    sym->params      = params;
    sym->param_count = pc;
}

/* ------------------------------------------------------------------ */
/*  Struct registry helpers                                            */
/* ------------------------------------------------------------------ */

static StructDef *find_struct(SemCtx *ctx, const char *name) {
    for (int i = 0; i < ctx->struct_count; i++)
        if (strcmp(ctx->struct_defs[i]->name, name) == 0)
            return ctx->struct_defs[i];
    return NULL;
}

static void register_struct(SemCtx *ctx, int line, StructDef *sdef) {
    if (find_struct(ctx, sdef->name)) {
        error_add(ctx->errors, line, "redeclaration of struct '%s'", sdef->name);
        return;
    }
    if (ctx->struct_count >= ctx->struct_cap) {
        ctx->struct_cap = ctx->struct_cap ? ctx->struct_cap * 2 : 32;
        ctx->struct_defs = realloc(ctx->struct_defs,
                                   ctx->struct_cap * sizeof(StructDef *));
    }
    ctx->struct_defs[ctx->struct_count++] = sdef;
}

/* Replace parser stub StructDefs with the real registered ones.
   Called on type annotations before they are used for comparison. */
static void resolve_type(SemCtx *ctx, HtbType *t, int line) {
    if (t->kind == TYPE_STRUCT && t->sdef) {
        StructDef *real = find_struct(ctx, t->sdef->name);
        if (!real) {
            error_add(ctx->errors, line, "undeclared struct type '%s'", t->sdef->name);
            return;
        }
        /* free parser stub before replacing with the real definition */
        free(t->sdef->name);
        free(t->sdef);
        t->sdef = real;
    } else if (t->kind == TYPE_ARRAY && t->elem) {
        resolve_type(ctx, t->elem, line);
    }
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
        n->type = make_type(TYPE_INT);
        break;

    case NODE_FLOAT_LIT:
        n->type = make_type(TYPE_FLOAT);
        break;

    case NODE_STR_LIT:
        n->type = make_type(TYPE_STR);
        break;

    case NODE_BOOL_LIT:
        n->type = make_type(TYPE_BOOL);
        break;

    case NODE_IDENT: {
        Symbol *s = ctx_find(ctx, n->ident.name);
        if (!s) {
            error_add(ctx->errors, n->line, "undeclared variable '%s'", n->ident.name);
            n->type = make_type(TYPE_INT);
            break;
        }
        if (s->is_func) {
            error_add(ctx->errors, n->line, "'%s' is a function, not a variable", n->ident.name);
            n->type = make_type(TYPE_INT);
            break;
        }
        n->type = s->type;
        break;
    }

    case NODE_CALL_EXPR: {
        /* special built-in: len(array) -> int */
        if (strcmp(n->call.name, "len") == 0) {
            if (n->call.arg_count != 1) {
                error_add(ctx->errors, n->line, "len() takes exactly 1 argument, got %d",
                      n->call.arg_count);
                n->type = make_type(TYPE_INT);
                break;
            }
            check_expr(ctx, n->call.args[0]);
            if (n->call.args[0]->type.kind != TYPE_ARRAY &&
                n->call.args[0]->type.kind != TYPE_STR)
                error_add(ctx->errors, n->line, "len() requires array or str argument, got %s",
                      type_name(n->call.args[0]->type));
            n->type = make_type(TYPE_INT);
            break;
        }
        /* built-in: exit(code) -> void (never returns) */
        if (strcmp(n->call.name, "exit") == 0) {
            if (n->call.arg_count != 1) {
                error_add(ctx->errors, n->line, "exit() takes exactly 1 argument, got %d",
                      n->call.arg_count);
                n->type = make_type(TYPE_VOID);
                break;
            }
            check_expr(ctx, n->call.args[0]);
            if (n->call.args[0]->type.kind != TYPE_INT)
                error_add(ctx->errors, n->line, "exit() requires int argument, got %s",
                      type_name(n->call.args[0]->type));
            n->type = make_type(TYPE_VOID);
            break;
        }
        /* built-in math: sqrt/sin/cos/floor/ceil(float) -> float */
        if (strcmp(n->call.name, "sqrt") == 0 ||
            strcmp(n->call.name, "sin") == 0 ||
            strcmp(n->call.name, "cos") == 0 ||
            strcmp(n->call.name, "floor") == 0 ||
            strcmp(n->call.name, "ceil") == 0) {
            if (n->call.arg_count != 1) {
                error_add(ctx->errors, n->line, "%s() takes exactly 1 argument, got %d",
                      n->call.name, n->call.arg_count);
                n->type = make_type(TYPE_FLOAT);
                break;
            }
            check_expr(ctx, n->call.args[0]);
            if (n->call.args[0]->type.kind != TYPE_FLOAT)
                error_add(ctx->errors, n->line, "%s() requires float argument, got %s",
                      n->call.name, type_name(n->call.args[0]->type));
            n->type = make_type(TYPE_FLOAT);
            break;
        }
        /* struct constructor: Name(arg1, arg2, ...) */
        StructDef *sdef = find_struct(ctx, n->call.name);
        if (sdef) {
            if (n->call.arg_count != sdef->field_count) {
                error_add(ctx->errors, n->line, "struct '%s' has %d fields, got %d arguments",
                      sdef->name, sdef->field_count, n->call.arg_count);
                n->type = make_struct_type(sdef);
                break;
            }
            for (int i = 0; i < n->call.arg_count; i++) {
                check_expr(ctx, n->call.args[i]);
                if (!type_eq(n->call.args[i]->type, sdef->fields[i].type))
                    error_add(ctx->errors, n->line,
                          "field '%s' of '%s': expected %s, got %s",
                          sdef->fields[i].name, sdef->name,
                          type_name(sdef->fields[i].type),
                          type_name(n->call.args[i]->type));
            }
            n->type = make_struct_type(sdef);
            break;
        }
        Symbol *s = ctx_find(ctx, n->call.name);
        if (!s) {
            error_add(ctx->errors, n->line, "undeclared function '%s'", n->call.name);
            n->type = make_type(TYPE_INT);
            break;
        }
        if (!s->is_func) {
            error_add(ctx->errors, n->line, "'%s' is not a function", n->call.name);
            n->type = make_type(TYPE_INT);
            break;
        }
        if (n->call.arg_count != s->param_count) {
            error_add(ctx->errors, n->line, "'%s' expects %d arguments, got %d",
                  n->call.name, s->param_count, n->call.arg_count);
            n->type = s->return_type;
            break;
        }
        for (int i = 0; i < n->call.arg_count; i++) {
            check_expr(ctx, n->call.args[i]);
            if (!type_eq(n->call.args[i]->type, s->params[i].type))
                error_add(ctx->errors, n->line,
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
            if (n->unary.operand->type.kind != TYPE_INT &&
                n->unary.operand->type.kind != TYPE_FLOAT)
                error_add(ctx->errors, n->line, "unary '-' requires int or float operand");
            n->type = n->unary.operand->type;
        } else if (n->unary.op == TOK_NOT) {
            if (n->unary.operand->type.kind != TYPE_BOOL &&
                n->unary.operand->type.kind != TYPE_INT)
                error_add(ctx->errors, n->line, "'not' requires bool or int operand");
            n->type = make_type(TYPE_BOOL);
        } else if (n->unary.op == TOK_TILDE) {
            if (n->unary.operand->type.kind != TYPE_INT)
                error_add(ctx->errors, n->line, "'~' requires int operand");
            n->type = make_type(TYPE_INT);
        }
        break;

    case NODE_BINARY_EXPR: {
        check_expr(ctx, n->binary.left);
        check_expr(ctx, n->binary.right);
        HtbType lt = n->binary.left->type;
        HtbType rt = n->binary.right->type;
        int op = n->binary.op;

        /* arithmetic: int OP int -> int, float OP float -> float, str + str -> str */
        if (op == TOK_PLUS || op == TOK_MINUS ||
            op == TOK_STAR || op == TOK_SLASH) {
            if (op == TOK_PLUS && lt.kind == TYPE_STR && rt.kind == TYPE_STR)
                n->type = make_type(TYPE_STR);
            else if (lt.kind == TYPE_FLOAT && rt.kind == TYPE_FLOAT)
                n->type = make_type(TYPE_FLOAT);
            else if (lt.kind == TYPE_INT && rt.kind == TYPE_INT)
                n->type = make_type(TYPE_INT);
            else {
                error_add(ctx->errors, n->line, "arithmetic requires matching int or float operands, got %s and %s",
                      type_name(lt), type_name(rt));
                n->type = make_type(TYPE_INT);
            }
        }
        else if (op == TOK_PERCENT) {
            if (lt.kind != TYPE_INT || rt.kind != TYPE_INT)
                error_add(ctx->errors, n->line, "modulo requires int operands, got %s and %s",
                      type_name(lt), type_name(rt));
            n->type = make_type(TYPE_INT);
        }
        /* comparison: int/float OP int/float -> bool */
        else if (op == TOK_LT || op == TOK_GT ||
                 op == TOK_LEQ || op == TOK_GEQ) {
            if (!((lt.kind == TYPE_INT && rt.kind == TYPE_INT) ||
                  (lt.kind == TYPE_FLOAT && rt.kind == TYPE_FLOAT)))
                error_add(ctx->errors, n->line, "comparison requires matching int or float operands");
            n->type = make_type(TYPE_BOOL);
        }
        /* equality: same type -> bool */
        else if (op == TOK_EQ || op == TOK_NEQ) {
            if (!type_eq(lt, rt))
                error_add(ctx->errors, n->line, "equality requires matching types, got %s and %s",
                      type_name(lt), type_name(rt));
            n->type = make_type(TYPE_BOOL);
        }
        /* logical: bool OP bool -> bool */
        else if (op == TOK_AND || op == TOK_OR) {
            if ((lt.kind != TYPE_BOOL && lt.kind != TYPE_INT) ||
                (rt.kind != TYPE_BOOL && rt.kind != TYPE_INT))
                error_add(ctx->errors, n->line, "'%s' requires bool or int operands",
                      op == TOK_AND ? "and" : "or");
            n->type = make_type(TYPE_BOOL);
        }
        /* bitwise: int OP int -> int */
        else if (op == TOK_AMP || op == TOK_PIPE || op == TOK_CARET ||
                 op == TOK_SHL || op == TOK_SHR) {
            if (lt.kind != TYPE_INT || rt.kind != TYPE_INT)
                error_add(ctx->errors, n->line, "bitwise operator requires int operands, got %s and %s",
                      type_name(lt), type_name(rt));
            n->type = make_type(TYPE_INT);
        }
        break;
    }

    case NODE_ARRAY_LIT: {
        /* [expr, expr, ...] — all elements must have the same type */
        if (n->array_lit.count == 0) {
            error_add(ctx->errors, n->line, "empty array literal (cannot infer element type)");
            n->type = make_type(TYPE_INT);
            break;
        }
        check_expr(ctx, n->array_lit.elems[0]);
        HtbType elem_type = n->array_lit.elems[0]->type;
        for (int i = 1; i < n->array_lit.count; i++) {
            check_expr(ctx, n->array_lit.elems[i]);
            if (!type_eq(n->array_lit.elems[i]->type, elem_type))
                error_add(ctx->errors, n->line,
                      "array element %d: expected %s, got %s",
                      i, type_name(elem_type),
                      type_name(n->array_lit.elems[i]->type));
        }
        n->type = make_array_type(elem_type);
        break;
    }

    case NODE_INDEX_EXPR: {
        /* array[index] or str[index] */
        check_expr(ctx, n->index.array);
        check_expr(ctx, n->index.idx);
        if (n->index.array->type.kind == TYPE_STR) {
            if (n->index.idx->type.kind != TYPE_INT)
                error_add(ctx->errors, n->line, "string index must be int, got %s",
                      type_name(n->index.idx->type));
            n->type = make_type(TYPE_STR);
            break;
        }
        if (n->index.array->type.kind != TYPE_ARRAY) {
            error_add(ctx->errors, n->line, "indexing requires an array, got %s",
                  type_name(n->index.array->type));
            n->type = make_type(TYPE_INT);
            break;
        }
        if (n->index.idx->type.kind != TYPE_INT)
            error_add(ctx->errors, n->line, "array index must be int, got %s",
                  type_name(n->index.idx->type));
        n->type = *n->index.array->type.elem;
        break;
    }

    case NODE_FIELD_EXPR: {
        /* object.field — object must be struct type */
        check_expr(ctx, n->field.object);
        if (n->field.object->type.kind != TYPE_STRUCT) {
            error_add(ctx->errors, n->line, "field access requires a struct, got %s",
                  type_name(n->field.object->type));
            n->type = make_type(TYPE_INT);
            break;
        }
        StructDef *sdef = n->field.object->type.sdef;
        int found = 0;
        for (int i = 0; i < sdef->field_count; i++) {
            if (strcmp(sdef->fields[i].name, n->field.field) == 0) {
                n->type = sdef->fields[i].type;
                n->field.field_idx = i;
                found = 1;
                break;
            }
        }
        if (!found) {
            error_add(ctx->errors, n->line, "struct '%s' has no field '%s'",
                  sdef->name, n->field.field);
            n->type = make_type(TYPE_INT);
        }
        break;
    }

    default:
        error_add(ctx->errors, n->line, "unexpected node kind %d in expression", n->kind);
        n->type = make_type(TYPE_INT);
    }
}

/* ------------------------------------------------------------------ */
/*  Statement / declaration checking                                   */
/* ------------------------------------------------------------------ */

static void check_block(SemCtx *ctx, Node *blk) {
    push_scope(ctx);
    for (int i = 0; i < blk->block.count; i++)
        check_node(ctx, blk->block.stmts[i]);
    pop_scope(ctx);
}

static void check_node(SemCtx *ctx, Node *n) {
    switch (n->kind) {

    case NODE_VAR_DECL: {
        resolve_type(ctx, &n->var_decl.decl_type, n->line);
        check_expr(ctx, n->var_decl.init);
        if (!type_eq(n->var_decl.init->type, n->var_decl.decl_type))
            error_add(ctx->errors, n->line, "type mismatch: variable '%s' declared as %s, initialised with %s",
                  n->var_decl.name,
                  type_name(n->var_decl.decl_type),
                  type_name(n->var_decl.init->type));
        scope_add(current_scope(ctx), n->line, n->var_decl.name, n->var_decl.decl_type, ctx->errors);
        n->type = n->var_decl.decl_type;
        break;
    }

    case NODE_ASSIGN: {
        Symbol *sym = ctx_find(ctx, n->assign.name);
        if (!sym) {
            error_add(ctx->errors, n->line, "undeclared variable '%s'", n->assign.name);
            return;
        }
        if (sym->is_func) {
            error_add(ctx->errors, n->line, "cannot assign to function '%s'", n->assign.name);
            return;
        }
        check_expr(ctx, n->assign.value);
        if (!type_eq(n->assign.value->type, sym->type))
            error_add(ctx->errors, n->line, "type mismatch: '%s' is %s, assigned %s",
                  n->assign.name, type_name(sym->type),
                  type_name(n->assign.value->type));
        n->type = sym->type;
        break;
    }

    case NODE_INDEX_ASSIGN: {
        /* arr[idx] = value */
        check_expr(ctx, n->index_assign.array);
        check_expr(ctx, n->index_assign.idx);
        check_expr(ctx, n->index_assign.value);
        if (n->index_assign.array->type.kind != TYPE_ARRAY) {
            error_add(ctx->errors, n->line, "indexing requires an array, got %s",
                  type_name(n->index_assign.array->type));
            return;
        }
        if (n->index_assign.idx->type.kind != TYPE_INT)
            error_add(ctx->errors, n->line, "array index must be int, got %s",
                  type_name(n->index_assign.idx->type));
        HtbType elem_type = *n->index_assign.array->type.elem;
        if (!type_eq(n->index_assign.value->type, elem_type))
            error_add(ctx->errors, n->line, "array element type is %s, assigned %s",
                  type_name(elem_type),
                  type_name(n->index_assign.value->type));
        break;
    }

    case NODE_FIELD_ASSIGN: {
        /* obj.field = value */
        check_expr(ctx, n->field_assign.object);
        check_expr(ctx, n->field_assign.value);
        if (n->field_assign.object->type.kind != TYPE_STRUCT) {
            error_add(ctx->errors, n->line, "field assignment requires a struct, got %s",
                  type_name(n->field_assign.object->type));
            return;
        }
        StructDef *sdef = n->field_assign.object->type.sdef;
        int found = 0;
        for (int i = 0; i < sdef->field_count; i++) {
            if (strcmp(sdef->fields[i].name, n->field_assign.field) == 0) {
                if (!type_eq(n->field_assign.value->type, sdef->fields[i].type))
                    error_add(ctx->errors, n->line, "field '%s' of '%s' is %s, assigned %s",
                          n->field_assign.field, sdef->name,
                          type_name(sdef->fields[i].type),
                          type_name(n->field_assign.value->type));
                n->field_assign.field_idx = i;
                found = 1;
                break;
            }
        }
        if (!found)
            error_add(ctx->errors, n->line, "struct '%s' has no field '%s'",
                  sdef->name, n->field_assign.field);
        break;
    }

    case NODE_IF_STMT:
        check_expr(ctx, n->if_stmt.cond);
        if (n->if_stmt.cond->type.kind != TYPE_BOOL &&
            n->if_stmt.cond->type.kind != TYPE_INT)
            error_add(ctx->errors, n->line, "if condition must be bool or int, got %s",
                  type_name(n->if_stmt.cond->type));
        check_block(ctx, n->if_stmt.then_block);
        if (n->if_stmt.else_block)
            check_block(ctx, n->if_stmt.else_block);
        break;

    case NODE_WHILE_STMT:
        check_expr(ctx, n->while_stmt.cond);
        if (n->while_stmt.cond->type.kind != TYPE_BOOL &&
            n->while_stmt.cond->type.kind != TYPE_INT)
            error_add(ctx->errors, n->line, "while condition must be bool or int, got %s",
                  type_name(n->while_stmt.cond->type));
        ctx->loop_depth++;
        check_block(ctx, n->while_stmt.body);
        ctx->loop_depth--;
        break;

    case NODE_FOR_STMT: {
        check_expr(ctx, n->for_stmt.start);
        check_expr(ctx, n->for_stmt.end);
        if (n->for_stmt.start->type.kind != TYPE_INT)
            error_add(ctx->errors, n->line, "range() start must be int, got %s",
                  type_name(n->for_stmt.start->type));
        if (n->for_stmt.end->type.kind != TYPE_INT)
            error_add(ctx->errors, n->line, "range() end must be int, got %s",
                  type_name(n->for_stmt.end->type));
        push_scope(ctx);
        scope_add(current_scope(ctx), n->line, n->for_stmt.var, make_type(TYPE_INT), ctx->errors);
        ctx->loop_depth++;
        check_block(ctx, n->for_stmt.body);
        ctx->loop_depth--;
        pop_scope(ctx);
        break;
    }

    case NODE_BREAK_STMT:
        if (ctx->loop_depth <= 0)
            error_add(ctx->errors, n->line, "'break' outside of loop");
        break;

    case NODE_CONTINUE_STMT:
        if (ctx->loop_depth <= 0)
            error_add(ctx->errors, n->line, "'continue' outside of loop");
        break;

    case NODE_RETURN_STMT:
        if (!ctx->in_function) {
            error_add(ctx->errors, n->line, "return outside of function");
            break;
        }
        if (n->return_stmt.value == NULL) {
            if (ctx->current_return_type.kind != TYPE_VOID)
                error_add(ctx->errors, n->line, "bare 'return' in function returning %s",
                      type_name(ctx->current_return_type));
        } else {
            if (ctx->current_return_type.kind == TYPE_VOID)
                error_add(ctx->errors, n->line, "cannot return a value from void function");
            check_expr(ctx, n->return_stmt.value);
            if (!type_eq(n->return_stmt.value->type, ctx->current_return_type))
                error_add(ctx->errors, n->line, "return type mismatch: expected %s, got %s",
                      type_name(ctx->current_return_type),
                      type_name(n->return_stmt.value->type));
        }
        break;

    case NODE_PRINT_STMT:
        check_expr(ctx, n->print_stmt.value);
        if (n->print_stmt.value->type.kind != TYPE_INT &&
            n->print_stmt.value->type.kind != TYPE_FLOAT &&
            n->print_stmt.value->type.kind != TYPE_STR &&
            n->print_stmt.value->type.kind != TYPE_BOOL)
            error_add(ctx->errors, n->line, "print requires int, float, str, or bool argument");
        break;

    case NODE_EXPR_STMT:
        check_expr(ctx, n->expr_stmt.expr);
        break;

    case NODE_FUNC_DECL:
        /* handled in two-pass approach (see semantic_check) */
        break;

    case NODE_STRUCT_DECL:
        /* handled in pass 1 of semantic_check */
        break;

    default:
        error_add(ctx->errors, n->line, "unexpected statement kind %d", n->kind);
    }
}

/* ------------------------------------------------------------------ */
/*  Top-level entry                                                    */
/* ------------------------------------------------------------------ */

void semantic_check(Node *program, ErrorList *errors) {
    SemCtx ctx = {0};
    ctx.errors = errors;

    /* push global scope */
    push_scope(&ctx);

    /* Pass 1a: register all struct definitions */
    for (int i = 0; i < program->program.count; i++) {
        Node *d = program->program.decls[i];
        if (d->kind == NODE_STRUCT_DECL) {
            /* StructDef is embedded in the AST node — no separate alloc */
            register_struct(&ctx, d->line, &d->struct_decl.def);
        }
    }

    /* Pass 1b: resolve struct types in struct fields */
    for (int i = 0; i < ctx.struct_count; i++) {
        StructDef *sdef = ctx.struct_defs[i];
        for (int j = 0; j < sdef->field_count; j++)
            resolve_type(&ctx, &sdef->fields[j].type, 0);
    }

    /* Pass 1c: register all function signatures in global scope
       (resolve struct types in param/return types first) */
    for (int i = 0; i < program->program.count; i++) {
        Node *d = program->program.decls[i];
        if (d->kind == NODE_FUNC_DECL) {
            resolve_type(&ctx, &d->func_decl.return_type, d->line);
            for (int j = 0; j < d->func_decl.param_count; j++)
                resolve_type(&ctx, &d->func_decl.params[j].type, d->line);
            scope_add_func(&ctx.scopes[0], d->line,
                           d->func_decl.name,
                           d->func_decl.return_type,
                           d->func_decl.params,
                           d->func_decl.param_count,
                           ctx.errors);
        }
    }

    /* Pass 2: type-check bodies */
    for (int i = 0; i < program->program.count; i++) {
        Node *d = program->program.decls[i];
        if (d->kind == NODE_FUNC_DECL) {
            ctx.in_function = 1;
            ctx.current_return_type = d->func_decl.return_type;

            /* push param scope */
            push_scope(&ctx);
            for (int j = 0; j < d->func_decl.param_count; j++) {
                scope_add(current_scope(&ctx), d->line,
                          d->func_decl.params[j].name,
                          d->func_decl.params[j].type,
                          ctx.errors);
            }

            check_block(&ctx, d->func_decl.body);
            pop_scope(&ctx);  /* pop param scope */

            ctx.in_function = 0;
        } else {
            check_node(&ctx, d);
        }
    }

    /* pop global scope */
    pop_scope(&ctx);
    free(ctx.scopes);

    /* struct_defs entries point into AST nodes — just free the pointer array */
    free(ctx.struct_defs);
}
