#ifndef AST_H
#define AST_H

#include "util.h"

/* ------------------------------------------------------------------ */
/*  Hatoba types                                                       */
/* ------------------------------------------------------------------ */

/* TypeKind replaces the old flat HtbType enum.  The HtbType struct wraps
   it so that compound types (like arrays) can recursively reference
   their element type.  Scalar types just have kind + NULL elem. */
typedef enum {
    TYPE_VOID,
    TYPE_INT,
    TYPE_FLOAT,
    TYPE_STR,
    TYPE_BOOL,
    TYPE_ARRAY,
    TYPE_STRUCT
} TypeKind;

typedef struct StructDef StructDef;

typedef struct HtbType HtbType;
struct HtbType {
    TypeKind    kind;
    HtbType    *elem;   /* non-NULL only for TYPE_ARRAY */
    StructDef  *sdef;   /* non-NULL only for TYPE_STRUCT */
};

/* Construct a scalar type (int, str, bool, void). */
static inline HtbType make_type(TypeKind k) {
    return (HtbType){k, NULL, NULL};
}

/* Construct an array type.  Heap-allocates a copy of `elem`. */
static inline HtbType make_array_type(HtbType elem) {
    HtbType *e = malloc(sizeof(HtbType));
    *e = elem;
    return (HtbType){TYPE_ARRAY, e, NULL};
}

/* Construct a struct type. */
static inline HtbType make_struct_type(StructDef *sdef) {
    return (HtbType){TYPE_STRUCT, NULL, sdef};
}

/* ------------------------------------------------------------------ */
/*  AST node kinds                                                     */
/* ------------------------------------------------------------------ */

typedef enum {
    NODE_PROGRAM,
    NODE_FUNC_DECL,
    NODE_BLOCK,
    NODE_VAR_DECL,
    NODE_ASSIGN,
    NODE_INDEX_ASSIGN,
    NODE_IF_STMT,
    NODE_WHILE_STMT,
    NODE_FOR_STMT,
    NODE_BREAK_STMT,
    NODE_CONTINUE_STMT,
    NODE_RETURN_STMT,
    NODE_PRINT_STMT,
    NODE_EXPR_STMT,
    NODE_BINARY_EXPR,
    NODE_UNARY_EXPR,
    NODE_INT_LIT,
    NODE_FLOAT_LIT,
    NODE_STR_LIT,
    NODE_BOOL_LIT,
    NODE_IDENT,
    NODE_CALL_EXPR,
    NODE_ARRAY_LIT,
    NODE_INDEX_EXPR,
    NODE_STRUCT_DECL,
    NODE_FIELD_EXPR,
    NODE_FIELD_ASSIGN,
    NODE_IMPORT
} NodeKind;

/* ------------------------------------------------------------------ */
/*  Function parameter                                                 */
/* ------------------------------------------------------------------ */

typedef struct {
    char    *name;
    HtbType  type;
} Param;

/* Struct definition — shared by the AST node and the type system. */
struct StructDef {
    char  *name;
    Param *fields;
    int    field_count;
};

/* ------------------------------------------------------------------ */
/*  Type helpers (placed after StructDef so they can dereference it)   */
/* ------------------------------------------------------------------ */

/* Recursive structural equality.  Two types are equal if their kind
   matches, and for arrays, the element types also match.
   Struct types use nominal equality (same StructDef pointer). */
static inline int type_eq(HtbType a, HtbType b) {
    if (a.kind != b.kind) return 0;
    if (a.kind == TYPE_ARRAY) return type_eq(*a.elem, *b.elem);
    if (a.kind == TYPE_STRUCT) return a.sdef == b.sdef;
    return 1;
}

