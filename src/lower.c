#include "lower.h"
#include "lexer.h"   /* TokenType for binary op mapping */

/* ------------------------------------------------------------------ */
/*  Lowering context                                                   */
/* ------------------------------------------------------------------ */

typedef struct { char *name; int temp; } VarEntry;

typedef struct {
    IRProg  *prog;
    IRFunc  *func;          /* current function being lowered     */
    int      cur_block;     /* index into func->blocks            */
    int      temp_count;    /* monotonic temp counter per func    */

    /* variable → temp mapping with scope marks */
    VarEntry *vars;
    int       var_count;
    int       var_cap;
    int      *scope_marks;  /* stack of var_count at push_scope   */
    int       scope_depth;
    int       scope_cap;

    /* loop context */
    int      *continue_blocks;
    int      *break_blocks;
    int       loop_depth;
    int       loop_cap;
} LowerCtx;

/* ------------------------------------------------------------------ */
/*  Helpers                                                            */
/* ------------------------------------------------------------------ */

static int new_temp(LowerCtx *ctx) {
    return ctx->temp_count++;
}

static void emit(LowerCtx *ctx, IRInst inst) {
    ir_block_add(&ctx->func->blocks[ctx->cur_block], inst);
}

static int new_block(LowerCtx *ctx, const char *name) {
    return ir_func_add_block(ctx->func, name);
}

static void switch_to(LowerCtx *ctx, int block_idx) {
    ctx->cur_block = block_idx;
}

/* Scope management */
static void push_scope(LowerCtx *ctx) {
    if (ctx->scope_depth >= ctx->scope_cap) {
        int new_cap = ctx->scope_cap ? ctx->scope_cap * 2 : 8;
        ctx->scope_marks = realloc(ctx->scope_marks, new_cap * sizeof(int));
        ctx->scope_cap = new_cap;
    }
    ctx->scope_marks[ctx->scope_depth++] = ctx->var_count;
}

static void pop_scope(LowerCtx *ctx) {
    int mark = ctx->scope_marks[--ctx->scope_depth];
    for (int i = mark; i < ctx->var_count; i++)
        free(ctx->vars[i].name);
    ctx->var_count = mark;
}

/* Register a variable in current scope, returns its temp. */
static int add_var(LowerCtx *ctx, const char *name) {
    if (ctx->var_count >= ctx->var_cap) {
        int new_cap = ctx->var_cap ? ctx->var_cap * 2 : 16;
        ctx->vars = realloc(ctx->vars, new_cap * sizeof(VarEntry));
        ctx->var_cap = new_cap;
    }
    int t = new_temp(ctx);
    ctx->vars[ctx->var_count].name = str_dup(name);
    ctx->vars[ctx->var_count].temp = t;
    ctx->var_count++;
    return t;
}

/* Look up a variable (scans backward for block scoping). */
static int find_var(LowerCtx *ctx, const char *name) {
    for (int i = ctx->var_count - 1; i >= 0; i--)
        if (strcmp(ctx->vars[i].name, name) == 0)
            return ctx->vars[i].temp;
    die("lower: undefined variable '%s'", name);
    return -1;
}

/* Loop stack */
static void push_loop(LowerCtx *ctx, int cont_blk, int brk_blk) {
    if (ctx->loop_depth >= ctx->loop_cap) {
        int new_cap = ctx->loop_cap ? ctx->loop_cap * 2 : 8;
        ctx->continue_blocks = realloc(ctx->continue_blocks, new_cap * sizeof(int));
        ctx->break_blocks    = realloc(ctx->break_blocks,    new_cap * sizeof(int));
        ctx->loop_cap = new_cap;
    }
    ctx->continue_blocks[ctx->loop_depth] = cont_blk;
    ctx->break_blocks[ctx->loop_depth]    = brk_blk;
    ctx->loop_depth++;
}

static void pop_loop(LowerCtx *ctx) {
    ctx->loop_depth--;
}

/* Construct a basic IRInst with common defaults. */
static IRInst mkinst(IROp op) {
    IRInst inst = {0};
    inst.op   = op;
    inst.dest = -1;
    inst.src1 = -1;
    inst.src2 = -1;
    inst.label = -1;
    return inst;
}

