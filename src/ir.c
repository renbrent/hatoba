#include "ir.h"

/* ------------------------------------------------------------------ */
/*  Opcode names                                                       */
/* ------------------------------------------------------------------ */

const char *ir_op_name(IROp op) {
    switch (op) {
    case IR_CONST_INT:  return "CONST_INT";
    case IR_CONST_BOOL: return "CONST_BOOL";
    case IR_CONST_STR:  return "CONST_STR";
    case IR_COPY:       return "COPY";
    case IR_ADD:        return "ADD";
    case IR_SUB:        return "SUB";
    case IR_MUL:        return "MUL";
    case IR_DIV:        return "DIV";
    case IR_MOD:        return "MOD";
    case IR_NEG:        return "NEG";
    case IR_CONST_FLOAT: return "CONST_FLOAT";
    case IR_FADD:       return "FADD";
    case IR_FSUB:       return "FSUB";
    case IR_FMUL:       return "FMUL";
    case IR_FDIV:       return "FDIV";
    case IR_FNEG:       return "FNEG";
    case IR_FCMP_EQ:    return "FCMP_EQ";
    case IR_FCMP_NE:    return "FCMP_NE";
    case IR_FCMP_LT:    return "FCMP_LT";
    case IR_FCMP_GT:    return "FCMP_GT";
    case IR_FCMP_LE:    return "FCMP_LE";
    case IR_FCMP_GE:    return "FCMP_GE";
    case IR_CMP_EQ:     return "CMP_EQ";
    case IR_CMP_NE:     return "CMP_NE";
    case IR_CMP_LT:     return "CMP_LT";
    case IR_CMP_GT:     return "CMP_GT";
    case IR_CMP_LE:     return "CMP_LE";
    case IR_CMP_GE:     return "CMP_GE";
    case IR_AND:        return "AND";
    case IR_OR:         return "OR";
    case IR_NOT:        return "NOT";
    case IR_BIT_AND:    return "BIT_AND";
    case IR_BIT_OR:     return "BIT_OR";
    case IR_BIT_XOR:    return "BIT_XOR";
    case IR_BIT_NOT:    return "BIT_NOT";
    case IR_SHL:        return "SHL";
    case IR_SHR:        return "SHR";
    case IR_ALLOCA:     return "ALLOCA";
    case IR_LOAD:       return "LOAD";
    case IR_STORE:      return "STORE";
    case IR_PARAM:      return "PARAM";
    case IR_CALL:       return "CALL";
    case IR_PRINT_INT:  return "PRINT_INT";
    case IR_PRINT_STR:  return "PRINT_STR";
    case IR_PRINT_BOOL: return "PRINT_BOOL";
    case IR_PRINT_FLOAT: return "PRINT_FLOAT";
    case IR_STRLEN:     return "STRLEN";
    case IR_STR_INDEX:  return "STR_INDEX";
    case IR_STR_CONCAT: return "STR_CONCAT";
    case IR_BRANCH:     return "BRANCH";
    case IR_JUMP:       return "JUMP";
    case IR_RET:        return "RET";
    case IR_EXIT:       return "EXIT";
    case IR_SQRT:       return "SQRT";
    case IR_SIN:        return "SIN";
    case IR_COS:        return "COS";
    case IR_FLOOR:      return "FLOOR";
    case IR_CEIL:       return "CEIL";
    }
    return "???";
}

/* ------------------------------------------------------------------ */
/*  Block helpers                                                      */
/* ------------------------------------------------------------------ */

void ir_block_add(IRBlock *blk, IRInst inst) {
    if (blk->count >= blk->cap) {
        int new_cap = blk->cap ? blk->cap * 2 : 16;
        blk->instrs = realloc(blk->instrs, new_cap * sizeof(IRInst));
        blk->cap = new_cap;
    }
    blk->instrs[blk->count++] = inst;
}

/* ------------------------------------------------------------------ */
/*  Function helpers                                                   */
/* ------------------------------------------------------------------ */

int ir_func_add_block(IRFunc *fn, const char *name) {
    if (fn->block_count >= fn->block_cap) {
        int new_cap = fn->block_cap ? fn->block_cap * 2 : 8;
        fn->blocks = realloc(fn->blocks, new_cap * sizeof(IRBlock));
        fn->block_cap = new_cap;
    }
    int idx = fn->block_count++;
    IRBlock *b = &fn->blocks[idx];
    b->name   = str_dup(name);
    b->instrs = NULL;
    b->count  = 0;
    b->cap    = 0;
    return idx;
}

/* ------------------------------------------------------------------ */
/*  Program helpers                                                    */
/* ------------------------------------------------------------------ */

IRFunc *ir_prog_add_func(IRProg *prog, const char *name, int param_count) {
    if (prog->func_count >= prog->func_cap) {
        int new_cap = prog->func_cap ? prog->func_cap * 2 : 8;
        prog->funcs = realloc(prog->funcs, new_cap * sizeof(IRFunc));
        prog->func_cap = new_cap;
    }
    IRFunc *fn = &prog->funcs[prog->func_count++];
    memset(fn, 0, sizeof(IRFunc));
    fn->name        = str_dup(name);
    fn->param_count = param_count;
    return fn;
}

