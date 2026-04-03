#include "opt.h"

/* ------------------------------------------------------------------ */
/*  Constant folding + copy propagation                                */
/* ------------------------------------------------------------------ */

typedef struct {
    int64_t value;
    int     known;   /* 0 = unknown, 1 = known constant */
} ConstInfo;

/* Resolve temp to its canonical (most-original) temp. */
static int canonical(int *copy_of, int t) {
    if (t < 0) return t;
    while (copy_of[t] >= 0 && copy_of[t] != t)
        t = copy_of[t];
    return t;
}

/* Check if an opcode is a binary arithmetic/comparison/logical op. */
static int is_binary_foldable(IROp op) {
    return (op >= IR_ADD && op <= IR_MOD) ||
           (op >= IR_CMP_EQ && op <= IR_CMP_GE) ||
           op == IR_AND || op == IR_OR ||
           op == IR_BIT_AND || op == IR_BIT_OR || op == IR_BIT_XOR ||
           op == IR_SHL || op == IR_SHR;
}

/* Check if an opcode is a unary op. */
static int is_unary_foldable(IROp op) {
    return op == IR_NEG || op == IR_NOT || op == IR_BIT_NOT;
}

/* Try to fold a binary op on two known constants. */
static int try_fold_binary(IROp op, int64_t a, int64_t b, int64_t *result) {
    switch (op) {
    case IR_ADD:    *result = a + b; return 1;
    case IR_SUB:    *result = a - b; return 1;
    case IR_MUL:    *result = a * b; return 1;
    case IR_DIV:    if (b == 0) return 0; *result = a / b; return 1;
    case IR_MOD:    if (b == 0) return 0; *result = a % b; return 1;
    case IR_CMP_EQ: *result = (a == b); return 1;
    case IR_CMP_NE: *result = (a != b); return 1;
    case IR_CMP_LT: *result = (a <  b); return 1;
    case IR_CMP_GT: *result = (a >  b); return 1;
    case IR_CMP_LE: *result = (a <= b); return 1;
    case IR_CMP_GE: *result = (a >= b); return 1;
    case IR_AND:    *result = a & b; return 1;
    case IR_OR:     *result = a | b; return 1;
    case IR_BIT_AND: *result = a & b; return 1;
    case IR_BIT_OR:  *result = a | b; return 1;
    case IR_BIT_XOR: *result = a ^ b; return 1;
    case IR_SHL:    *result = a << b; return 1;
    case IR_SHR:    *result = a >> b; return 1;
    default:        return 0;
    }
}

/* Is this a comparison opcode? (result is bool, not int) */
static int is_comparison(IROp op) {
    return op >= IR_CMP_EQ && op <= IR_CMP_GE;
}