/* Map binary operator token to IR opcode. */
static IROp binop_to_ir(int tok) {
    switch (tok) {
    case TOK_PLUS:    return IR_ADD;
    case TOK_MINUS:   return IR_SUB;
    case TOK_STAR:    return IR_MUL;
    case TOK_SLASH:   return IR_DIV;
    case TOK_PERCENT: return IR_MOD;
    case TOK_EQ:      return IR_CMP_EQ;
    case TOK_NEQ:     return IR_CMP_NE;
    case TOK_LT:      return IR_CMP_LT;
    case TOK_GT:      return IR_CMP_GT;
    case TOK_LEQ:     return IR_CMP_LE;
    case TOK_GEQ:     return IR_CMP_GE;
    case TOK_AND:     return IR_AND;
    case TOK_OR:      return IR_OR;
    case TOK_AMP:     return IR_BIT_AND;
    case TOK_PIPE:    return IR_BIT_OR;
    case TOK_CARET:   return IR_BIT_XOR;
    case TOK_SHL:     return IR_SHL;
    case TOK_SHR:     return IR_SHR;
    default:          die("lower: unknown binary op %d", tok);
    }
    return IR_ADD; /* unreachable */
}

/* ------------------------------------------------------------------ */
/*  Expression lowering — returns temp holding result                  */
/* ------------------------------------------------------------------ */

static int lower_expr(LowerCtx *ctx, Node *n);
static void lower_stmt(LowerCtx *ctx, Node *n);
static void lower_block(LowerCtx *ctx, Node *blk);

