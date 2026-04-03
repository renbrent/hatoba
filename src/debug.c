#include <stdio.h>
#include <inttypes.h>
#include "debug.h"
#include "lexer.h"

static void indent(int level) {
    for (int i = 0; i < level; i++)
        printf("  ");
}

static const char *op_str(int op) {
    switch (op) {
        case TOK_PLUS:    return "+";
        case TOK_MINUS:   return "-";
        case TOK_STAR:    return "*";
        case TOK_SLASH:   return "/";
        case TOK_PERCENT: return "%";
        case TOK_EQ:      return "==";
        case TOK_NEQ:     return "!=";
        case TOK_LT:      return "<";
        case TOK_GT:      return ">";
        case TOK_LEQ:     return "<=";
        case TOK_GEQ:     return ">=";
        case TOK_AND:     return "and";
        case TOK_OR:      return "or";
        case TOK_NOT:     return "not";
        case TOK_AMP:     return "&";
        case TOK_PIPE:    return "|";
        case TOK_CARET:   return "^";
        case TOK_TILDE:   return "~";
        case TOK_SHL:     return "<<";
        case TOK_SHR:     return ">>";
        default:          return "?";
    }
}

void ast_dump(Node *n, int level) {
    if (!n) return;

    indent(level);

    switch (n->kind) {
    case NODE_PROGRAM:
        printf("Program\n");
        for (int i = 0; i < n->program.count; i++)
            ast_dump(n->program.decls[i], level + 1);
        break;

    case NODE_FUNC_DECL:
        printf("FuncDecl \"%s\"", n->func_decl.name);
        if (n->func_decl.param_count > 0) {
            printf(" (");
            for (int i = 0; i < n->func_decl.param_count; i++) {
                if (i > 0) printf(", ");
                printf("%s: %s", n->func_decl.params[i].name,
                       type_name(n->func_decl.params[i].type));
            }
            printf(")");
        }
        printf(" -> %s\n", type_name(n->func_decl.return_type));
        ast_dump(n->func_decl.body, level + 1);
        break;

    case NODE_BLOCK:
        printf("Block\n");
        for (int i = 0; i < n->block.count; i++)
            ast_dump(n->block.stmts[i], level + 1);
        break;

    case NODE_VAR_DECL:
        printf("VarDecl \"%s\" : %s\n", n->var_decl.name,
               type_name(n->var_decl.decl_type));
        ast_dump(n->var_decl.init, level + 1);
        break;

    case NODE_ASSIGN:
        printf("Assign \"%s\"\n", n->assign.name);
        ast_dump(n->assign.value, level + 1);
        break;

    case NODE_INDEX_ASSIGN:
        printf("IndexAssign\n");
        indent(level + 1); printf("array:\n");
        ast_dump(n->index_assign.array, level + 2);
        indent(level + 1); printf("index:\n");
        ast_dump(n->index_assign.idx, level + 2);
        indent(level + 1); printf("value:\n");
        ast_dump(n->index_assign.value, level + 2);
        break;

    case NODE_IF_STMT:
        printf("IfStmt\n");
        indent(level + 1); printf("cond:\n");
        ast_dump(n->if_stmt.cond, level + 2);
        indent(level + 1); printf("then:\n");
        ast_dump(n->if_stmt.then_block, level + 2);
        if (n->if_stmt.else_block) {
            indent(level + 1); printf("else:\n");
            ast_dump(n->if_stmt.else_block, level + 2);
        }
        break;

    case NODE_WHILE_STMT:
        printf("WhileStmt\n");
        indent(level + 1); printf("cond:\n");
        ast_dump(n->while_stmt.cond, level + 2);
        indent(level + 1); printf("body:\n");
        ast_dump(n->while_stmt.body, level + 2);
        break;

    case NODE_FOR_STMT:
        printf("ForStmt \"%s\"\n", n->for_stmt.var);
        indent(level + 1); printf("start:\n");
        ast_dump(n->for_stmt.start, level + 2);
        indent(level + 1); printf("end:\n");
        ast_dump(n->for_stmt.end, level + 2);
        indent(level + 1); printf("body:\n");
        ast_dump(n->for_stmt.body, level + 2);
        break;

    case NODE_BREAK_STMT:
        printf("BreakStmt\n");
        break;

    case NODE_CONTINUE_STMT:
        printf("ContinueStmt\n");
        break;

    case NODE_RETURN_STMT:
        printf("ReturnStmt\n");
        if (n->return_stmt.value)
            ast_dump(n->return_stmt.value, level + 1);
        break;

    case NODE_PRINT_STMT:
        printf("PrintStmt\n");
        ast_dump(n->print_stmt.value, level + 1);
        break;

    case NODE_EXPR_STMT:
        printf("ExprStmt\n");
        ast_dump(n->expr_stmt.expr, level + 1);
        break;

    case NODE_BINARY_EXPR:
        printf("BinaryExpr \"%s\"\n", op_str(n->binary.op));
        ast_dump(n->binary.left, level + 1);
        ast_dump(n->binary.right, level + 1);
        break;

    case NODE_UNARY_EXPR:
        printf("UnaryExpr \"%s\"\n", op_str(n->unary.op));
        ast_dump(n->unary.operand, level + 1);
        break;

    case NODE_INT_LIT:
        printf("IntLit %" PRId64 "\n", n->int_lit.value);
        break;

    case NODE_FLOAT_LIT:
        printf("FloatLit %f\n", n->float_lit.value);
        break;

    case NODE_STR_LIT:
        printf("StrLit \"%s\"\n", n->str_lit.value);
        break;

    case NODE_BOOL_LIT:
        printf("BoolLit %s\n", n->bool_lit.value ? "true" : "false");
        break;

    case NODE_IDENT:
        printf("Ident \"%s\"\n", n->ident.name);
        break;

    case NODE_CALL_EXPR:
        printf("CallExpr \"%s\"\n", n->call.name);
        for (int i = 0; i < n->call.arg_count; i++)
            ast_dump(n->call.args[i], level + 1);
        break;

    case NODE_ARRAY_LIT:
        printf("ArrayLit [%d]\n", n->array_lit.count);
        for (int i = 0; i < n->array_lit.count; i++)
            ast_dump(n->array_lit.elems[i], level + 1);
        break;

    case NODE_INDEX_EXPR:
        printf("IndexExpr\n");
        ast_dump(n->index.array, level + 1);
        ast_dump(n->index.idx, level + 1);
        break;

    case NODE_STRUCT_DECL:
        printf("StructDecl \"%s\"\n", n->struct_decl.def.name);
        for (int i = 0; i < n->struct_decl.def.field_count; i++) {
            indent(level + 1);
            printf("%s: %s\n", n->struct_decl.def.fields[i].name,
                   type_name(n->struct_decl.def.fields[i].type));
        }
        break;

    case NODE_FIELD_EXPR:
        printf("FieldExpr \".%s\"\n", n->field.field);
        ast_dump(n->field.object, level + 1);
        break;

    case NODE_FIELD_ASSIGN:
        printf("FieldAssign \".%s\"\n", n->field_assign.field);
        ast_dump(n->field_assign.object, level + 1);
        indent(level + 1); printf("value:\n");
        ast_dump(n->field_assign.value, level + 2);
        break;

    case NODE_IMPORT:
        printf("Import \"%s\"\n", n->import_stmt.module_name);
        break;
    }
}

