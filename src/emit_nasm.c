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

    case IR_EXIT:
        load_temp(e, "rdi", inst->src1);
        em(e, "    mov rax, 60");
        em(e, "    syscall");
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
    em(&e, "");

    /* emit functions */
    for (int i = 0; i < prog->func_count; i++)
        emit_func(&e, &prog->funcs[i]);

    fclose(e.out);
}
