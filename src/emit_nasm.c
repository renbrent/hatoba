#include "emit_nasm.h"

/* ------------------------------------------------------------------ */
/*  Emit context                                                       */
/* ------------------------------------------------------------------ */

static const char *arg_regs[] = { "rdi", "rsi", "rdx", "rcx", "r8", "r9" };

/* Replace dots with underscores for NASM label safety.
   Returns a heap-allocated string; caller must free. */
static char *sanitize_label(const char *name) {
    char *buf = str_dup(name);
    for (char *p = buf; *p; p++)
        if (*p == '.') *p = '_';
    return buf;
}

typedef struct {
    FILE *out;
    int   alloca_offset;  /* running offset for ALLOCA within a function */
    int   temp_base;      /* byte offset where temps start: (temp+1)*8   */
    int   label_id;       /* unique label counter for print_bool etc.    */
} EmitCtx;

static void em(EmitCtx *e, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(e->out, fmt, ap);
    va_end(ap);
    fputc('\n', e->out);
}

static int new_label(EmitCtx *e) {
    return e->label_id++;
}

/* Load temp t into register reg. */
static void load_temp(EmitCtx *e, const char *reg, int t) {
    fprintf(e->out, "    mov %s, [rbp - %d]\n", reg, (t + 1) * 8);
}

/* Store register reg into temp t. */
static void store_temp(EmitCtx *e, const char *reg, int t) {
    fprintf(e->out, "    mov [rbp - %d], %s\n", (t + 1) * 8, reg);
}

/* ------------------------------------------------------------------ */
/*  Instruction emission                                               */
/* ------------------------------------------------------------------ */