void opt_fold_propagate(IRFunc *fn) {
    int tc = fn->temp_count;
    if (tc == 0) return;

    ConstInfo *consts = calloc(tc, sizeof(ConstInfo));
    int       *copy_of = malloc(tc * sizeof(int));
    for (int i = 0; i < tc; i++)
        copy_of[i] = -1;  /* -1 = no known copy source, self is canonical */

    for (int bi = 0; bi < fn->block_count; bi++) {
        IRBlock *blk = &fn->blocks[bi];

        /* Reset per-block analysis */
        for (int i = 0; i < tc; i++) {
            consts[i].known = 0;
            copy_of[i] = -1;
        }

        for (int ii = 0; ii < blk->count; ii++) {
            IRInst *inst = &blk->instrs[ii];

            /* --- Step 1: Rewrite sources with canonical temps --- */
            /* Skip CALL's src1 — it names the first of N consecutive arg slots */
            if (inst->op != IR_CALL) {
                if (inst->src1 >= 0) {
                    int c = canonical(copy_of, inst->src1);
                    if (c != inst->src1) inst->src1 = c;
                }
            }
            if (inst->src2 >= 0) {
                int c = canonical(copy_of, inst->src2);
                if (c != inst->src2) inst->src2 = c;
            }

            /* --- Step 2: Constant folding for binary ops --- */
            if (is_binary_foldable(inst->op) &&
                inst->src1 >= 0 && inst->src2 >= 0 &&
                consts[inst->src1].known && consts[inst->src2].known) {
                int64_t result;
                if (try_fold_binary(inst->op, consts[inst->src1].value,
                                    consts[inst->src2].value, &result)) {
                    int was_cmp = is_comparison(inst->op);
                    inst->op = was_cmp ? IR_CONST_BOOL : IR_CONST_INT;
                    inst->int_val = result;
                    inst->src1 = -1;
                    inst->src2 = -1;
                    /* Fall through to track this as a constant */
                }
            }

            /* --- Step 2b: Constant folding for unary ops --- */
            if (is_unary_foldable(inst->op) &&
                inst->src1 >= 0 && consts[inst->src1].known) {
                int64_t a = consts[inst->src1].value;
                int64_t result;
                if (inst->op == IR_NEG) {
                    result = -a;
                    inst->op = IR_CONST_INT;
                } else if (inst->op == IR_BIT_NOT) {
                    result = ~a;
                    inst->op = IR_CONST_INT;
                } else { /* IR_NOT */
                    result = a ^ 1;
                    inst->op = IR_CONST_BOOL;
                }
                inst->int_val = result;
                inst->src1 = -1;
                /* Fall through to track */
            }

            /* --- Step 3: Copy propagation --- */
            if (inst->op == IR_COPY && inst->dest >= 0 && inst->src1 >= 0) {
                int canon_src = canonical(copy_of, inst->src1);
                copy_of[inst->dest] = canon_src;

                /* If source is a known constant, replace COPY with constant */
                if (consts[canon_src].known) {
                    inst->op = IR_CONST_INT;
                    inst->int_val = consts[canon_src].value;
                    inst->src1 = -1;
                    /* Track as constant below */
                }
            }

            /* --- Step 4: Track constants --- */
            if ((inst->op == IR_CONST_INT || inst->op == IR_CONST_BOOL) &&
                inst->dest >= 0) {
                consts[inst->dest].known = 1;
                consts[inst->dest].value = inst->int_val;
            }

            /* --- Step 5: Branch simplification --- */
            if (inst->op == IR_BRANCH && inst->src1 >= 0 &&
                consts[inst->src1].known) {
                int64_t cond = consts[inst->src1].value;
                inst->op = IR_JUMP;
                if (cond) {
                    /* true: jump to label (true target) */
                    /* inst->label already holds the true target */
                } else {
                    /* false: jump to int_val (false target) */
                    inst->label = (int)inst->int_val;
                }
                inst->src1 = -1;
                inst->int_val = 0;
            }

            /* --- Step 6: Invalidation on redefinition --- */
            /* If dest was previously tracked and this isn't a const or copy
               that we already handled, clear it. We check: if we just set it
               above (as const), don't clear it. The tracking in steps 3-4
               already handles the right cases. For other instructions that
               define a dest (like ADD, LOAD, CALL), clear any stale mapping. */
            if (inst->dest >= 0 &&
                inst->op != IR_CONST_INT && inst->op != IR_CONST_BOOL &&
                inst->op != IR_CONST_STR && inst->op != IR_CONST_FLOAT &&
                inst->op != IR_COPY) {
                consts[inst->dest].known = 0;
                copy_of[inst->dest] = -1;
            }
        }
    }

    free(consts);
    free(copy_of);
}

/* ------------------------------------------------------------------ */
/*  Dead code elimination                                              */
/* ------------------------------------------------------------------ */

/* Is this instruction a terminator? */
static int is_terminator(IROp op) {
    return op == IR_RET || op == IR_JUMP || op == IR_BRANCH || op == IR_EXIT;
}

/* Does this instruction have side effects? (should never be removed) */
static int has_side_effect(IROp op) {
    return op == IR_STORE || op == IR_CALL ||
           op == IR_PRINT_INT || op == IR_PRINT_STR || op == IR_PRINT_BOOL ||
           op == IR_PRINT_FLOAT || op == IR_STR_CONCAT || op == IR_STR_INDEX ||
           op == IR_BRANCH || op == IR_JUMP || op == IR_RET || op == IR_EXIT ||
           op == IR_PARAM;
}