/* ------------------------------------------------------------------ */
/*  ast_format — pretty-print AST back to Hatoba source               */
/* ------------------------------------------------------------------ */

static void fmt_indent(int level, FILE *out) {
    for (int i = 0; i < level; i++)
        fprintf(out, "    ");
}

static void fmt_expr(Node *n, FILE *out);

static void fmt_expr(Node *n, FILE *out) {
    if (!n) return;
    switch (n->kind) {
    case NODE_INT_LIT:
        fprintf(out, "%" PRId64, n->int_lit.value);
        break;
    case NODE_FLOAT_LIT:
        fprintf(out, "%g", n->float_lit.value);
        break;
    case NODE_STR_LIT:
        fprintf(out, "\"%s\"", n->str_lit.value);
        break;
    case NODE_BOOL_LIT:
        fprintf(out, "%s", n->bool_lit.value ? "true" : "false");
        break;
    case NODE_IDENT:
        fprintf(out, "%s", n->ident.name);
        break;
    case NODE_BINARY_EXPR:
        fmt_expr(n->binary.left, out);
        fprintf(out, " %s ", op_str(n->binary.op));
        fmt_expr(n->binary.right, out);
        break;
    case NODE_UNARY_EXPR:
        fprintf(out, "%s ", op_str(n->unary.op));
        fmt_expr(n->unary.operand, out);
        break;
    case NODE_CALL_EXPR:
        fprintf(out, "%s(", n->call.name);
        for (int i = 0; i < n->call.arg_count; i++) {
            if (i > 0) fprintf(out, ", ");
            fmt_expr(n->call.args[i], out);
        }
        fprintf(out, ")");
        break;
    case NODE_INDEX_EXPR:
        fmt_expr(n->index.array, out);
        fprintf(out, "[");
        fmt_expr(n->index.idx, out);
        fprintf(out, "]");
        break;
    case NODE_FIELD_EXPR:
        fmt_expr(n->field.object, out);
        fprintf(out, ".%s", n->field.field);
        break;
    case NODE_ARRAY_LIT:
        fprintf(out, "[");
        for (int i = 0; i < n->array_lit.count; i++) {
            if (i > 0) fprintf(out, ", ");
            fmt_expr(n->array_lit.elems[i], out);
        }
        fprintf(out, "]");
        break;
    default:
        fprintf(out, "???");
        break;
    }
}