static void emit_inst(EmitCtx *e, IRInst *inst, IRFunc *fn) {
    switch (inst->op) {

    case IR_CONST_INT:
        em(e, "    mov qword [rbp - %d], %ld",
           (inst->dest + 1) * 8, (long)inst->int_val);
        break;

    case IR_CONST_BOOL:
        em(e, "    mov qword [rbp - %d], %ld",
           (inst->dest + 1) * 8, (long)inst->int_val);
        break;

    case IR_CONST_STR: {
        /* int_val holds the string pool index */
        em(e, "    lea rax, [rel _str%ld]", (long)inst->int_val);
        store_temp(e, "rax", inst->dest);
        break;
    }

    case IR_COPY:
        load_temp(e, "rax", inst->src1);
        store_temp(e, "rax", inst->dest);
        break;

    case IR_ADD:
        load_temp(e, "rax", inst->src1);
        fprintf(e->out, "    add rax, [rbp - %d]\n", (inst->src2 + 1) * 8);
        store_temp(e, "rax", inst->dest);
        break;

    case IR_SUB:
        load_temp(e, "rax", inst->src1);
        fprintf(e->out, "    sub rax, [rbp - %d]\n", (inst->src2 + 1) * 8);
        store_temp(e, "rax", inst->dest);
        break;

    case IR_MUL:
        load_temp(e, "rax", inst->src1);
        fprintf(e->out, "    imul rax, [rbp - %d]\n", (inst->src2 + 1) * 8);
        store_temp(e, "rax", inst->dest);
        break;

    case IR_DIV:
        load_temp(e, "rax", inst->src1);
        em(e, "    cqo");
        fprintf(e->out, "    idiv qword [rbp - %d]\n", (inst->src2 + 1) * 8);
        store_temp(e, "rax", inst->dest);
        break;

    case IR_MOD:
        load_temp(e, "rax", inst->src1);
        em(e, "    cqo");
        fprintf(e->out, "    idiv qword [rbp - %d]\n", (inst->src2 + 1) * 8);
        store_temp(e, "rdx", inst->dest);
        break;

    case IR_NEG:
        load_temp(e, "rax", inst->src1);
        em(e, "    neg rax");
        store_temp(e, "rax", inst->dest);
        break;

    case IR_CMP_EQ: case IR_CMP_NE: case IR_CMP_LT:
    case IR_CMP_GT: case IR_CMP_LE: case IR_CMP_GE: {
        load_temp(e, "rax", inst->src1);
        fprintf(e->out, "    cmp rax, [rbp - %d]\n", (inst->src2 + 1) * 8);
        const char *setcc;
        switch (inst->op) {
        case IR_CMP_EQ: setcc = "sete";  break;
        case IR_CMP_NE: setcc = "setne"; break;
        case IR_CMP_LT: setcc = "setl";  break;
        case IR_CMP_GT: setcc = "setg";  break;
        case IR_CMP_LE: setcc = "setle"; break;
        case IR_CMP_GE: setcc = "setge"; break;
        default: setcc = "sete"; break;
        }
        em(e, "    %s al", setcc);
        em(e, "    movzx rax, al");
        store_temp(e, "rax", inst->dest);
        break;
    }

    case IR_AND:
        load_temp(e, "rax", inst->src1);
        fprintf(e->out, "    and rax, [rbp - %d]\n", (inst->src2 + 1) * 8);
        store_temp(e, "rax", inst->dest);
        break;

    case IR_OR:
        load_temp(e, "rax", inst->src1);
        fprintf(e->out, "    or rax, [rbp - %d]\n", (inst->src2 + 1) * 8);
        store_temp(e, "rax", inst->dest);
        break;

    case IR_NOT:
        load_temp(e, "rax", inst->src1);
        em(e, "    xor rax, 1");
        store_temp(e, "rax", inst->dest);
        break;

    case IR_BIT_AND:
        load_temp(e, "rax", inst->src1);
        fprintf(e->out, "    and rax, [rbp - %d]\n", (inst->src2 + 1) * 8);
        store_temp(e, "rax", inst->dest);
        break;

    case IR_BIT_OR:
        load_temp(e, "rax", inst->src1);
        fprintf(e->out, "    or rax, [rbp - %d]\n", (inst->src2 + 1) * 8);
        store_temp(e, "rax", inst->dest);
        break;

    case IR_BIT_XOR:
        load_temp(e, "rax", inst->src1);
        fprintf(e->out, "    xor rax, [rbp - %d]\n", (inst->src2 + 1) * 8);
        store_temp(e, "rax", inst->dest);
        break;

    case IR_BIT_NOT:
        load_temp(e, "rax", inst->src1);
        em(e, "    not rax");
        store_temp(e, "rax", inst->dest);
        break;

    case IR_SHL:
        load_temp(e, "rax", inst->src1);
        load_temp(e, "rcx", inst->src2);
        em(e, "    shl rax, cl");
        store_temp(e, "rax", inst->dest);
        break;

    case IR_SHR:
        load_temp(e, "rax", inst->src1);
        load_temp(e, "rcx", inst->src2);
        em(e, "    sar rax, cl");
        store_temp(e, "rax", inst->dest);
        break;

    case IR_ALLOCA: {
        /* Allocate bytes in the alloca region below temps */
        e->alloca_offset += (int)inst->int_val;
        int off = fn->temp_count * 8 + e->alloca_offset;
        em(e, "    lea rax, [rbp - %d]", off);
        store_temp(e, "rax", inst->dest);
        break;
    }

    case IR_LOAD: {
        /* dest = mem[src1 + src2? + int_val] */
        load_temp(e, "rax", inst->src1);
        if (inst->src2 >= 0) {
            load_temp(e, "rcx", inst->src2);
            em(e, "    add rax, rcx");
        }
        if (inst->int_val)
            em(e, "    add rax, %ld", (long)inst->int_val);
        em(e, "    mov rax, [rax]");
        store_temp(e, "rax", inst->dest);
        break;
    }

    case IR_STORE: {
        /* mem[src1 + src2? + int_val] = dest */
        load_temp(e, "rax", inst->src1);   /* base address */
        if (inst->src2 >= 0) {
            load_temp(e, "rcx", inst->src2);
            em(e, "    add rax, rcx");
        }
        if (inst->int_val)
            em(e, "    add rax, %ld", (long)inst->int_val);
        load_temp(e, "rdx", inst->dest);   /* value to store */
        em(e, "    mov [rax], rdx");
        break;
    }

    case IR_PARAM:
        /* dest = param register #src1 */
        store_temp(e, arg_regs[inst->src1], inst->dest);
        break;

    case IR_CALL: {
        /* Move args from temps into argument registers */
        int argc = (int)inst->int_val;
        for (int i = 0; i < argc && i < 6; i++) {
            load_temp(e, arg_regs[i], inst->src1 + i);
        }
        /* call */
        int is_main = strcmp(inst->str_val, "main") == 0;
        if (is_main) {
            em(e, "    call main");
        } else {
            char *safe = sanitize_label(inst->str_val);
            em(e, "    call _fn_%s", safe);
            free(safe);
        }
        if (inst->dest >= 0)
            store_temp(e, "rax", inst->dest);
        break;
    }

    case IR_PRINT_INT:
        load_temp(e, "rsi", inst->src1);
        em(e, "    lea rdi, [rel _fmt_int]");
        em(e, "    xor eax, eax");
        em(e, "    call printf");
        break;

    case IR_PRINT_STR:
        load_temp(e, "rsi", inst->src1);
        em(e, "    lea rdi, [rel _fmt_str]");
        em(e, "    xor eax, eax");
        em(e, "    call printf");
        break;

    case IR_PRINT_BOOL: {
        int lbl_true = new_label(e);
        int lbl_done = new_label(e);
        load_temp(e, "rax", inst->src1);
        em(e, "    cmp rax, 0");
        em(e, "    jne .L%d", lbl_true);
        em(e, "    lea rsi, [rel _bool_false]");
        em(e, "    jmp .L%d", lbl_done);
        em(e, ".L%d:", lbl_true);
        em(e, "    lea rsi, [rel _bool_true]");
        em(e, ".L%d:", lbl_done);
        em(e, "    lea rdi, [rel _fmt_str]");
        em(e, "    xor eax, eax");
        em(e, "    call printf");
        break;
    }

    case IR_BRANCH:
        load_temp(e, "rax", inst->src1);
        em(e, "    cmp rax, 0");
        em(e, "    je .%s_block_%ld", fn->name, (long)inst->int_val);
        em(e, "    jmp .%s_block_%d", fn->name, inst->label);
        break;

    case IR_JUMP:
        em(e, "    jmp .%s_block_%d", fn->name, inst->label);
        break;

    case IR_RET:
        if (inst->src1 >= 0)
            load_temp(e, "rax", inst->src1);
        else
            em(e, "    xor eax, eax");
        em(e, "    leave");
        em(e, "    ret");
        break;

    case IR_CONST_FLOAT:
        em(e, "    mov rax, %ld", (long)inst->int_val);
        store_temp(e, "rax", inst->dest);
        break;

    case IR_FADD:
        fprintf(e->out, "    movsd xmm0, [rbp - %d]\n", (inst->src1 + 1) * 8);
        fprintf(e->out, "    addsd xmm0, [rbp - %d]\n", (inst->src2 + 1) * 8);
        fprintf(e->out, "    movsd [rbp - %d], xmm0\n", (inst->dest + 1) * 8);
        break;

    case IR_FSUB:
        fprintf(e->out, "    movsd xmm0, [rbp - %d]\n", (inst->src1 + 1) * 8);
        fprintf(e->out, "    subsd xmm0, [rbp - %d]\n", (inst->src2 + 1) * 8);
        fprintf(e->out, "    movsd [rbp - %d], xmm0\n", (inst->dest + 1) * 8);
        break;

    case IR_FMUL:
        fprintf(e->out, "    movsd xmm0, [rbp - %d]\n", (inst->src1 + 1) * 8);
        fprintf(e->out, "    mulsd xmm0, [rbp - %d]\n", (inst->src2 + 1) * 8);
        fprintf(e->out, "    movsd [rbp - %d], xmm0\n", (inst->dest + 1) * 8);
        break;

    case IR_FDIV:
        fprintf(e->out, "    movsd xmm0, [rbp - %d]\n", (inst->src1 + 1) * 8);
        fprintf(e->out, "    divsd xmm0, [rbp - %d]\n", (inst->src2 + 1) * 8);
        fprintf(e->out, "    movsd [rbp - %d], xmm0\n", (inst->dest + 1) * 8);
        break;

    case IR_FNEG:
        load_temp(e, "rax", inst->src1);
        em(e, "    btc rax, 63");
        store_temp(e, "rax", inst->dest);
        break;

    case IR_FCMP_EQ: case IR_FCMP_NE: case IR_FCMP_LT:
    case IR_FCMP_GT: case IR_FCMP_LE: case IR_FCMP_GE: {
        fprintf(e->out, "    movsd xmm0, [rbp - %d]\n", (inst->src1 + 1) * 8);
        fprintf(e->out, "    ucomisd xmm0, [rbp - %d]\n", (inst->src2 + 1) * 8);
        const char *setcc;
        switch (inst->op) {
        case IR_FCMP_EQ: setcc = "sete";  break;
        case IR_FCMP_NE: setcc = "setne"; break;
        case IR_FCMP_LT: setcc = "setb";  break;
        case IR_FCMP_GT: setcc = "seta";  break;
        case IR_FCMP_LE: setcc = "setbe"; break;
        case IR_FCMP_GE: setcc = "setae"; break;
        default: setcc = "sete"; break;
        }
        em(e, "    %s al", setcc);
        em(e, "    movzx rax, al");
        store_temp(e, "rax", inst->dest);
        break;
    }

    case IR_PRINT_FLOAT:
        /* Load bitcast int64 into xmm0 for printf %f */
        load_temp(e, "rax", inst->src1);
        fprintf(e->out, "    mov [rbp - %d], rax\n", (inst->src1 + 1) * 8);
        fprintf(e->out, "    movsd xmm0, [rbp - %d]\n", (inst->src1 + 1) * 8);
        em(e, "    lea rdi, [rel _fmt_float]");
        em(e, "    mov eax, 1");
        em(e, "    call printf");
        break;

    case IR_STRLEN: {
        int lbl = new_label(e);
        load_temp(e, "rdi", inst->src1);
        em(e, "    xor rax, rax");
        em(e, ".Lsl_%d:", lbl);
        em(e, "    cmp byte [rdi], 0");
        em(e, "    je .Lsld_%d", lbl);
        em(e, "    inc rdi");
        em(e, "    inc rax");
        em(e, "    jmp .Lsl_%d", lbl);
        em(e, ".Lsld_%d:", lbl);
        store_temp(e, "rax", inst->dest);
        break;
    }

    case IR_STR_INDEX: {
        /* str[idx] -> 1-char string in alloca buffer */
        load_temp(e, "rax", inst->src1);   /* str ptr */
        load_temp(e, "rcx", inst->src2);   /* idx */
        em(e, "    add rax, rcx");
        em(e, "    movzx edx, byte [rax]");
        load_temp(e, "r11", inst->dest);   /* buf ptr from alloca */
        em(e, "    mov byte [r11], dl");
        em(e, "    mov byte [r11 + 1], 0");
        break;
    }

    case IR_STR_CONCAT: {
        int lbl1 = new_label(e);
        int lbl2 = new_label(e);
        em(e, "    push rbx");
        em(e, "    push r12");
        em(e, "    push r13");
        em(e, "    push r14");
        em(e, "    sub rsp, 8");
        load_temp(e, "r12", inst->src1);   /* r12 = s1 */
        load_temp(e, "r13", inst->src2);   /* r13 = s2 */
        /* inline strlen(s1) -> rbx */
        em(e, "    mov rdi, r12");
        em(e, "    xor rax, rax");
        em(e, ".Lsl1_%d:", lbl1);
        em(e, "    cmp byte [rdi], 0");
        em(e, "    je .Lsl1d_%d", lbl1);
        em(e, "    inc rdi");
        em(e, "    inc rax");
        em(e, "    jmp .Lsl1_%d", lbl1);
        em(e, ".Lsl1d_%d:", lbl1);
        em(e, "    mov rbx, rax");
        /* inline strlen(s2) -> r14 */
        em(e, "    mov rdi, r13");
        em(e, "    xor rax, rax");
        em(e, ".Lsl2_%d:", lbl2);
        em(e, "    cmp byte [rdi], 0");
        em(e, "    je .Lsl2d_%d", lbl2);
        em(e, "    inc rdi");
        em(e, "    inc rax");
        em(e, "    jmp .Lsl2_%d", lbl2);
        em(e, ".Lsl2d_%d:", lbl2);
        em(e, "    mov r14, rax");
        /* malloc(len1 + len2 + 1) */
        em(e, "    mov rdi, rbx");
        em(e, "    add rdi, r14");
        em(e, "    inc rdi");
        em(e, "    call malloc");
        /* copy s1 via rep movsb */
        em(e, "    mov rdi, rax");
        em(e, "    mov rsi, r12");
        em(e, "    mov rcx, rbx");
        em(e, "    mov r12, rax");
        em(e, "    rep movsb");
        /* copy s2 + null */
        em(e, "    mov rsi, r13");
        em(e, "    mov rcx, r14");
        em(e, "    inc rcx");
        em(e, "    rep movsb");
        em(e, "    mov rax, r12");
        em(e, "    add rsp, 8");
        em(e, "    pop r14");
        em(e, "    pop r13");
        em(e, "    pop r12");
        em(e, "    pop rbx");
        store_temp(e, "rax", inst->dest);
        break;
    }

    case IR_EXIT:
        load_temp(e, "rdi", inst->src1);
        em(e, "    mov rax, 60");
        em(e, "    syscall");
        break;

    case IR_SQRT:
        fprintf(e->out, "    sqrtsd xmm0, [rbp - %d]\n", (inst->src1 + 1) * 8);
        fprintf(e->out, "    movsd [rbp - %d], xmm0\n", (inst->dest + 1) * 8);
        break;

    case IR_SIN:
        fprintf(e->out, "    fld qword [rbp - %d]\n", (inst->src1 + 1) * 8);
        em(e, "    fsin");
        fprintf(e->out, "    fstp qword [rbp - %d]\n", (inst->dest + 1) * 8);
        break;

    case IR_COS:
        fprintf(e->out, "    fld qword [rbp - %d]\n", (inst->src1 + 1) * 8);
        em(e, "    fcos");
        fprintf(e->out, "    fstp qword [rbp - %d]\n", (inst->dest + 1) * 8);
        break;

    case IR_FLOOR:
        fprintf(e->out, "    roundsd xmm0, [rbp - %d], 0x09\n", (inst->src1 + 1) * 8);
        fprintf(e->out, "    movsd [rbp - %d], xmm0\n", (inst->dest + 1) * 8);
        break;

    case IR_CEIL:
        fprintf(e->out, "    roundsd xmm0, [rbp - %d], 0x0A\n", (inst->src1 + 1) * 8);
        fprintf(e->out, "    movsd [rbp - %d], xmm0\n", (inst->dest + 1) * 8);
        break;
    }
}

