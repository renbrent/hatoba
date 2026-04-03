#ifndef IR_H
#define IR_H

#include "ast.h"   /* TypeKind */

/* ------------------------------------------------------------------ */
/*  IR opcode set                                                      */
/* ------------------------------------------------------------------ */

typedef enum {
    /* constants */
    IR_CONST_INT,       /* dest = int_val                      */
    IR_CONST_BOOL,      /* dest = int_val (0 or 1)             */
    IR_CONST_STR,       /* dest = str_val (string literal)     */
    IR_COPY,            /* dest = src1                         */

    /* arithmetic */
    IR_ADD,             /* dest = src1 + src2                  */
    IR_SUB,             /* dest = src1 - src2                  */
    IR_MUL,             /* dest = src1 * src2                  */
    IR_DIV,             /* dest = src1 / src2                  */
    IR_MOD,             /* dest = src1 % src2                  */
    IR_NEG,             /* dest = -src1                        */

    /* float arithmetic */
    IR_CONST_FLOAT,     /* dest = double (bitcast in int_val)  */
    IR_FADD,            /* dest = src1 + src2 (float)          */
    IR_FSUB,            /* dest = src1 - src2 (float)          */
    IR_FMUL,            /* dest = src1 * src2 (float)          */
    IR_FDIV,            /* dest = src1 / src2 (float)          */
    IR_FNEG,            /* dest = -src1       (float)          */

    /* float comparison (result is 0 or 1, stored as int) */
    IR_FCMP_EQ,         /* dest = (src1 == src2) (float)       */
    IR_FCMP_NE,         /* dest = (src1 != src2) (float)       */
    IR_FCMP_LT,         /* dest = (src1 <  src2) (float)       */
    IR_FCMP_GT,         /* dest = (src1 >  src2) (float)       */
    IR_FCMP_LE,         /* dest = (src1 <= src2) (float)       */
    IR_FCMP_GE,         /* dest = (src1 >= src2) (float)       */

    /* comparison (result is 0 or 1) */
    IR_CMP_EQ,          /* dest = (src1 == src2)               */
    IR_CMP_NE,          /* dest = (src1 != src2)               */
    IR_CMP_LT,          /* dest = (src1 <  src2)               */
    IR_CMP_GT,          /* dest = (src1 >  src2)               */
    IR_CMP_LE,          /* dest = (src1 <= src2)               */
    IR_CMP_GE,          /* dest = (src1 >= src2)               */

    /* logical */
    IR_AND,             /* dest = src1 & src2                  */
    IR_OR,              /* dest = src1 | src2                  */
    IR_NOT,             /* dest = src1 ^ 1                     */

    /* bitwise */
    IR_BIT_AND,         /* dest = src1 & src2  (bitwise)       */
    IR_BIT_OR,          /* dest = src1 | src2  (bitwise)       */
    IR_BIT_XOR,         /* dest = src1 ^ src2  (bitwise)       */
    IR_BIT_NOT,         /* dest = ~src1        (bitwise)       */
    IR_SHL,             /* dest = src1 << src2                 */
    IR_SHR,             /* dest = src1 >> src2 (arithmetic)    */

    /* memory */
    IR_ALLOCA,          /* dest = stack ptr to int_val bytes   */
    IR_LOAD,            /* dest = mem[src1 + src2? + int_val]  */
    IR_STORE,           /* mem[src1 + src2? + int_val] = dest  */

    /* function calls */
    IR_PARAM,           /* declare param: dest = param #src1   */
    IR_CALL,            /* dest = call str_val(args)           */
                        /*   src1 = first arg temp             */
                        /*   int_val = arg count               */

    /* print (libc printf) */
    IR_PRINT_INT,       /* printf("%ld\n", src1)               */
    IR_PRINT_STR,       /* printf("%s\n",  src1)               */
    IR_PRINT_BOOL,      /* print "true"/"false" for src1       */
    IR_PRINT_FLOAT,     /* print float value of src1           */

    /* string operations */
    IR_STRLEN,          /* dest = strlen(src1)                 */
    IR_STR_INDEX,       /* *dest = src1[src2]; char->str buf   */
    IR_STR_CONCAT,      /* dest = src1 + src2 (heap alloc)     */

    /* control flow */
    IR_BRANCH,          /* if src1: goto label, else goto int_val */
    IR_JUMP,            /* goto label                          */
    IR_RET,             /* return src1 (-1 for void)           */
    IR_EXIT,            /* sys_exit(src1)                      */

    /* math builtins (float -> float) */
    IR_SQRT,            /* dest = sqrt(src1)                   */
    IR_SIN,             /* dest = sin(src1)                    */
    IR_COS,             /* dest = cos(src1)                    */
    IR_FLOOR,           /* dest = floor(src1)                  */
    IR_CEIL             /* dest = ceil(src1)                   */
} IROp;

/* ------------------------------------------------------------------ */
/*  IR instruction                                                     */
/* ------------------------------------------------------------------ */

typedef struct {
    IROp     op;
    int      dest;      /* destination temp (-1 if none)       */
    int      src1;      /* first operand temp (-1 if unused)   */
    int      src2;      /* second operand temp (-1 if unused)  */
    int64_t  int_val;   /* immediate / offset / block index    */
    char    *str_val;   /* string literal / func name (owned)  */
    int      label;     /* target block index (JUMP/BRANCH)    */
    TypeKind type;      /* type annotation                     */
} IRInst;

/* ------------------------------------------------------------------ */
/*  Basic block                                                        */
/* ------------------------------------------------------------------ */

typedef struct {
    char   *name;       /* label: "entry", "if_then_0", etc.   */
    IRInst *instrs;
    int     count;
    int     cap;
} IRBlock;

/* ------------------------------------------------------------------ */
/*  IR function                                                        */
/* ------------------------------------------------------------------ */

typedef struct {
    char    *name;
    IRBlock *blocks;
    int      block_count;
    int      block_cap;
    int      param_count;
    int      temp_count;    /* total temps (for stack allocation) */
    int      alloca_size;   /* total ALLOCA bytes                 */
} IRFunc;

/* ------------------------------------------------------------------ */
/*  IR program (top-level)                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    IRFunc *funcs;
    int     func_count;
    int     func_cap;
    /* string pool shared across all functions */
    char  **strings;
    int     string_count;
    int     string_cap;
} IRProg;

/* ------------------------------------------------------------------ */
/*  API                                                                */
/* ------------------------------------------------------------------ */

/* Human-readable opcode name. */
const char *ir_op_name(IROp op);

/* Append an instruction to a block. */
void ir_block_add(IRBlock *blk, IRInst inst);

/* Add a new block to a function; returns its index. */
int ir_func_add_block(IRFunc *fn, const char *name);

/* Add a new function to a program; returns pointer to the new func. */
IRFunc *ir_prog_add_func(IRProg *prog, const char *name, int param_count);

/* Intern (dedup) a string literal; returns its pool index. */
int ir_intern_string(IRProg *prog, const char *s);

/* Dump human-readable IR to stdout. */
void ir_dump(IRProg *prog);

/* Free all memory owned by an IRProg. */
void ir_free(IRProg *prog);

#endif