void ast_format(Node *n, int level, FILE *out) {
    if (!n) return;

    switch (n->kind) {
    case NODE_PROGRAM:
        for (int i = 0; i < n->program.count; i++) {
            ast_format(n->program.decls[i], level, out);
            if (i < n->program.count - 1)
                fprintf(out, "\n");
        }
        break;

    case NODE_IMPORT:
        fmt_indent(level, out);
        fprintf(out, "import %s\n", n->import_stmt.module_name);
        break;

    case NODE_STRUCT_DECL:
        fmt_indent(level, out);
        fprintf(out, "struct %s:\n", n->struct_decl.def.name);
        for (int i = 0; i < n->struct_decl.def.field_count; i++) {
            fmt_indent(level + 1, out);
            fprintf(out, "%s: %s\n",
                    n->struct_decl.def.fields[i].name,
                    type_name(n->struct_decl.def.fields[i].type));
        }
        break;

    case NODE_FUNC_DECL:
        fmt_indent(level, out);
        fprintf(out, "fn %s(", n->func_decl.name);
        for (int i = 0; i < n->func_decl.param_count; i++) {
            if (i > 0) fprintf(out, ", ");
            fprintf(out, "%s: %s",
                    n->func_decl.params[i].name,
                    type_name(n->func_decl.params[i].type));
        }
        fprintf(out, ")");
        if (n->func_decl.return_type.kind != TYPE_VOID)
            fprintf(out, " -> %s", type_name(n->func_decl.return_type));
        fprintf(out, ":\n");
        if (n->func_decl.body)
            ast_format(n->func_decl.body, level + 1, out);
        break;

    case NODE_BLOCK:
        for (int i = 0; i < n->block.count; i++)
            ast_format(n->block.stmts[i], level, out);
        break;

    case NODE_VAR_DECL:
        fmt_indent(level, out);
        fprintf(out, "let %s: %s = ",
                n->var_decl.name, type_name(n->var_decl.decl_type));
        fmt_expr(n->var_decl.init, out);
        fprintf(out, "\n");
        break;

    case NODE_ASSIGN:
        fmt_indent(level, out);
        fprintf(out, "%s = ", n->assign.name);
        fmt_expr(n->assign.value, out);
        fprintf(out, "\n");
        break;

    case NODE_INDEX_ASSIGN:
        fmt_indent(level, out);
        fmt_expr(n->index_assign.array, out);
        fprintf(out, "[");
        fmt_expr(n->index_assign.idx, out);
        fprintf(out, "] = ");
        fmt_expr(n->index_assign.value, out);
        fprintf(out, "\n");
        break;

    case NODE_FIELD_ASSIGN:
        fmt_indent(level, out);
        fmt_expr(n->field_assign.object, out);
        fprintf(out, ".%s = ", n->field_assign.field);
        fmt_expr(n->field_assign.value, out);
        fprintf(out, "\n");
        break;

    case NODE_IF_STMT: {
        fmt_indent(level, out);
        fprintf(out, "if ");
        fmt_expr(n->if_stmt.cond, out);
        fprintf(out, ":\n");
        if (n->if_stmt.then_block)
            ast_format(n->if_stmt.then_block, level + 1, out);
        /* walk the elif/else chain */
        Node *cur = n;
        while (cur->if_stmt.else_block) {
            Node *eb = cur->if_stmt.else_block;
            /* elif: else block wraps a single if_stmt */
            if (eb->kind == NODE_BLOCK &&
                eb->block.count == 1 &&
                eb->block.stmts[0]->kind == NODE_IF_STMT) {
                Node *elif = eb->block.stmts[0];
                fmt_indent(level, out);
                fprintf(out, "elif ");
                fmt_expr(elif->if_stmt.cond, out);
                fprintf(out, ":\n");
                if (elif->if_stmt.then_block)
                    ast_format(elif->if_stmt.then_block, level + 1, out);
                cur = elif;
            } else {
                /* plain else */
                fmt_indent(level, out);
                fprintf(out, "else:\n");
                ast_format(eb, level + 1, out);
                break;
            }
        }
        break;
    }

    case NODE_WHILE_STMT:
        fmt_indent(level, out);
        fprintf(out, "while ");
        fmt_expr(n->while_stmt.cond, out);
        fprintf(out, ":\n");
        if (n->while_stmt.body)
            ast_format(n->while_stmt.body, level + 1, out);
        break;

    case NODE_FOR_STMT:
        fmt_indent(level, out);
        fprintf(out, "for %s in range(", n->for_stmt.var);
        fmt_expr(n->for_stmt.start, out);
        fprintf(out, ", ");
        fmt_expr(n->for_stmt.end, out);
        fprintf(out, "):\n");
        if (n->for_stmt.body)
            ast_format(n->for_stmt.body, level + 1, out);
        break;

    case NODE_BREAK_STMT:
        fmt_indent(level, out);
        fprintf(out, "break\n");
        break;

    case NODE_CONTINUE_STMT:
        fmt_indent(level, out);
        fprintf(out, "continue\n");
        break;

    case NODE_RETURN_STMT:
        fmt_indent(level, out);
        if (n->return_stmt.value) {
            fprintf(out, "return ");
            fmt_expr(n->return_stmt.value, out);
        } else {
            fprintf(out, "return");
        }
        fprintf(out, "\n");
        break;

    case NODE_PRINT_STMT:
        fmt_indent(level, out);
        fprintf(out, "print(");
        fmt_expr(n->print_stmt.value, out);
        fprintf(out, ")\n");
        break;

    case NODE_EXPR_STMT:
        fmt_indent(level, out);
        fmt_expr(n->expr_stmt.expr, out);
        fprintf(out, "\n");
        break;

    default:
        /* expression nodes should be handled via fmt_expr */
        fmt_indent(level, out);
        fmt_expr(n, out);
        fprintf(out, "\n");
        break;
    }
}

