#include "codegen.h"
#include "lexer.h"   /* TokenType constants for binary ops */

/* ------------------------------------------------------------------ */
/*  Code-generation context                                            */
/* ------------------------------------------------------------------ */

/* Register names for System V AMD64 ABI argument passing */
static const char *arg_regs[] = { "rdi", "rsi", "rdx", "rcx", "r8", "r9" };

typedef struct {
    char *name;
    int   offset;  /* positive: [rbp - offset] */
} Local;

typedef struct {
    FILE *out;

    /* per-function locals (params + variables) — dynamically grown */
    Local *locals;
    int    local_count;
    int    local_cap;
    int    stack_size;      /* total bytes allocated (16-byte aligned) */

    /* string literals collected across the whole program — dynamically grown */
    char **strings;
    int    string_count;
    int    string_cap;

    /* unique label counter */
    int    label_id;

    /* loop label stack for break/continue — dynamically grown.
       Each nested loop pushes its continue and break target labels.
       'continue' jumps to continue_labels[top], 'break' jumps to break_labels[top]. */
    int   *continue_labels;
    int   *break_labels;
    int    loop_depth;
    int    loop_cap;
} GenCtx;

/* ------------------------------------------------------------------ */
/*  Helpers                                                            */
/* ------------------------------------------------------------------ */

static void emit(GenCtx *g, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g->out, fmt, ap);
    va_end(ap);
    fputc('\n', g->out);
}

static int new_label(GenCtx *g) {
    return g->label_id++;
}

/* Register (or reuse) a string literal; returns its index. */
static int intern_string(GenCtx *g, const char *s) {
    for (int i = 0; i < g->string_count; i++)
        if (strcmp(g->strings[i], s) == 0) return i;
    if (g->string_count >= g->string_cap) {
        int new_cap = g->string_cap ? g->string_cap * 2 : 32;
        g->strings = realloc(g->strings, new_cap * sizeof(char *));
        g->string_cap = new_cap;
    }
    g->strings[g->string_count] = str_dup(s);
    return g->string_count++;
}

/* Find a local variable's rbp offset.  Returns -1 if not found.
   Scans backward so the most recently declared variable wins (block scoping). */
static int find_local(GenCtx *g, const char *name) {
    for (int i = g->local_count - 1; i >= 0; i--)
        if (g->locals[i].name && strcmp(g->locals[i].name, name) == 0)
            return g->locals[i].offset;
    return -1;
}

/* Add a local; returns its rbp offset. */
static int add_local(GenCtx *g, const char *name) {
    if (g->local_count >= g->local_cap) {
        int new_cap = g->local_cap ? g->local_cap * 2 : 32;
        g->locals = realloc(g->locals, new_cap * sizeof(Local));
        memset(g->locals + g->local_cap, 0, (new_cap - g->local_cap) * sizeof(Local));
        g->local_cap = new_cap;
    }
    int off = (g->local_count + 1) * 8;
    g->locals[g->local_count].name   = str_dup(name);
    g->locals[g->local_count].offset = off;
    g->local_count++;
    return off;
}

/* Reserve n anonymous stack slots; returns rbp offset of the first slot. */
static int reserve_slots(GenCtx *g, int n) {
    int needed = g->local_count + n;
    while (needed > g->local_cap) {
        int new_cap = g->local_cap ? g->local_cap * 2 : 32;
        g->locals = realloc(g->locals, new_cap * sizeof(Local));
        memset(g->locals + g->local_cap, 0, (new_cap - g->local_cap) * sizeof(Local));
        g->local_cap = new_cap;
    }
    int base_off = (g->local_count + 1) * 8;
    g->local_count += n;
    return base_off;
}

/* Count all locals (params + var decls) in a function so we can emit
   `sub rsp, N` at the prologue.  Walk the body recursively. */
static int count_locals_block(Node *blk);