/* Human-readable type name.  Uses a static buffer for compound types. */
static inline const char *type_name(HtbType t) {
    static char buf[256];
    switch (t.kind) {
        case TYPE_INT:   return "int";
        case TYPE_FLOAT: return "float";
        case TYPE_STR:   return "str";
        case TYPE_BOOL:  return "bool";
        case TYPE_VOID:  return "void";
        case TYPE_ARRAY:
            snprintf(buf, sizeof(buf), "%s[]", type_name(*t.elem));
            return buf;
        case TYPE_STRUCT:
            return t.sdef ? t.sdef->name : "struct";
    }
    return "?";
}

/* ------------------------------------------------------------------ */
/*  AST node (tagged union)                                            */
/* ------------------------------------------------------------------ */

typedef struct Node Node;

struct Node {
    NodeKind kind;
    HtbType  type;   /* filled in by semantic pass; TYPE_VOID initially */
    int      line;

    union {
        /* NODE_PROGRAM */
        struct { Node **decls; int count; } program;

        /* NODE_FUNC_DECL */
        struct {
            char    *name;
            Param   *params;
            int      param_count;
            HtbType  return_type;
            Node    *body;          /* Block */
        } func_decl;

        /* NODE_BLOCK */
        struct { Node **stmts; int count; } block;

        /* NODE_VAR_DECL */
        struct { char *name; HtbType decl_type; Node *init; } var_decl;

        /* NODE_ASSIGN */
        struct { char *name; Node *value; } assign;

        /* NODE_INDEX_ASSIGN: arr[idx] = value */
        struct { Node *array; Node *idx; Node *value; } index_assign;

        /* NODE_IF_STMT */
        struct { Node *cond; Node *then_block; Node *else_block; } if_stmt;

        /* NODE_WHILE_STMT */
        struct { Node *cond; Node *body; } while_stmt;

        /* NODE_FOR_STMT: for <var> in range(<start>, <end>): <body> */
        struct { char *var; Node *start; Node *end; Node *body; } for_stmt;

        /* NODE_BREAK_STMT, NODE_CONTINUE_STMT — no extra data */

        /* NODE_RETURN_STMT — value may be NULL for void returns */
        struct { Node *value; } return_stmt;

        /* NODE_PRINT_STMT */
        struct { Node *value; } print_stmt;

        /* NODE_EXPR_STMT */
        struct { Node *expr; } expr_stmt;

        /* NODE_BINARY_EXPR */
        struct { int op; Node *left; Node *right; } binary;

        /* NODE_UNARY_EXPR */
        struct { int op; Node *operand; } unary;

        /* NODE_INT_LIT */
        struct { int64_t value; } int_lit;

        /* NODE_FLOAT_LIT */
        struct { double value; } float_lit;

        /* NODE_STR_LIT */
        struct { char *value; } str_lit;

        /* NODE_BOOL_LIT */
        struct { int value; } bool_lit;

        /* NODE_IDENT */
        struct { char *name; } ident;

        /* NODE_CALL_EXPR */
        struct { char *name; Node **args; int arg_count; } call;

        /* NODE_ARRAY_LIT: [expr, expr, ...] */
        struct { Node **elems; int count; } array_lit;

        /* NODE_INDEX_EXPR: array[index] */
        struct { Node *array; Node *idx; } index;

        /* NODE_STRUCT_DECL: struct Name: fields... */
        struct { StructDef def; } struct_decl;

        /* NODE_FIELD_EXPR: object.field */
        struct { Node *object; char *field; int field_idx; } field;

        /* NODE_FIELD_ASSIGN: object.field = value */
        struct { Node *object; char *field; Node *value; int field_idx; } field_assign;

        /* NODE_IMPORT: import <module_name> */
        struct { char *module_name; } import_stmt;
    };
};

/* ------------------------------------------------------------------ */
/*  Node constructors (inline)                                         */
/* ------------------------------------------------------------------ */

static inline Node *new_node(NodeKind kind, int line) {
    Node *n = calloc(1, sizeof(Node));
    n->kind = kind;
    /* n->type is zero-initialized by calloc: kind=TYPE_VOID, elem=NULL */
    n->line = line;
    return n;
}

#endif