void opt_dce(IRFunc *fn) {
    int tc = fn->temp_count;

    /* --- Sub-pass 1: After-terminator removal --- */
    for (int bi = 0; bi < fn->block_count; bi++) {
        IRBlock *blk = &fn->blocks[bi];
        int term_pos = -1;
        for (int ii = 0; ii < blk->count; ii++) {
            if (is_terminator(blk->instrs[ii].op)) {
                term_pos = ii;
                break;
            }
        }
        if (term_pos >= 0 && term_pos + 1 < blk->count) {
            /* Free owned strings in dead instructions */
            for (int ii = term_pos + 1; ii < blk->count; ii++)
                free(blk->instrs[ii].str_val);
            blk->count = term_pos + 1;
        }
    }

    if (tc == 0) return;

    /* --- Sub-pass 2: Unused-temp removal --- */

    /* Build used set: scan all instructions for src1/src2 references.
       Also count references from CALL (src1..src1+argc-1). */
    int *used = calloc(tc, sizeof(int));

    for (int bi = 0; bi < fn->block_count; bi++) {
        IRBlock *blk = &fn->blocks[bi];
        for (int ii = 0; ii < blk->count; ii++) {
            IRInst *inst = &blk->instrs[ii];
            if (inst->src1 >= 0 && inst->src1 < tc)
                used[inst->src1] = 1;
            if (inst->src2 >= 0 && inst->src2 < tc)
                used[inst->src2] = 1;

            /* CALL uses consecutive temps src1..src1+argc-1 */
            if (inst->op == IR_CALL && inst->src1 >= 0) {
                int argc = (int)inst->int_val;
                for (int a = 0; a < argc && inst->src1 + a < tc; a++)
                    used[inst->src1 + a] = 1;
            }

            /* STORE uses dest as the value to store */
            if (inst->op == IR_STORE && inst->dest >= 0 && inst->dest < tc)
                used[inst->dest] = 1;
        }
    }

    /* Remove dead instructions: dest is unused and no side effects */
    for (int bi = 0; bi < fn->block_count; bi++) {
        IRBlock *blk = &fn->blocks[bi];
        int write = 0;
        for (int read = 0; read < blk->count; read++) {
            IRInst *inst = &blk->instrs[read];
            int dead = 0;

            if (!has_side_effect(inst->op) &&
                inst->dest >= 0 && inst->dest < tc &&
                !used[inst->dest]) {
                dead = 1;
            }

            if (dead) {
                free(inst->str_val);
            } else {
                blk->instrs[write++] = blk->instrs[read];
            }
        }
        blk->count = write;
    }

    /* --- Sub-pass 3: Unreachable block removal --- */
    if (fn->block_count <= 1) {
        free(used);
        return;
    }

    int *reachable = calloc(fn->block_count, sizeof(int));
    /* BFS/DFS from block 0 */
    int *stack = malloc(fn->block_count * sizeof(int));
    int sp = 0;
    stack[sp++] = 0;
    reachable[0] = 1;

    while (sp > 0) {
        int bi = stack[--sp];
        IRBlock *blk = &fn->blocks[bi];
        for (int ii = 0; ii < blk->count; ii++) {
            IRInst *inst = &blk->instrs[ii];
            int targets[2] = {-1, -1};
            int nt = 0;
            if (inst->op == IR_JUMP)
                targets[nt++] = inst->label;
            else if (inst->op == IR_BRANCH) {
                targets[nt++] = inst->label;
                targets[nt++] = (int)inst->int_val;
            }
            for (int t = 0; t < nt; t++) {
                int tgt = targets[t];
                if (tgt >= 0 && tgt < fn->block_count && !reachable[tgt]) {
                    reachable[tgt] = 1;
                    stack[sp++] = tgt;
                }
            }
        }
    }

    /* Clear unreachable blocks (don't remove to preserve indices) */
    for (int bi = 0; bi < fn->block_count; bi++) {
        if (!reachable[bi]) {
            IRBlock *blk = &fn->blocks[bi];
            for (int ii = 0; ii < blk->count; ii++)
                free(blk->instrs[ii].str_val);
            blk->count = 0;
        }
    }

    free(stack);
    free(reachable);
    free(used);
}