/* Count inline stack slots needed by array literals in an expression tree. */
static int count_array_slots(Node *n) {
    if (!n) return 0;
    int c = 0;
    switch (n->kind) {
    case NODE_ARRAY_LIT:
        c += n->array_lit.count + 1;   /* length slot + element slots */
        for (int i = 0; i < n->array_lit.count; i++)
            c += count_array_slots(n->array_lit.elems[i]);
        break;
    case NODE_BINARY_EXPR:
        c += count_array_slots(n->binary.left);
        c += count_array_slots(n->binary.right);
        break;
    case NODE_UNARY_EXPR:
        c += count_array_slots(n->unary.operand);
        break;
    case NODE_CALL_EXPR:
        /* struct constructor: reserve slots for fields */
        if (n->type.kind == TYPE_STRUCT)
            c += n->call.arg_count;
        for (int i = 0; i < n->call.arg_count; i++)
            c += count_array_slots(n->call.args[i]);
        break;
    case NODE_INDEX_EXPR:
        c += count_array_slots(n->index.array);
        c += count_array_slots(n->index.idx);
        break;
    case NODE_FIELD_EXPR:
        c += count_array_slots(n->field.object);
        break;
    default: break;
    }
    return c;
}

static int count_locals_node(Node *n) {
    int c = 0;
    switch (n->kind) {
    case NODE_VAR_DECL:
        c = 1 + count_array_slots(n->var_decl.init);
        break;
    case NODE_ASSIGN:
        c = count_array_slots(n->assign.value);
        break;
    case NODE_INDEX_ASSIGN:
        c = count_array_slots(n->index_assign.value);
        break;
    case NODE_FIELD_ASSIGN:
        c = count_array_slots(n->field_assign.value);
        break;
    case NODE_IF_STMT:
        c += count_locals_block(n->if_stmt.then_block);
        if (n->if_stmt.else_block)
            c += count_locals_block(n->if_stmt.else_block);
        break;
    case NODE_WHILE_STMT:
        c += count_locals_block(n->while_stmt.body);
        break;
    case NODE_FOR_STMT:
        /* +1 for the iterator variable, +1 for the end-bound temp */
        c += 2 + count_locals_block(n->for_stmt.body);
        break;
    case NODE_PRINT_STMT:
        c = count_array_slots(n->print_stmt.value);
        break;
    case NODE_RETURN_STMT:
        if (n->return_stmt.value)
            c = count_array_slots(n->return_stmt.value);
        break;
    case NODE_EXPR_STMT:
        c = count_array_slots(n->expr_stmt.expr);
        break;
    default: break;
    }
    return c;
}

static int count_locals_block(Node *blk) {
    int c = 0;
    for (int i = 0; i < blk->block.count; i++)
        c += count_locals_node(blk->block.stmts[i]);
    return c;
}

/* ------------------------------------------------------------------ */
/*  Pre-pass: collect every string literal in the AST                  */
/* ------------------------------------------------------------------ */

static void collect_strings(GenCtx *g, Node *n) {
    if (!n) return;
    switch (n->kind) {
    case NODE_STR_LIT:
        intern_string(g, n->str_lit.value);
        break;
    case NODE_PROGRAM:
        for (int i = 0; i < n->program.count; i++)
            collect_strings(g, n->program.decls[i]);
        break;
    case NODE_FUNC_DECL:
        collect_strings(g, n->func_decl.body);
        break;
    case NODE_BLOCK:
        for (int i = 0; i < n->block.count; i++)
            collect_strings(g, n->block.stmts[i]);
        break;
    case NODE_VAR_DECL:    collect_strings(g, n->var_decl.init);     break;
    case NODE_ASSIGN:      collect_strings(g, n->assign.value);      break;
    case NODE_PRINT_STMT:   collect_strings(g, n->print_stmt.value);  break;
    case NODE_EXPR_STMT:    collect_strings(g, n->expr_stmt.expr);    break;
    case NODE_RETURN_STMT:
        if (n->return_stmt.value) collect_strings(g, n->return_stmt.value);
        break;
    case NODE_IF_STMT:
        collect_strings(g, n->if_stmt.cond);
        collect_strings(g, n->if_stmt.then_block);
        if (n->if_stmt.else_block) collect_strings(g, n->if_stmt.else_block);
        break;
    case NODE_WHILE_STMT:
        collect_strings(g, n->while_stmt.cond);
        collect_strings(g, n->while_stmt.body);
        break;
    case NODE_FOR_STMT:
        collect_strings(g, n->for_stmt.start);
        collect_strings(g, n->for_stmt.end);
        collect_strings(g, n->for_stmt.body);
        break;
    case NODE_BINARY_EXPR:
        collect_strings(g, n->binary.left);
        collect_strings(g, n->binary.right);
        break;
    case NODE_UNARY_EXPR:
        collect_strings(g, n->unary.operand);
        break;
    case NODE_CALL_EXPR:
        for (int i = 0; i < n->call.arg_count; i++)
            collect_strings(g, n->call.args[i]);
        break;
    case NODE_ARRAY_LIT:
        for (int i = 0; i < n->array_lit.count; i++)
            collect_strings(g, n->array_lit.elems[i]);
        break;
    case NODE_INDEX_EXPR:
        collect_strings(g, n->index.array);
        collect_strings(g, n->index.idx);
        break;
    case NODE_INDEX_ASSIGN:
        collect_strings(g, n->index_assign.array);
        collect_strings(g, n->index_assign.idx);
        collect_strings(g, n->index_assign.value);
        break;
    case NODE_FIELD_EXPR:
        collect_strings(g, n->field.object);
        break;
    case NODE_FIELD_ASSIGN:
        collect_strings(g, n->field_assign.object);
        collect_strings(g, n->field_assign.value);
        break;
    case NODE_STRUCT_DECL:
        break;
    default: break;
    }
}