int ir_intern_string(IRProg *prog, const char *s) {
    for (int i = 0; i < prog->string_count; i++)
        if (strcmp(prog->strings[i], s) == 0) return i;
    if (prog->string_count >= prog->string_cap) {
        int new_cap = prog->string_cap ? prog->string_cap * 2 : 16;
        prog->strings = realloc(prog->strings, new_cap * sizeof(char *));
        prog->string_cap = new_cap;
    }
    prog->strings[prog->string_count] = str_dup(s);
    return prog->string_count++;
}

/* ------------------------------------------------------------------ */
/*  Dump — human-readable IR printer                                   */
/* ------------------------------------------------------------------ */

static void dump_inst(IRInst *inst) {
    /* destination */
    if (inst->dest >= 0)
        printf("    t%d = %s", inst->dest, ir_op_name(inst->op));
    else
        printf("    %s", ir_op_name(inst->op));

    switch (inst->op) {
    case IR_CONST_INT:
    case IR_CONST_BOOL:
        printf(" %ld", (long)inst->int_val);
        break;
    case IR_CONST_FLOAT: {
        double dval;
        memcpy(&dval, &inst->int_val, sizeof(dval));
        printf(" %f", dval);
        break;
    }
    case IR_CONST_STR:
        printf(" \"%s\"", inst->str_val);
        break;
    case IR_COPY:
        printf(" t%d", inst->src1);
        break;
    case IR_ADD: case IR_SUB: case IR_MUL: case IR_DIV: case IR_MOD:
    case IR_FADD: case IR_FSUB: case IR_FMUL: case IR_FDIV:
    case IR_CMP_EQ: case IR_CMP_NE: case IR_CMP_LT: case IR_CMP_GT:
    case IR_CMP_LE: case IR_CMP_GE:
    case IR_FCMP_EQ: case IR_FCMP_NE: case IR_FCMP_LT: case IR_FCMP_GT:
    case IR_FCMP_LE: case IR_FCMP_GE:
    case IR_AND: case IR_OR:
    case IR_BIT_AND: case IR_BIT_OR: case IR_BIT_XOR:
    case IR_SHL: case IR_SHR:
    case IR_STR_INDEX: case IR_STR_CONCAT:
        printf(" t%d, t%d", inst->src1, inst->src2);
        break;
    case IR_NEG:
    case IR_FNEG:
    case IR_NOT:
    case IR_BIT_NOT:
    case IR_STRLEN:
    case IR_SQRT:
    case IR_SIN:
    case IR_COS:
    case IR_FLOOR:
    case IR_CEIL:
        printf(" t%d", inst->src1);
        break;
    case IR_ALLOCA:
        printf(" %ld", (long)inst->int_val);
        break;
    case IR_LOAD:
        printf(" t%d", inst->src1);
        if (inst->src2 >= 0) printf(" + t%d", inst->src2);
        if (inst->int_val)   printf(" + %ld", (long)inst->int_val);
        break;
    case IR_STORE:
        printf(" [t%d", inst->src1);
        if (inst->src2 >= 0) printf(" + t%d", inst->src2);
        if (inst->int_val)   printf(" + %ld", (long)inst->int_val);
        printf("] = t%d", inst->dest);
        break;
    case IR_PARAM:
        printf(" #%d", inst->src1);
        break;
    case IR_CALL:
        printf(" %s(", inst->str_val);
        for (int i = 0; i < (int)inst->int_val; i++) {
            if (i) printf(", ");
            printf("t%d", inst->src1 + i);
        }
        printf(")");
        break;
    case IR_PRINT_INT:
    case IR_PRINT_STR:
    case IR_PRINT_BOOL:
    case IR_PRINT_FLOAT:
        printf(" t%d", inst->src1);
        break;
    case IR_BRANCH:
        printf(" t%d ? block_%d : block_%ld",
               inst->src1, inst->label, (long)inst->int_val);
        break;
    case IR_JUMP:
        printf(" block_%d", inst->label);
        break;
    case IR_RET:
        if (inst->src1 >= 0)
            printf(" t%d", inst->src1);
        else
            printf(" void");
        break;
    case IR_EXIT:
        printf(" t%d", inst->src1);
        break;
    }
    printf("\n");
}

void ir_dump(IRProg *prog) {
    for (int fi = 0; fi < prog->func_count; fi++) {
        IRFunc *fn = &prog->funcs[fi];
        printf("func %s (params=%d, temps=%d, alloca=%d):\n",
               fn->name, fn->param_count, fn->temp_count, fn->alloca_size);
        for (int bi = 0; bi < fn->block_count; bi++) {
            IRBlock *blk = &fn->blocks[bi];
            printf("  %s:\n", blk->name);
            for (int ii = 0; ii < blk->count; ii++)
                dump_inst(&blk->instrs[ii]);
        }
        printf("\n");
    }
}

/* ------------------------------------------------------------------ */
/*  Free                                                               */
/* ------------------------------------------------------------------ */

void ir_free(IRProg *prog) {
    if (!prog) return;
    for (int fi = 0; fi < prog->func_count; fi++) {
        IRFunc *fn = &prog->funcs[fi];
        for (int bi = 0; bi < fn->block_count; bi++) {
            IRBlock *blk = &fn->blocks[bi];
            for (int ii = 0; ii < blk->count; ii++)
                free(blk->instrs[ii].str_val);
            free(blk->instrs);
            free(blk->name);
        }
        free(fn->blocks);
        free(fn->name);
    }
    free(prog->funcs);
    for (int i = 0; i < prog->string_count; i++)
        free(prog->strings[i]);
    free(prog->strings);
    free(prog);
}