static int lower_expr(LowerCtx *ctx, Node *n) {
    switch (n->kind) {

    case NODE_INT_LIT: {
        int t = new_temp(ctx);
        IRInst inst = mkinst(IR_CONST_INT);
        inst.dest    = t;
        inst.int_val = n->int_lit.value;
        emit(ctx, inst);
        return t;
    }

    case NODE_BOOL_LIT: {
        int t = new_temp(ctx);
        IRInst inst = mkinst(IR_CONST_BOOL);
        inst.dest    = t;
        inst.int_val = n->bool_lit.value;
        emit(ctx, inst);
        return t;
    }

    case NODE_FLOAT_LIT: {
        int t = new_temp(ctx);
        IRInst inst = mkinst(IR_CONST_FLOAT);
        inst.dest = t;
        /* bitcast double → int64_t so it fits in int_val */
        double dval = n->float_lit.value;
        memcpy(&inst.int_val, &dval, sizeof(dval));
        emit(ctx, inst);
        return t;
    }

    case NODE_STR_LIT: {
        int t = new_temp(ctx);
        int str_idx = ir_intern_string(ctx->prog, n->str_lit.value);
        IRInst inst = mkinst(IR_CONST_STR);
        inst.dest    = t;
        inst.str_val = str_dup(n->str_lit.value);
        inst.int_val = str_idx;
        emit(ctx, inst);
        return t;
    }

    case NODE_IDENT: {
        int var_t = find_var(ctx, n->ident.name);
        int t = new_temp(ctx);
        IRInst inst = mkinst(IR_COPY);
        inst.dest = t;
        inst.src1 = var_t;
        emit(ctx, inst);
        return t;
    }

    case NODE_UNARY_EXPR: {
        int t1 = lower_expr(ctx, n->unary.operand);
        int t  = new_temp(ctx);
        IROp uop;
        if (n->unary.op == TOK_MINUS) {
            uop = (n->unary.operand->type.kind == TYPE_FLOAT) ? IR_FNEG : IR_NEG;
        } else if (n->unary.op == TOK_TILDE) {
            uop = IR_BIT_NOT;
        } else {
            uop = IR_NOT;
        }
        IRInst inst = mkinst(uop);
        inst.dest = t;
        inst.src1 = t1;
        emit(ctx, inst);
        return t;
    }

    case NODE_BINARY_EXPR: {
        int t1 = lower_expr(ctx, n->binary.left);
        int t2 = lower_expr(ctx, n->binary.right);
        int t  = new_temp(ctx);
        IROp bop;
        if (n->binary.left->type.kind == TYPE_STR && n->binary.op == TOK_PLUS) {
            bop = IR_STR_CONCAT;
        } else if (n->binary.left->type.kind == TYPE_FLOAT) {
            /* float binary ops */
            switch (n->binary.op) {
            case TOK_PLUS:  bop = IR_FADD; break;
            case TOK_MINUS: bop = IR_FSUB; break;
            case TOK_STAR:  bop = IR_FMUL; break;
            case TOK_SLASH: bop = IR_FDIV; break;
            case TOK_EQ:    bop = IR_FCMP_EQ; break;
            case TOK_NEQ:   bop = IR_FCMP_NE; break;
            case TOK_LT:    bop = IR_FCMP_LT; break;
            case TOK_GT:    bop = IR_FCMP_GT; break;
            case TOK_LEQ:   bop = IR_FCMP_LE; break;
            case TOK_GEQ:   bop = IR_FCMP_GE; break;
            default:        bop = binop_to_ir(n->binary.op); break;
            }
        } else {
            bop = binop_to_ir(n->binary.op);
        }
        IRInst inst = mkinst(bop);
        inst.dest = t;
        inst.src1 = t1;
        inst.src2 = t2;
        emit(ctx, inst);
        return t;
    }

    case NODE_CALL_EXPR: {
        /* built-in: exit(code) */
        if (strcmp(n->call.name, "exit") == 0) {
            int t = lower_expr(ctx, n->call.args[0]);
            IRInst inst = mkinst(IR_EXIT);
            inst.src1 = t;
            emit(ctx, inst);
            return new_temp(ctx); /* dummy — exit never returns */
        }
        /* built-in: len(array) or len(str) */
        if (strcmp(n->call.name, "len") == 0) {
            int tp = lower_expr(ctx, n->call.args[0]);
            int t  = new_temp(ctx);
            if (n->call.args[0]->type.kind == TYPE_STR) {
                IRInst inst = mkinst(IR_STRLEN);
                inst.dest = t;
                inst.src1 = tp;
                emit(ctx, inst);
            } else {
                IRInst inst = mkinst(IR_LOAD);
                inst.dest    = t;
                inst.src1    = tp;
                inst.int_val = 0;
                emit(ctx, inst);
            }
            return t;
        }
        /* built-in math: sqrt/sin/cos/floor/ceil */
        {
            IROp mop = (IROp)-1;
            if (strcmp(n->call.name, "sqrt") == 0)  mop = IR_SQRT;
            if (strcmp(n->call.name, "sin") == 0)   mop = IR_SIN;
            if (strcmp(n->call.name, "cos") == 0)    mop = IR_COS;
            if (strcmp(n->call.name, "floor") == 0) mop = IR_FLOOR;
            if (strcmp(n->call.name, "ceil") == 0)  mop = IR_CEIL;
            if ((int)mop != -1) {
                int arg_t = lower_expr(ctx, n->call.args[0]);
                int t = new_temp(ctx);
                IRInst inst = mkinst(mop);
                inst.dest = t;
                inst.src1 = arg_t;
                emit(ctx, inst);
                return t;
            }
        }
        /* struct constructor */
        if (n->type.kind == TYPE_STRUCT) {
            int fc = n->type.sdef->field_count;
            /* alloca space for fields */
            int ptr_t = new_temp(ctx);
            IRInst alloc = mkinst(IR_ALLOCA);
            alloc.dest    = ptr_t;
            alloc.int_val = fc * 8;
            emit(ctx, alloc);
            /* store each field */
            for (int i = 0; i < fc; i++) {
                int val_t = lower_expr(ctx, n->call.args[i]);
                IRInst store = mkinst(IR_STORE);
                store.src1    = ptr_t;
                store.dest    = val_t;
                store.int_val = i * 8;
                emit(ctx, store);
            }
            return ptr_t;
        }
        /* normal function call */
        int *arg_temps = NULL;
        if (n->call.arg_count > 0)
            arg_temps = malloc(n->call.arg_count * sizeof(int));
        for (int i = 0; i < n->call.arg_count; i++)
            arg_temps[i] = lower_expr(ctx, n->call.args[i]);
        /* copy args into consecutive temps for the CALL instruction */
        int arg_base = ctx->temp_count;
        for (int i = 0; i < n->call.arg_count; i++) {
            int ct = new_temp(ctx);
            IRInst cp = mkinst(IR_COPY);
            cp.dest = ct;
            cp.src1 = arg_temps[i];
            emit(ctx, cp);
        }
        free(arg_temps);
        int t = new_temp(ctx);
        IRInst call = mkinst(IR_CALL);
        call.dest    = t;
        call.str_val = str_dup(n->call.name);
        call.src1    = arg_base;
        call.int_val = n->call.arg_count;
        emit(ctx, call);
        return t;
    }

    case NODE_ARRAY_LIT: {
        int count = n->array_lit.count;
        /* alloca (count+1) * 8 bytes: length slot + elements */
        int ptr_t = new_temp(ctx);
        IRInst alloc = mkinst(IR_ALLOCA);
        alloc.dest    = ptr_t;
        alloc.int_val = (count + 1) * 8;
        emit(ctx, alloc);
        /* store length at offset 0 */
        int len_t = new_temp(ctx);
        IRInst len_inst = mkinst(IR_CONST_INT);
        len_inst.dest    = len_t;
        len_inst.int_val = count;
        emit(ctx, len_inst);
        IRInst store_len = mkinst(IR_STORE);
        store_len.src1    = ptr_t;
        store_len.dest    = len_t;
        store_len.int_val = 0;
        emit(ctx, store_len);
        /* store each element at offset (i+1)*8 */
        for (int i = 0; i < count; i++) {
            int elem_t = lower_expr(ctx, n->array_lit.elems[i]);
            IRInst store = mkinst(IR_STORE);
            store.src1    = ptr_t;
            store.dest    = elem_t;
            store.int_val = (i + 1) * 8;
            emit(ctx, store);
        }
        return ptr_t;
    }

    case NODE_INDEX_EXPR: {
        if (n->index.array->type.kind == TYPE_STR) {
            /* string indexing: str[i] -> 1-char string */
            int str_t = lower_expr(ctx, n->index.array);
            int idx_t = lower_expr(ctx, n->index.idx);
            /* alloca 8 bytes for result buffer (char + null) */
            int buf_t = new_temp(ctx);
            IRInst alloc = mkinst(IR_ALLOCA);
            alloc.dest    = buf_t;
            alloc.int_val = 8;
            emit(ctx, alloc);
            /* STR_INDEX writes char+null into *buf_t */
            IRInst idx = mkinst(IR_STR_INDEX);
            idx.dest = buf_t;
            idx.src1 = str_t;
            idx.src2 = idx_t;
            emit(ctx, idx);
            return buf_t;
        }
        /* array indexing */
        int arr_t = lower_expr(ctx, n->index.array);
        int idx_t = lower_expr(ctx, n->index.idx);
        /* byte_off = (idx + 1) * 8 */
        int one_t = new_temp(ctx);
        IRInst one = mkinst(IR_CONST_INT);
        one.dest = one_t; one.int_val = 1;
        emit(ctx, one);
        int idx_plus_1 = new_temp(ctx);
        IRInst add1 = mkinst(IR_ADD);
        add1.dest = idx_plus_1; add1.src1 = idx_t; add1.src2 = one_t;
        emit(ctx, add1);
        int eight_t = new_temp(ctx);
        IRInst eight = mkinst(IR_CONST_INT);
        eight.dest = eight_t; eight.int_val = 8;
        emit(ctx, eight);
        int off_t = new_temp(ctx);
        IRInst mul = mkinst(IR_MUL);
        mul.dest = off_t; mul.src1 = idx_plus_1; mul.src2 = eight_t;
        emit(ctx, mul);
        /* load from arr_t + off_t */
        int t = new_temp(ctx);
        IRInst load = mkinst(IR_LOAD);
        load.dest = t;
        load.src1 = arr_t;
        load.src2 = off_t;
        load.int_val = 0;
        emit(ctx, load);
        return t;
    }

    case NODE_FIELD_EXPR: {
        int obj_t = lower_expr(ctx, n->field.object);
        int t = new_temp(ctx);
        IRInst load = mkinst(IR_LOAD);
        load.dest    = t;
        load.src1    = obj_t;
        load.int_val = n->field.field_idx * 8;
        emit(ctx, load);
        return t;
    }

    default:
        die("lower: unexpected expression kind %d", n->kind);
        return -1;
    }
}