/* ------------------------------------------------------------------ */
/*  Expression codegen — result always goes to rax                     */
/* ------------------------------------------------------------------ */

static void gen_expr(GenCtx *g, Node *n) {
    switch (n->kind) {

    case NODE_INT_LIT:
        emit(g, "    mov rax, %ld", n->int_lit.value);
        break;

    case NODE_BOOL_LIT:
        emit(g, "    mov rax, %d", n->bool_lit.value);
        break;

    case NODE_STR_LIT: {
        int idx = intern_string(g, n->str_lit.value);
        emit(g, "    lea rax, [rel _str%d]", idx);
        break;
    }

    case NODE_IDENT: {
        int off = find_local(g, n->ident.name);
        if (off < 0) die("codegen: unknown variable '%s'", n->ident.name);
        emit(g, "    mov rax, [rbp - %d]", off);
        break;
    }

    case NODE_UNARY_EXPR:
        gen_expr(g, n->unary.operand);
        if (n->unary.op == TOK_MINUS)
            emit(g, "    neg rax");
        else if (n->unary.op == TOK_NOT)
            emit(g, "    xor rax, 1");
        break;

    case NODE_BINARY_EXPR: {
        int op = n->binary.op;

        /* logical and / or : both operands, bitwise on 0/1 values */
        if (op == TOK_AND || op == TOK_OR) {
            gen_expr(g, n->binary.left);
            emit(g, "    push rax");
            gen_expr(g, n->binary.right);
            emit(g, "    pop rcx");
            if (op == TOK_AND) emit(g, "    and rax, rcx");
            else               emit(g, "    or  rax, rcx");
            break;
        }

        /* arithmetic + comparison: eval left, push, eval right, operate */
        gen_expr(g, n->binary.left);
        emit(g, "    push rax");
        gen_expr(g, n->binary.right);
        emit(g, "    mov rcx, rax");   /* right in rcx */
        emit(g, "    pop rax");        /* left  in rax */

        switch (op) {
        case TOK_PLUS:  emit(g, "    add rax, rcx"); break;
        case TOK_MINUS: emit(g, "    sub rax, rcx"); break;
        case TOK_STAR:  emit(g, "    imul rax, rcx"); break;
        case TOK_SLASH:
            emit(g, "    cqo");
            emit(g, "    idiv rcx");
            break;
        case TOK_PERCENT:
            emit(g, "    cqo");
            emit(g, "    idiv rcx");
            emit(g, "    mov rax, rdx");
            break;
        case TOK_EQ:
            emit(g, "    cmp rax, rcx");
            emit(g, "    sete al");
            emit(g, "    movzx rax, al");
            break;
        case TOK_NEQ:
            emit(g, "    cmp rax, rcx");
            emit(g, "    setne al");
            emit(g, "    movzx rax, al");
            break;
        case TOK_LT:
            emit(g, "    cmp rax, rcx");
            emit(g, "    setl al");
            emit(g, "    movzx rax, al");
            break;
        case TOK_GT:
            emit(g, "    cmp rax, rcx");
            emit(g, "    setg al");
            emit(g, "    movzx rax, al");
            break;
        case TOK_LEQ:
            emit(g, "    cmp rax, rcx");
            emit(g, "    setle al");
            emit(g, "    movzx rax, al");
            break;
        case TOK_GEQ:
            emit(g, "    cmp rax, rcx");
            emit(g, "    setge al");
            emit(g, "    movzx rax, al");
            break;
        default:
            die("codegen: unknown binary op %d", op);
        }
        break;
    }

    case NODE_CALL_EXPR: {
        /* built-in: len(array) → load length from base pointer */
        if (strcmp(n->call.name, "len") == 0) {
            gen_expr(g, n->call.args[0]);
            emit(g, "    mov rax, [rax]");   /* length is first slot */
            break;
        }
        /* struct constructor: allocate stack slots and store fields */
        if (n->type.kind == TYPE_STRUCT) {
            int fc = n->type.sdef->field_count;
            int base_off = reserve_slots(g, fc);
            int end_off = base_off + (fc - 1) * 8;
            for (int i = 0; i < fc; i++) {
                gen_expr(g, n->call.args[i]);
                emit(g, "    mov [rbp - %d], rax", end_off - i * 8);
            }
            emit(g, "    lea rax, [rbp - %d]", end_off);
            break;
        }
        /* evaluate args onto the stack first (right to left is fine;
           we'll pop into the right registers) */
        for (int i = 0; i < n->call.arg_count; i++) {
            gen_expr(g, n->call.args[i]);
            emit(g, "    push rax");
        }
        /* pop into argument registers (first arg → rdi, etc.) */
        for (int i = n->call.arg_count - 1; i >= 0; i--) {
            emit(g, "    pop %s", arg_regs[i]);
        }
        /* call */
        const char *label = strcmp(n->call.name, "main") == 0
                                ? "main" : n->call.name;
        emit(g, "    call _fn_%s", label);
        break;
    }

    case NODE_ARRAY_LIT: {
        /* Stack layout (low addr → high addr):
           [length, elem0, elem1, ...]
           The pointer (in rax) is the address of the length slot.
           Since stack offsets from rbp grow into lower addresses, we store
           the length at the highest offset (lowest address) so that
           ptr + 8 reaches elem[0], ptr + 16 reaches elem[1], etc. */
        int count = n->array_lit.count;
        int base_off = reserve_slots(g, count + 1);
        int end_off = base_off + count * 8;   /* offset of length slot */

        /* store length at the lowest address */
        emit(g, "    mov qword [rbp - %d], %d", end_off, count);

        /* store elements: elem[i] at [rbp - (end_off - (i+1)*8)] */
        for (int i = 0; i < count; i++) {
            gen_expr(g, n->array_lit.elems[i]);
            emit(g, "    mov [rbp - %d], rax", end_off - (i + 1) * 8);
        }

        /* result: pointer to the length slot */
        emit(g, "    lea rax, [rbp - %d]", end_off);
        break;
    }

    case NODE_INDEX_EXPR: {
        /* array[index]: base pointer + 8 + index*8 */
        gen_expr(g, n->index.array);
        emit(g, "    push rax");             /* save base pointer */
        gen_expr(g, n->index.idx);
        emit(g, "    mov rcx, rax");         /* index in rcx */
        emit(g, "    pop rax");              /* base in rax */
        emit(g, "    mov rax, [rax + 8 + rcx*8]");  /* skip length, index */
        break;
    }

    case NODE_FIELD_EXPR: {
        /* object.field: base pointer + field_idx * 8 */
        gen_expr(g, n->field.object);
        emit(g, "    mov rax, [rax + %d]", n->field.field_idx * 8);
        break;
    }

    default:
        die("codegen: unexpected expression kind %d", n->kind);
    }
}