/* ------------------------------------------------------------------ */
/*  Function emission                                                  */
/* ------------------------------------------------------------------ */

static void emit_func(EmitCtx *e, IRFunc *fn) {
    /* label */
    int is_main = strcmp(fn->name, "main") == 0;
    if (is_main) {
        em(e, "main:");
    } else {
        char *safe = sanitize_label(fn->name);
        em(e, "_fn_%s:", safe);
        free(safe);
    }

    /* prologue */
    em(e, "    push rbp");
    em(e, "    mov rbp, rsp");

    /* compute alloca_size by scanning IR_ALLOCA instructions */
    int total_alloca = 0;
    for (int bi = 0; bi < fn->block_count; bi++)
        for (int ii = 0; ii < fn->blocks[bi].count; ii++)
            if (fn->blocks[bi].instrs[ii].op == IR_ALLOCA)
                total_alloca += (int)fn->blocks[bi].instrs[ii].int_val;
    fn->alloca_size = total_alloca;

    int frame_size = fn->temp_count * 8 + total_alloca;
    if (frame_size % 16 != 0) frame_size += 8;
    if (frame_size > 0)
        em(e, "    sub rsp, %d", frame_size);

    /* reset alloca tracking for this function */
    e->alloca_offset = 0;

    /* emit each block */
    for (int bi = 0; bi < fn->block_count; bi++) {
        IRBlock *blk = &fn->blocks[bi];
        em(e, ".%s_block_%d:", fn->name, bi);
        for (int ii = 0; ii < blk->count; ii++)
            emit_inst(e, &blk->instrs[ii], fn);
    }
    em(e, "");
}