/* ------------------------------------------------------------------ */
/*  Statement lowering                                                 */
/* ------------------------------------------------------------------ */

static void lower_stmt(LowerCtx *ctx, Node *n) {
    switch (n->kind) {

    case NODE_VAR_DECL: {
        int init_t = lower_expr(ctx, n->var_decl.init);
        int var_t  = add_var(ctx, n->var_decl.name);
        IRInst cp = mkinst(IR_COPY);
        cp.dest = var_t;
        cp.src1 = init_t;
        emit(ctx, cp);
        break;
    }

    case NODE_ASSIGN: {
        int val_t = lower_expr(ctx, n->assign.value);
        int var_t = find_var(ctx, n->assign.name);
        IRInst cp = mkinst(IR_COPY);
        cp.dest = var_t;
        cp.src1 = val_t;
        emit(ctx, cp);
        break;
    }

    case NODE_INDEX_ASSIGN: {
        int val_t = lower_expr(ctx, n->index_assign.value);
        int arr_t = lower_expr(ctx, n->index_assign.array);
        int idx_t = lower_expr(ctx, n->index_assign.idx);
        /* byte_off = (idx + 1) * 8 */
        int one_t = new_temp(ctx);
        IRInst one = mkinst(IR_CONST_INT);
        one.dest = one_t; one.int_val = 1;
        emit(ctx, one);
        int idx1 = new_temp(ctx);
        IRInst add1 = mkinst(IR_ADD);
        add1.dest = idx1; add1.src1 = idx_t; add1.src2 = one_t;
        emit(ctx, add1);
        int eight_t = new_temp(ctx);
        IRInst eight = mkinst(IR_CONST_INT);
        eight.dest = eight_t; eight.int_val = 8;
        emit(ctx, eight);
        int off_t = new_temp(ctx);
        IRInst mul = mkinst(IR_MUL);
        mul.dest = off_t; mul.src1 = idx1; mul.src2 = eight_t;
        emit(ctx, mul);
        /* store val at arr_t + off_t */
        IRInst store = mkinst(IR_STORE);
        store.src1 = arr_t;
        store.dest = val_t;
        store.src2 = off_t;
        store.int_val = 0;
        emit(ctx, store);
        break;
    }

    case NODE_FIELD_ASSIGN: {
        int val_t = lower_expr(ctx, n->field_assign.value);
        int obj_t = lower_expr(ctx, n->field_assign.object);
        IRInst store = mkinst(IR_STORE);
        store.src1    = obj_t;
        store.dest    = val_t;
        store.int_val = n->field_assign.field_idx * 8;
        emit(ctx, store);
        break;
    }

    case NODE_IF_STMT: {
        int tc = lower_expr(ctx, n->if_stmt.cond);
        int then_bb = new_block(ctx, "if_then");
        int end_bb;
        int else_bb = -1;
        if (n->if_stmt.else_block) {
            else_bb = new_block(ctx, "if_else");
            end_bb  = new_block(ctx, "if_end");
        } else {
            end_bb = new_block(ctx, "if_end");
        }
        IRInst br = mkinst(IR_BRANCH);
        br.src1    = tc;
        br.label   = then_bb;
        br.int_val = (else_bb >= 0) ? else_bb : end_bb;
        emit(ctx, br);
        /* then */
        switch_to(ctx, then_bb);
        lower_block(ctx, n->if_stmt.then_block);
        IRInst jmp_end = mkinst(IR_JUMP);
        jmp_end.label = end_bb;
        emit(ctx, jmp_end);
        /* else */
        if (n->if_stmt.else_block) {
            switch_to(ctx, else_bb);
            lower_block(ctx, n->if_stmt.else_block);
            IRInst jmp2 = mkinst(IR_JUMP);
            jmp2.label = end_bb;
            emit(ctx, jmp2);
        }
        switch_to(ctx, end_bb);
        break;
    }

    case NODE_WHILE_STMT: {
        int cond_bb = new_block(ctx, "while_cond");
        int body_bb = new_block(ctx, "while_body");
        int end_bb  = new_block(ctx, "while_end");
        /* jump to cond */
        IRInst jmp_cond = mkinst(IR_JUMP);
        jmp_cond.label = cond_bb;
        emit(ctx, jmp_cond);
        /* cond */
        switch_to(ctx, cond_bb);
        int tc = lower_expr(ctx, n->while_stmt.cond);
        IRInst br = mkinst(IR_BRANCH);
        br.src1    = tc;
        br.label   = body_bb;
        br.int_val = end_bb;
        emit(ctx, br);
        /* body */
        push_loop(ctx, cond_bb, end_bb);
        switch_to(ctx, body_bb);
        lower_block(ctx, n->while_stmt.body);
        IRInst jmp_back = mkinst(IR_JUMP);
        jmp_back.label = cond_bb;
        emit(ctx, jmp_back);
        pop_loop(ctx);
        switch_to(ctx, end_bb);
        break;
    }

    case NODE_FOR_STMT: {
        push_scope(ctx);
        /* lower start and end values */
        int start_t = lower_expr(ctx, n->for_stmt.start);
        int end_val  = lower_expr(ctx, n->for_stmt.end);
        /* create iterator variable */
        int iter_t = add_var(ctx, n->for_stmt.var);
        IRInst cp_start = mkinst(IR_COPY);
        cp_start.dest = iter_t;
        cp_start.src1 = start_t;
        emit(ctx, cp_start);
        /* also store end value in a dedicated temp */
        int end_t = new_temp(ctx);
        IRInst cp_end = mkinst(IR_COPY);
        cp_end.dest = end_t;
        cp_end.src1 = end_val;
        emit(ctx, cp_end);
        /* blocks */
        int cond_bb = new_block(ctx, "for_cond");
        int body_bb = new_block(ctx, "for_body");
        int incr_bb = new_block(ctx, "for_incr");
        int end_bb  = new_block(ctx, "for_end");
        /* jump to cond */
        IRInst jmp_cond = mkinst(IR_JUMP);
        jmp_cond.label = cond_bb;
        emit(ctx, jmp_cond);
        /* cond: iter < end ? */
        switch_to(ctx, cond_bb);
        int cmp_t = new_temp(ctx);
        IRInst cmp = mkinst(IR_CMP_LT);
        cmp.dest = cmp_t;
        cmp.src1 = iter_t;
        cmp.src2 = end_t;
        emit(ctx, cmp);
        IRInst br = mkinst(IR_BRANCH);
        br.src1    = cmp_t;
        br.label   = body_bb;
        br.int_val = end_bb;
        emit(ctx, br);
        /* body */
        push_loop(ctx, incr_bb, end_bb);
        switch_to(ctx, body_bb);
        lower_block(ctx, n->for_stmt.body);
        IRInst jmp_incr = mkinst(IR_JUMP);
        jmp_incr.label = incr_bb;
        emit(ctx, jmp_incr);
        pop_loop(ctx);
        /* incr: iter = iter + 1 */
        switch_to(ctx, incr_bb);
        int one_t = new_temp(ctx);
        IRInst one = mkinst(IR_CONST_INT);
        one.dest = one_t; one.int_val = 1;
        emit(ctx, one);
        int next_t = new_temp(ctx);
        IRInst add = mkinst(IR_ADD);
        add.dest = next_t; add.src1 = iter_t; add.src2 = one_t;
        emit(ctx, add);
        IRInst cp_next = mkinst(IR_COPY);
        cp_next.dest = iter_t;
        cp_next.src1 = next_t;
        emit(ctx, cp_next);
        IRInst jmp_back = mkinst(IR_JUMP);
        jmp_back.label = cond_bb;
        emit(ctx, jmp_back);
        switch_to(ctx, end_bb);
        pop_scope(ctx);
        break;
    }

    case NODE_BREAK_STMT: {
        IRInst jmp = mkinst(IR_JUMP);
        jmp.label = ctx->break_blocks[ctx->loop_depth - 1];
        emit(ctx, jmp);
        break;
    }

    case NODE_CONTINUE_STMT: {
        IRInst jmp = mkinst(IR_JUMP);
        jmp.label = ctx->continue_blocks[ctx->loop_depth - 1];
        emit(ctx, jmp);
        break;
    }

    case NODE_RETURN_STMT: {
        IRInst ret = mkinst(IR_RET);
        if (n->return_stmt.value) {
            int t = lower_expr(ctx, n->return_stmt.value);
            ret.src1 = t;
        }
        emit(ctx, ret);
        break;
    }

    case NODE_PRINT_STMT: {
        int t = lower_expr(ctx, n->print_stmt.value);
        TypeKind tk = n->print_stmt.value->type.kind;
        IROp op;
        if (tk == TYPE_INT)       op = IR_PRINT_INT;
        else if (tk == TYPE_STR)  op = IR_PRINT_STR;
        else if (tk == TYPE_FLOAT) op = IR_PRINT_FLOAT;
        else                      op = IR_PRINT_BOOL;
        IRInst pr = mkinst(op);
        pr.src1 = t;
        emit(ctx, pr);
        break;
    }

    case NODE_EXPR_STMT:
        lower_expr(ctx, n->expr_stmt.expr);
        break;

    default:
        die("lower: unexpected statement kind %d", n->kind);
    }
}

