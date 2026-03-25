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