/* ------------------------------------------------------------------ */
/*  String pool emission                                               */
/* ------------------------------------------------------------------ */

static void emit_string_data(EmitCtx *e, const char *label, const char *s) {
    fprintf(e->out, "    %s db ", label);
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
        if (!first) fprintf(e->out, ", ");
        fprintf(e->out, "%u", c);
        first = 0;
    }
    if (!first) fprintf(e->out, ", ");
    fprintf(e->out, "0\n");
}

/* ------------------------------------------------------------------ */
/*  Top-level emission                                                 */
/* ------------------------------------------------------------------ */

void emit_nasm(IRProg *prog, const char *output_path) {
    EmitCtx e = {0};
    e.out = fopen(output_path, "w");
    if (!e.out) die("cannot open output file: %s", output_path);

    /* .data section */
    em(&e, "section .data");
    em(&e, "    _fmt_int  db \"%%ld\", 10, 0");
    em(&e, "    _fmt_str  db \"%%s\", 10, 0");
    em(&e, "    _fmt_float db \"%%f\", 10, 0");
    em(&e, "    _bool_true  db \"true\", 0");
    em(&e, "    _bool_false db \"false\", 0");
    for (int i = 0; i < prog->string_count; i++) {
        char label[64];
        snprintf(label, sizeof(label), "_str%d", i);
        emit_string_data(&e, label, prog->strings[i]);
    }
    em(&e, "");

    /* .text section */
    em(&e, "section .text");
    em(&e, "    global main");
    em(&e, "    extern printf");
    em(&e, "    extern malloc");
    em(&e, "");

    /* emit functions */
    for (int i = 0; i < prog->func_count; i++)
        emit_func(&e, &prog->funcs[i]);

    fclose(e.out);
}