/* ------------------------------------------------------------------ */
/*  Block lowering                                                     */
/* ------------------------------------------------------------------ */

static void lower_block(LowerCtx *ctx, Node *blk) {
    push_scope(ctx);
    for (int i = 0; i < blk->block.count; i++)
        lower_stmt(ctx, blk->block.stmts[i]);
    pop_scope(ctx);
}

/* ------------------------------------------------------------------ */
/*  Function lowering                                                  */
/* ------------------------------------------------------------------ */

static void lower_func(LowerCtx *ctx, Node *fn) {
    IRFunc *irfn = ir_prog_add_func(ctx->prog, fn->func_decl.name,
                                     fn->func_decl.param_count);
    ctx->func       = irfn;
    ctx->temp_count = 0;
    ctx->var_count  = 0;
    ctx->scope_depth = 0;
    ctx->loop_depth  = 0;

    /* entry block */
    int entry = ir_func_add_block(irfn, "entry");
    ctx->cur_block = entry;

    /* params */
    push_scope(ctx);
    for (int i = 0; i < fn->func_decl.param_count; i++) {
        int t = add_var(ctx, fn->func_decl.params[i].name);
        IRInst param = mkinst(IR_PARAM);
        param.dest = t;
        param.src1 = i;
        emit(ctx, param);
    }

    /* body */
    lower_block(ctx, fn->func_decl.body);

    /* implicit void return (safety net) */
    IRInst ret = mkinst(IR_RET);
    emit(ctx, ret);

    pop_scope(ctx);

    /* record final temp count and alloca size */
    irfn->temp_count = ctx->temp_count;
    /* alloca_size is accumulated during emission (emit_nasm tracks it) */
}

/* ------------------------------------------------------------------ */
/*  Top-level entry point                                              */
/* ------------------------------------------------------------------ */

IRProg *lower(Node *program) {
    IRProg *prog = calloc(1, sizeof(IRProg));
    LowerCtx ctx = {0};
    ctx.prog = prog;

    for (int i = 0; i < program->program.count; i++) {
        Node *d = program->program.decls[i];
        if (d->kind == NODE_FUNC_DECL)
            lower_func(&ctx, d);
        /* struct declarations: no runtime code — skip */
    }

    /* cleanup lowering context (not the prog — caller owns that) */
    free(ctx.vars);
    free(ctx.scope_marks);
    free(ctx.continue_blocks);
    free(ctx.break_blocks);

    return prog;
}