/* ------------------------------------------------------------------ */
/*  Statement codegen                                                  */
/* ------------------------------------------------------------------ */

static void gen_block(GenCtx *g, Node *blk);

static void gen_stmt(GenCtx *g, Node *n) {
    switch (n->kind) {

    case NODE_VAR_DECL: {
        int off = add_local(g, n->var_decl.name);
        gen_expr(g, n->var_decl.init);
        emit(g, "    mov [rbp - %d], rax", off);
        break;
    }

    case NODE_ASSIGN: {
        int off = find_local(g, n->assign.name);
        if (off < 0) die("codegen: unknown variable '%s'", n->assign.name);
        gen_expr(g, n->assign.value);
        emit(g, "    mov [rbp - %d], rax", off);
        break;
    }

    case NODE_IF_STMT: {
        int lbl_else = new_label(g);
        int lbl_end  = new_label(g);
        gen_expr(g, n->if_stmt.cond);
        emit(g, "    cmp rax, 0");
        emit(g, "    je .L%d", n->if_stmt.else_block ? lbl_else : lbl_end);
        gen_block(g, n->if_stmt.then_block);
        if (n->if_stmt.else_block) {
            emit(g, "    jmp .L%d", lbl_end);
            emit(g, ".L%d:", lbl_else);
            gen_block(g, n->if_stmt.else_block);
        }
        emit(g, ".L%d:", lbl_end);
        break;
    }

    case NODE_WHILE_STMT: {
        /* while loops use two labels: start (condition) and end.
           'continue' jumps back to start, 'break' jumps to end. */
        int lbl_start = new_label(g);
        int lbl_end   = new_label(g);

        /* push onto loop label stack so break/continue know their targets */
        if (g->loop_depth >= g->loop_cap) {
            int new_cap = g->loop_cap ? g->loop_cap * 2 : 16;
            g->continue_labels = realloc(g->continue_labels, new_cap * sizeof(int));
            g->break_labels    = realloc(g->break_labels,    new_cap * sizeof(int));
            g->loop_cap = new_cap;
        }
        g->continue_labels[g->loop_depth] = lbl_start;
        g->break_labels[g->loop_depth]    = lbl_end;
        g->loop_depth++;

        emit(g, ".L%d:", lbl_start);
        gen_expr(g, n->while_stmt.cond);
        emit(g, "    cmp rax, 0");
        emit(g, "    je .L%d", lbl_end);
        gen_block(g, n->while_stmt.body);
        emit(g, "    jmp .L%d", lbl_start);
        emit(g, ".L%d:", lbl_end);

        g->loop_depth--;
        break;
    }

    case NODE_FOR_STMT: {
        /* for i in range(start, end):
              body

           Assembly pattern:
             eval start → store in [i]
             eval end   → store in [end_tmp]
           .Lcond:
             cmp [i], [end_tmp]
             jge .Lend           ; i >= end → done
             ... body ...
           .Lcontinue:
             inc [i]             ; i = i + 1
             jmp .Lcond
           .Lend:

           We need two local slots: one for 'i', one for the end bound. */
        int off_i   = add_local(g, n->for_stmt.var);
        int off_end = add_local(g, "__for_end");

        /* evaluate and store start value */
        gen_expr(g, n->for_stmt.start);
        emit(g, "    mov [rbp - %d], rax", off_i);

        /* evaluate and store end value */
        gen_expr(g, n->for_stmt.end);
        emit(g, "    mov [rbp - %d], rax", off_end);

        int lbl_cond     = new_label(g);
        int lbl_continue = new_label(g);
        int lbl_end      = new_label(g);

        /* push loop labels — continue goes to increment, not condition */
        if (g->loop_depth >= g->loop_cap) {
            int new_cap = g->loop_cap ? g->loop_cap * 2 : 16;
            g->continue_labels = realloc(g->continue_labels, new_cap * sizeof(int));
            g->break_labels    = realloc(g->break_labels,    new_cap * sizeof(int));
            g->loop_cap = new_cap;
        }
        g->continue_labels[g->loop_depth] = lbl_continue;
        g->break_labels[g->loop_depth]    = lbl_end;
        g->loop_depth++;

        /* condition check */
        emit(g, ".L%d:", lbl_cond);
        emit(g, "    mov rax, [rbp - %d]", off_i);
        emit(g, "    cmp rax, [rbp - %d]", off_end);
        emit(g, "    jge .L%d", lbl_end);

        /* body */
        gen_block(g, n->for_stmt.body);

        /* increment step (where 'continue' lands) */
        emit(g, ".L%d:", lbl_continue);
        emit(g, "    mov rax, [rbp - %d]", off_i);
        emit(g, "    inc rax");
        emit(g, "    mov [rbp - %d], rax", off_i);
        emit(g, "    jmp .L%d", lbl_cond);

        emit(g, ".L%d:", lbl_end);

        g->loop_depth--;
        break;
    }

    case NODE_BREAK_STMT:
        /* jump to the end label of the innermost enclosing loop */
        emit(g, "    jmp .L%d", g->break_labels[g->loop_depth - 1]);
        break;

    case NODE_CONTINUE_STMT:
        /* jump to the continue label of the innermost enclosing loop */
        emit(g, "    jmp .L%d", g->continue_labels[g->loop_depth - 1]);
        break;

    case NODE_RETURN_STMT:
        if (n->return_stmt.value) {
            gen_expr(g, n->return_stmt.value);
        } else {
            /* void return — no value, just clean up and return */
            emit(g, "    xor eax, eax");
        }
        emit(g, "    leave");
        emit(g, "    ret");
        break;

    case NODE_PRINT_STMT: {
        gen_expr(g, n->print_stmt.value);
        HtbType t = n->print_stmt.value->type;
        if (t.kind == TYPE_INT) {
            emit(g, "    mov rsi, rax");
            emit(g, "    lea rdi, [rel _fmt_int]");
        } else if (t.kind == TYPE_STR) {
            emit(g, "    mov rsi, rax");
            emit(g, "    lea rdi, [rel _fmt_str]");
        } else if (t.kind == TYPE_BOOL) {
            /* convert 0/1 to "false"/"true" pointer */
            int lbl_true  = new_label(g);
            int lbl_done  = new_label(g);
            emit(g, "    cmp rax, 0");
            emit(g, "    jne .L%d", lbl_true);
            emit(g, "    lea rsi, [rel _bool_false]");
            emit(g, "    jmp .L%d", lbl_done);
            emit(g, ".L%d:", lbl_true);
            emit(g, "    lea rsi, [rel _bool_true]");
            emit(g, ".L%d:", lbl_done);
            emit(g, "    lea rdi, [rel _fmt_str]");
        }
        emit(g, "    xor eax, eax");
        emit(g, "    call printf");
        break;
    }

    case NODE_EXPR_STMT:
        gen_expr(g, n->expr_stmt.expr);
        break;

    case NODE_INDEX_ASSIGN: {
        /* arr[idx] = value:
           eval value → push; eval array base → push; eval index → rcx
           pop base → rax; pop value → rdx; store at [rax + 8 + rcx*8] */
        gen_expr(g, n->index_assign.value);
        emit(g, "    push rax");             /* save value */
        gen_expr(g, n->index_assign.array);
        emit(g, "    push rax");             /* save base pointer */
        gen_expr(g, n->index_assign.idx);
        emit(g, "    mov rcx, rax");         /* index in rcx */
        emit(g, "    pop rax");              /* base in rax */
        emit(g, "    pop rdx");              /* value in rdx */
        emit(g, "    mov [rax + 8 + rcx*8], rdx");
        break;
    }

    case NODE_FIELD_ASSIGN: {
        /* obj.field = value:
           eval value → push; eval object → rax (pointer);
           pop value → rdx; store at [rax + field_idx*8] */
        gen_expr(g, n->field_assign.value);
        emit(g, "    push rax");             /* save value */
        gen_expr(g, n->field_assign.object);
        emit(g, "    pop rdx");              /* value in rdx */
        emit(g, "    mov [rax + %d], rdx", n->field_assign.field_idx * 8);
        break;
    }

    default:
        die("codegen: unexpected statement kind %d", n->kind);
    }
}