/* ------------------------------------------------------------------ */
/*  type_free — free heap-owned elem chain for array types             */
/* ------------------------------------------------------------------ */

void type_free(HtbType *t) {
    if (t->kind == TYPE_ARRAY && t->elem) {
        type_free(t->elem);
        free(t->elem);
        t->elem = NULL;
    }
}

/* ------------------------------------------------------------------ */
/*  ast_free — recursively free an entire AST tree                     */
/* ------------------------------------------------------------------ */

void ast_free(Node *n) {
    if (!n) return;

    switch (n->kind) {
    case NODE_PROGRAM:
        for (int i = 0; i < n->program.count; i++)
            ast_free(n->program.decls[i]);
        free(n->program.decls);
        break;

    case NODE_FUNC_DECL:
        free(n->func_decl.name);
        for (int i = 0; i < n->func_decl.param_count; i++) {
            free(n->func_decl.params[i].name);
            type_free(&n->func_decl.params[i].type);
        }
        free(n->func_decl.params);
        type_free(&n->func_decl.return_type);
        ast_free(n->func_decl.body);
        break;

    case NODE_BLOCK:
        for (int i = 0; i < n->block.count; i++)
            ast_free(n->block.stmts[i]);
        free(n->block.stmts);
        break;

    case NODE_VAR_DECL:
        free(n->var_decl.name);
        type_free(&n->var_decl.decl_type);
        ast_free(n->var_decl.init);
        break;

    case NODE_ASSIGN:
        free(n->assign.name);
        ast_free(n->assign.value);
        break;

    case NODE_INDEX_ASSIGN:
        ast_free(n->index_assign.array);
        ast_free(n->index_assign.idx);
        ast_free(n->index_assign.value);
        break;

    case NODE_IF_STMT:
        ast_free(n->if_stmt.cond);
        ast_free(n->if_stmt.then_block);
        ast_free(n->if_stmt.else_block);
        break;

    case NODE_WHILE_STMT:
        ast_free(n->while_stmt.cond);
        ast_free(n->while_stmt.body);
        break;

    case NODE_FOR_STMT:
        free(n->for_stmt.var);
        ast_free(n->for_stmt.start);
        ast_free(n->for_stmt.end);
        ast_free(n->for_stmt.body);
        break;

    case NODE_BREAK_STMT:
    case NODE_CONTINUE_STMT:
        break;

    case NODE_RETURN_STMT:
        ast_free(n->return_stmt.value);
        break;

    case NODE_PRINT_STMT:
        ast_free(n->print_stmt.value);
        break;

    case NODE_EXPR_STMT:
        ast_free(n->expr_stmt.expr);
        break;

    case NODE_BINARY_EXPR:
        ast_free(n->binary.left);
        ast_free(n->binary.right);
        break;

    case NODE_UNARY_EXPR:
        ast_free(n->unary.operand);
        break;

    case NODE_INT_LIT:
        break;

    case NODE_FLOAT_LIT:
        break;

    case NODE_STR_LIT:
        free(n->str_lit.value);
        break;

    case NODE_BOOL_LIT:
        break;

    case NODE_IDENT:
        free(n->ident.name);
        break;

    case NODE_CALL_EXPR:
        free(n->call.name);
        for (int i = 0; i < n->call.arg_count; i++)
            ast_free(n->call.args[i]);
        free(n->call.args);
        break;

    case NODE_ARRAY_LIT:
        for (int i = 0; i < n->array_lit.count; i++)
            ast_free(n->array_lit.elems[i]);
        free(n->array_lit.elems);
        /* n->type was allocated by make_array_type in semantic pass */
        type_free(&n->type);
        break;

    case NODE_INDEX_EXPR:
        ast_free(n->index.array);
        ast_free(n->index.idx);
        break;

    case NODE_STRUCT_DECL:
        free(n->struct_decl.def.name);
        for (int i = 0; i < n->struct_decl.def.field_count; i++) {
            free(n->struct_decl.def.fields[i].name);
            type_free(&n->struct_decl.def.fields[i].type);
        }
        free(n->struct_decl.def.fields);
        break;

    case NODE_FIELD_EXPR:
        ast_free(n->field.object);
        free(n->field.field);
        break;

    case NODE_FIELD_ASSIGN:
        ast_free(n->field_assign.object);
        free(n->field_assign.field);
        ast_free(n->field_assign.value);
        break;

    case NODE_IMPORT:
        free(n->import_stmt.module_name);
        break;
    }

    free(n);
}

/* ------------------------------------------------------------------ */
/*  token_array_free — free all tokens in a TokenArray                 */
/* ------------------------------------------------------------------ */

void token_array_free(TokenArray *ta) {
    for (int i = 0; i < ta->count; i++)
        free(ta->tokens[i].value);  /* NULL for non-literal tokens */
    free(ta->tokens);
    ta->tokens = NULL;
    ta->count  = 0;
}