static void gen_block(GenCtx *g, Node *blk) {
    for (int i = 0; i < blk->block.count; i++)
        gen_stmt(g, blk->block.stmts[i]);
}

/* ------------------------------------------------------------------ */
/*  Function codegen                                                   */
/* ------------------------------------------------------------------ */

static void gen_func(GenCtx *g, Node *fn) {
    /* reset locals for this function — free names but keep the buffer */
    for (int i = 0; i < g->local_count; i++) {
        free(g->locals[i].name);
        g->locals[i].name = NULL;
        g->locals[i].offset = 0;
    }
    g->local_count = 0;

    /* determine label */
    int is_main = strcmp(fn->func_decl.name, "main") == 0;
    if (is_main)
        emit(g, "main:");
    else
        emit(g, "_fn_%s:", fn->func_decl.name);

    /* prologue */
    emit(g, "    push rbp");
    emit(g, "    mov rbp, rsp");

    /* count total locals: params + var decls in body */
    int n_locals = fn->func_decl.param_count
                 + count_locals_block(fn->func_decl.body);
    int frame_size = n_locals * 8;
    if (frame_size % 16 != 0) frame_size += 8;  /* 16-byte align */
    g->stack_size = frame_size;
    if (frame_size > 0)
        emit(g, "    sub rsp, %d", frame_size);

    /* spill parameters from registers to stack */
    for (int i = 0; i < fn->func_decl.param_count; i++) {
        int off = add_local(g, fn->func_decl.params[i].name);
        emit(g, "    mov [rbp - %d], %s", off, arg_regs[i]);
    }

    /* body */
    gen_block(g, fn->func_decl.body);

    /* implicit return 0 safety net (for main especially) */
    emit(g, "    xor eax, eax");
    emit(g, "    leave");
    emit(g, "    ret");
    emit(g, "");
}

/* ------------------------------------------------------------------ */
/*  Top-level codegen                                                  */
/* ------------------------------------------------------------------ */

void codegen(Node *program, const char *output_path) {
    GenCtx g = {0};
    g.out = fopen(output_path, "w");
    if (!g.out) die("cannot open output file: %s", output_path);

    /* collect all string literals first */
    collect_strings(&g, program);

    /* ---- .data section ---- */
    emit(&g, "section .data");
    emit(&g, "    _fmt_int  db \"%%ld\", 10, 0");
    emit(&g, "    _fmt_str  db \"%%s\", 10, 0");
    emit(&g, "    _bool_true  db \"true\", 0");
    emit(&g, "    _bool_false db \"false\", 0");
    for (int i = 0; i < g.string_count; i++) {
        fprintf(g.out, "    _str%d db ", i);
        /* emit each byte as an integer so we handle escapes cleanly */
        const char *s = g.strings[i];
        int first = 1;
        for (int j = 0; s[j]; j++) {
            unsigned char c;
            if (s[j] == '\\' && s[j+1]) {
                j++;
                switch (s[j]) {
                    case 'n':  c = '\n'; break;
                    case 't':  c = '\t'; break;
                    case '\\': c = '\\'; break;
                    case '"':  c = '"';  break;
                    default:   c = s[j]; break;
                }
            } else {
                c = (unsigned char)s[j];
            }
            if (!first) fprintf(g.out, ", ");
            fprintf(g.out, "%u", c);
            first = 0;
        }
        if (!first) fprintf(g.out, ", ");
        fprintf(g.out, "0\n");
    }
    emit(&g, "");

    /* ---- .text section ---- */
    emit(&g, "section .text");
    emit(&g, "    global main");
    emit(&g, "    extern printf");
    emit(&g, "");

    /* emit each function (skip struct declarations — they have no runtime code) */
    for (int i = 0; i < program->program.count; i++) {
        Node *d = program->program.decls[i];
        if (d->kind == NODE_FUNC_DECL)
            gen_func(&g, d);
    }

    fclose(g.out);

    /* cleanup */
    for (int i = 0; i < g.string_count; i++)
        free(g.strings[i]);
    free(g.strings);
    for (int i = 0; i < g.local_count; i++)
        free(g.locals[i].name);
    free(g.locals);
    free(g.continue_labels);
    free(g.break_labels);
}
