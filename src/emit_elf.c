#include "emit_elf.h"
#include "x86enc.h"
#include "elf64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/*  Emit context                                                       */
/* ------------------------------------------------------------------ */

/* Patch types */
enum {
    PATCH_FUNC_CALL,    /* call to a Hatoba function by name */
    PATCH_BLOCK_JMP,    /* jmp/je/jne to a block within current function */
    PATCH_RUNTIME,      /* call to a runtime routine by offset */
    PATCH_DATA_ADDR,    /* imm64 absolute address into .data segment */
    PATCH_STRING_ADDR   /* imm64 address of a string pool entry */
};

typedef struct {
    int code_pos;       /* position of the rel32/imm64 in the code buffer */
    int type;
    int func_idx;       /* for BLOCK_JMP: which function */
    int block_idx;      /* for BLOCK_JMP: target block; STRING: pool idx; DATA: offset */
    int runtime_offset; /* for RUNTIME: offset into .text of the routine */
    char *func_name;    /* for FUNC_CALL: function name (not owned) */
} Patch;

typedef struct {
    CodeBuf  code;

    /* .data segment */
    uint8_t *data;
    int      data_len;
    int      data_cap;

    /* Function offsets: func_offsets[i] = code offset of IRFunc[i] */
    int     *func_offsets;

    /* Block offsets: per-function, block_offsets[func][block] = code offset */
    int    **block_offsets;

    /* Forward reference patches */
    Patch   *patches;
    int      patch_count;
    int      patch_cap;

    /* Runtime routine offsets (in .text) */
    int      rt_print_int;
    int      rt_print_str;
    int      rt_print_bool;
    int      rt_print_float;
    int      rt_strlen;
    int      rt_alloc;
    int      rt_str_concat;
    int      rt_start;

    /* Per-function state */
    int      alloca_offset;
    int      cur_func;

    /* Data segment: known offsets for runtime strings */
    int      data_newline;       /* "\n" */
    int      data_true;          /* "true\n" */
    int      data_false;         /* "false\n" */
    int      data_dot;           /* "." */
    int      data_minus;         /* "-" */
} ElfEmitCtx;

/* ------------------------------------------------------------------ */
/*  Data segment helpers                                               */
/* ------------------------------------------------------------------ */

static int data_add(ElfEmitCtx *e, const void *bytes, int len) {
    int offset = e->data_len;
    while (e->data_len + len > e->data_cap) {
        e->data_cap = e->data_cap ? e->data_cap * 2 : 256;
        e->data = realloc(e->data, e->data_cap);
    }
    memcpy(e->data + e->data_len, bytes, len);
    e->data_len += len;
    return offset;
}

/* Add a null-terminated string to .data, processing escape sequences.
   Returns offset in .data segment. */
static int data_add_string(ElfEmitCtx *e, const char *s) {
    int offset = e->data_len;
    for (int j = 0; s[j]; j++) {
        unsigned char ch;
        if (s[j] == '\\' && s[j+1]) {
            j++;
            switch (s[j]) {
                case 'n':  ch = '\n'; break;
                case 't':  ch = '\t'; break;
                case '\\': ch = '\\'; break;
                case '"':  ch = '"';  break;
                default:   ch = s[j]; break;
            }
        } else {
            ch = (unsigned char)s[j];
        }
        data_add(e, &ch, 1);
    }
    uint8_t zero = 0;
    data_add(e, &zero, 1);
    return offset;
}

/* ------------------------------------------------------------------ */
/*  Patch helpers                                                      */
/* ------------------------------------------------------------------ */

static void add_patch(ElfEmitCtx *e, Patch p) {
    if (e->patch_count >= e->patch_cap) {
        e->patch_cap = e->patch_cap ? e->patch_cap * 2 : 64;
        e->patches = realloc(e->patches, e->patch_cap * sizeof(Patch));
    }
    e->patches[e->patch_count++] = p;
}

/* ------------------------------------------------------------------ */
/*  Temp slot: [rbp - (temp+1)*8]                                      */
/* ------------------------------------------------------------------ */

static int32_t temp_disp(int t) {
    return -((t + 1) * 8);
}

/* Load temp t into register reg */
static void load_temp(ElfEmitCtx *e, int reg, int t) {
    x86_mov_reg_mem(&e->code, reg, X86_RBP, temp_disp(t));
}

/* Store register reg into temp t */
static void store_temp(ElfEmitCtx *e, int reg, int t) {
    x86_mov_mem_reg(&e->code, X86_RBP, temp_disp(t), reg);
}

/* ------------------------------------------------------------------ */
/*  Runtime routines                                                   */
/* ------------------------------------------------------------------ */

/*
 * _htb_print_int(rdi = value):
 *   Converts int64 to decimal string on the stack and writes to stdout
 *   via sys_write.  Handles negative numbers.  Appends newline.
 */
static void emit_runtime_print_int(ElfEmitCtx *e) {
    e->rt_print_int = e->code.len;
    CodeBuf *c = &e->code;

    /* prologue */
    x86_push(c, X86_RBP);
    x86_mov_reg_reg(c, X86_RBP, X86_RSP);
    x86_sub_reg_imm(c, X86_RSP, 48);  /* local buffer space */

    /* save value in r11 */
    x86_mov_reg_reg(c, X86_R11, X86_RDI);

    /* r10 = 0 (negative flag) */
    x86_xor_reg_reg(c, X86_R10, X86_R10);

    /* if (value >= 0) skip negation */
    x86_cmp_reg_imm(c, X86_R11, 0);
    int jge_patch = c->len + 2; /* skip 0F 8D opcode bytes */
    x86_jge_rel32(c, 0);       /* placeholder */

    /* r10 = 1 (is negative) */
    x86_mov_reg_imm64(c, X86_R10, 1);
    /* r11 = -r11 (make positive) */
    x86_neg_reg(c, X86_R11);

    /* skip_neg: patch jge */
    {
        int target = c->len;
        int32_t rel = target - (jge_patch + 4);
        memcpy(c->code + jge_patch, &rel, 4);
    }

    /* rsi = rbp - 8 (end of buffer, we build digits backwards) */
    x86_lea_reg_mem(c, X86_RSI, X86_RBP, -8);

    /* mov byte [rsi], '\n'   (C6 /0 [rsi] imm8) */
    codebuf_emit(c, 0xC6); codebuf_emit(c, 0x06); codebuf_emit(c, '\n');

    /* rcx = 1 (char count, starting with the newline) */
    x86_mov_reg_imm64(c, X86_RCX, 1);

    /* rax = r11 (absolute value) */
    x86_mov_reg_reg(c, X86_RAX, X86_R11);

    /* if (rax != 0) goto digit_loop */
    x86_cmp_reg_imm(c, X86_RAX, 0);
    int jne_patch = c->len + 2;
    x86_jne_rel32(c, 0);

    /* --- zero case: write '0' --- */
    x86_dec_reg(c, X86_RSI);
    codebuf_emit(c, 0xC6); codebuf_emit(c, 0x06); codebuf_emit(c, '0');
    x86_inc_reg(c, X86_RCX);
    int jmp_sign_patch = c->len + 1; /* skip E9 opcode */
    x86_jmp_rel32(c, 0);

    /* --- digit_loop: patch jne --- */
    {
        int target = c->len;
        int32_t rel = target - (jne_patch + 4);
        memcpy(c->code + jne_patch, &rel, 4);
    }

    /* r8 = 10 (divisor) */
    x86_mov_reg_imm64(c, X86_R8, 10);

    /* loop_top: */
    int loop_top = c->len;

    /* xor rdx, rdx (clear upper half for unsigned div) */
    x86_xor_reg_reg(c, X86_RDX, X86_RDX);

    /* div r8  (unsigned: rax / r8 -> rax=quotient, rdx=remainder) */
    x86_div_reg(c, X86_R8);

    /* add rdx, '0' (convert remainder to ASCII) */
    x86_add_reg_imm(c, X86_RDX, '0');

    /* dec rsi; mov [rsi], dl; inc rcx */
    x86_dec_reg(c, X86_RSI);
    codebuf_emit(c, 0x88); codebuf_emit(c, 0x16); /* mov [rsi], dl */
    x86_inc_reg(c, X86_RCX);

    /* test rax, rax; jnz loop_top */
    x86_test_reg_reg(c, X86_RAX, X86_RAX);
    {
        int32_t rel = loop_top - (c->len + 6); /* jne rel32 is 6 bytes */
        x86_jne_rel32(c, rel);
    }

    /* --- write_sign: patch jmp from zero case --- */
    {
        int target = c->len;
        int32_t rel = target - (jmp_sign_patch + 4);
        memcpy(c->code + jmp_sign_patch, &rel, 4);
    }

    /* if (r10 == 0) skip sign */
    x86_cmp_reg_imm(c, X86_R10, 0);
    int je_skip_patch = c->len + 2;
    x86_je_rel32(c, 0);

    /* write '-' */
    x86_dec_reg(c, X86_RSI);
    codebuf_emit(c, 0xC6); codebuf_emit(c, 0x06); codebuf_emit(c, '-');
    x86_inc_reg(c, X86_RCX);

    /* skip_sign: patch je */
    {
        int target = c->len;
        int32_t rel = target - (je_skip_patch + 4);
        memcpy(c->code + je_skip_patch, &rel, 4);
    }

    /* sys_write(1, rsi, rcx) */
    x86_mov_reg_imm64(c, X86_RDI, 1);   /* fd = stdout */
    x86_mov_reg_reg(c, X86_RDX, X86_RCX); /* len */
    /* rsi already points to buffer */
    x86_mov_reg_imm64(c, X86_RAX, 1);   /* syscall number */
    x86_syscall(c);

    /* epilogue */
    x86_leave(c);
    x86_ret(c);
}

/*
 * _htb_print_str(rdi = pointer to null-terminated string):
 *   Finds string length via strlen loop, calls sys_write, then writes newline.
 */
static void emit_runtime_print_str(ElfEmitCtx *e) {
    e->rt_print_str = e->code.len;
    CodeBuf *c = &e->code;

    x86_push(c, X86_RBP);
    x86_mov_reg_reg(c, X86_RBP, X86_RSP);
    x86_push(c, X86_RBX);  /* callee-saved: string pointer */

    /* rbx = rdi (save original string pointer) */
    x86_mov_reg_reg(c, X86_RBX, X86_RDI);

    /* strlen: rcx = 0 (counter), rax = scan pointer */
    x86_xor_reg_reg(c, X86_RCX, X86_RCX);
    x86_mov_reg_reg(c, X86_RAX, X86_RDI);

    /* loop: cmp byte [rax], 0  (80 /7 [rax] 00) */
    int sl_loop = c->len;
    codebuf_emit(c, 0x80); codebuf_emit(c, 0x38); codebuf_emit(c, 0x00);

    /* je done (short jump, rel8) */
    int je_done = c->len;
    codebuf_emit(c, 0x74); codebuf_emit(c, 0x00); /* placeholder */

    /* inc rax; inc rcx */
    x86_inc_reg(c, X86_RAX);
    x86_inc_reg(c, X86_RCX);

    /* jmp loop (short jump, rel8) */
    codebuf_emit(c, 0xEB);
    codebuf_emit(c, (uint8_t)(int8_t)(sl_loop - (c->len + 1)));

    /* done: patch je */
    c->code[je_done + 1] = (uint8_t)(c->len - (je_done + 2));

    /* sys_write(1, rbx, rcx) */
    x86_mov_reg_imm64(c, X86_RAX, 1);
    x86_mov_reg_imm64(c, X86_RDI, 1);
    x86_mov_reg_reg(c, X86_RSI, X86_RBX);
    x86_mov_reg_reg(c, X86_RDX, X86_RCX);
    x86_syscall(c);

    /* write newline: sys_write(1, newline_addr, 1) */
    x86_mov_reg_imm64(c, X86_RAX, 1);
    x86_mov_reg_imm64(c, X86_RDI, 1);
    x86_mov_reg_imm64(c, X86_RSI, 0); /* placeholder: newline data address */
    int nl_patch = c->len - 8;
    x86_mov_reg_imm64(c, X86_RDX, 1);
    x86_syscall(c);

    /* Patch newline address */
    Patch np = {0};
    np.code_pos = nl_patch;
    np.type = PATCH_DATA_ADDR;
    np.block_idx = e->data_newline;
    add_patch(e, np);

    x86_pop(c, X86_RBX);
    x86_leave(c);
    x86_ret(c);
}

/*
 * _htb_print_bool(rdi = 0 or 1):
 *   Writes "true\n" or "false\n" to stdout via sys_write.
 */
static void emit_runtime_print_bool(ElfEmitCtx *e) {
    e->rt_print_bool = e->code.len;
    CodeBuf *c = &e->code;

    x86_push(c, X86_RBP);
    x86_mov_reg_reg(c, X86_RBP, X86_RSP);

    /* test rdi, rdi */
    x86_test_reg_reg(c, X86_RDI, X86_RDI);

    /* je false_case */
    int je_false = c->len + 2; /* skip 0F 84 */
    x86_je_rel32(c, 0);

    /* true: sys_write(1, "true\n", 5) */
    x86_mov_reg_imm64(c, X86_RAX, 1);
    x86_mov_reg_imm64(c, X86_RDI, 1);
    x86_mov_reg_imm64(c, X86_RSI, 0); /* placeholder */
    int true_patch = c->len - 8;
    x86_mov_reg_imm64(c, X86_RDX, 5);
    x86_syscall(c);

    int jmp_done_patch = c->len + 1; /* skip E9 */
    x86_jmp_rel32(c, 0);

    /* false: patch je */
    {
        int target = c->len;
        int32_t rel = target - (je_false + 4);
        memcpy(c->code + je_false, &rel, 4);
    }

    x86_mov_reg_imm64(c, X86_RAX, 1);
    x86_mov_reg_imm64(c, X86_RDI, 1);
    x86_mov_reg_imm64(c, X86_RSI, 0); /* placeholder */
    int false_patch = c->len - 8;
    x86_mov_reg_imm64(c, X86_RDX, 6);
    x86_syscall(c);

    /* done: patch jmp */
    {
        int target = c->len;
        int32_t rel = target - (jmp_done_patch + 4);
        memcpy(c->code + jmp_done_patch, &rel, 4);
    }

    x86_leave(c);
    x86_ret(c);

    /* Patch addresses for "true\n" and "false\n" */
    Patch tp = {0};
    tp.code_pos = true_patch;
    tp.type = PATCH_DATA_ADDR;
    tp.block_idx = e->data_true;
    add_patch(e, tp);

    Patch fp = {0};
    fp.code_pos = false_patch;
    fp.type = PATCH_DATA_ADDR;
    fp.block_idx = e->data_false;
    add_patch(e, fp);
}

/*
 * _htb_print_float(rdi = bitcast double as int64):
 *   Prints a floating-point number with 6 decimal places followed by newline.
 */
static void emit_runtime_print_float(ElfEmitCtx *e) {
    e->rt_print_float = e->code.len;
    CodeBuf *c = &e->code;

    x86_push(c, X86_RBP);
    x86_mov_reg_reg(c, X86_RBP, X86_RSP);
    x86_sub_reg_imm(c, X86_RSP, 64);
    x86_push(c, X86_RBX);
    x86_push(c, X86_R12);

    /* Move bitcast int64 to XMM0 via stack */
    x86_mov_mem_reg(c, X86_RBP, -8, X86_RDI);
    x86_movsd_xmm_mem(c, X86_XMM0, X86_RBP, -8);

    /* Check sign: test bit 63 of rdi */
    x86_test_reg_reg(c, X86_RDI, X86_RDI);
    int jns_patch = c->len;
    (void)jns_patch;
    codebuf_emit(c, 0x0F); codebuf_emit(c, 0x89); /* jns rel32 */
    int jns_rel_pos = c->len;
    codebuf_emit(c, 0); codebuf_emit(c, 0); codebuf_emit(c, 0); codebuf_emit(c, 0);

    /* Negative: print '-', negate the double */
    x86_mov_reg_imm64(c, X86_RAX, 1);
    x86_mov_reg_imm64(c, X86_RDI, 1);
    x86_mov_reg_imm64(c, X86_RSI, 0); /* placeholder for minus addr */
    int minus_patch = c->len - 8;
    x86_mov_reg_imm64(c, X86_RDX, 1);
    x86_syscall(c);

    /* Negate: flip sign bit */
    x86_mov_reg_mem(c, X86_RAX, X86_RBP, -8);
    x86_btc_reg_imm(c, X86_RAX, 63);
    x86_mov_mem_reg(c, X86_RBP, -8, X86_RAX);
    x86_movsd_xmm_mem(c, X86_XMM0, X86_RBP, -8);

    /* Patch jns */
    {
        int target = c->len;
        int32_t rel = target - (jns_rel_pos + 4);
        memcpy(c->code + jns_rel_pos, &rel, 4);
    }

    /* Integer part: cvttsd2si rbx, xmm0 */
    x86_cvttsd2si(c, X86_RBX, X86_XMM0);

    /* Fractional part: xmm0 - (double)rbx, then *1000000 */
    x86_cvtsi2sd(c, X86_XMM1, X86_RBX);
    x86_movsd_mem_xmm(c, X86_RBP, -16, X86_XMM1);
    x86_subsd(c, X86_XMM0, X86_RBP, -16);

    /* Multiply by 1000000.0 */
    x86_mov_reg_imm64(c, X86_RAX, 0x412E848000000000LL); /* 1000000.0 */
    x86_mov_mem_reg(c, X86_RBP, -16, X86_RAX);
    x86_mulsd(c, X86_XMM0, X86_RBP, -16);

    /* r12 = fractional digits */
    x86_cvttsd2si(c, X86_R12, X86_XMM0);

    /* Abs(fractional) */
    x86_cmp_reg_imm(c, X86_R12, 0);
    int jge2_patch = c->len + 2;
    x86_jge_rel32(c, 0);
    x86_neg_reg(c, X86_R12);
    {
        int target = c->len;
        int32_t rel = target - (jge2_patch + 4);
        memcpy(c->code + jge2_patch, &rel, 4);
    }

    /* --- Format integer part --- */
    x86_lea_reg_mem(c, X86_RSI, X86_RBP, -24);
    x86_xor_reg_reg(c, X86_RCX, X86_RCX);
    x86_mov_reg_reg(c, X86_RAX, X86_RBX);

    x86_cmp_reg_imm(c, X86_RAX, 0);
    int jne_int_patch = c->len + 2;
    x86_jne_rel32(c, 0);

    /* zero */
    x86_dec_reg(c, X86_RSI);
    codebuf_emit(c, 0xC6); codebuf_emit(c, 0x06); codebuf_emit(c, '0');
    x86_inc_reg(c, X86_RCX);
    int jmp_int_done_patch = c->len + 1;
    x86_jmp_rel32(c, 0);

    /* digit loop */
    {
        int target = c->len;
        int32_t rel = target - (jne_int_patch + 4);
        memcpy(c->code + jne_int_patch, &rel, 4);
    }

    x86_mov_reg_imm64(c, X86_R8, 10);
    int int_loop = c->len;
    x86_xor_reg_reg(c, X86_RDX, X86_RDX);
    x86_div_reg(c, X86_R8);
    x86_add_reg_imm(c, X86_RDX, '0');
    x86_dec_reg(c, X86_RSI);
    codebuf_emit(c, 0x88); codebuf_emit(c, 0x16); /* mov [rsi], dl */
    x86_inc_reg(c, X86_RCX);
    x86_test_reg_reg(c, X86_RAX, X86_RAX);
    {
        int32_t rel = int_loop - (c->len + 6);
        x86_jne_rel32(c, rel);
    }

    {
        int target = c->len;
        int32_t rel = target - (jmp_int_done_patch + 4);
        memcpy(c->code + jmp_int_done_patch, &rel, 4);
    }

    /* Write integer part */
    x86_mov_reg_reg(c, X86_RDX, X86_RCX);
    x86_mov_reg_imm64(c, X86_RAX, 1);
    x86_mov_reg_imm64(c, X86_RDI, 1);
    x86_syscall(c);

    /* Write '.' */
    x86_mov_reg_imm64(c, X86_RAX, 1);
    x86_mov_reg_imm64(c, X86_RDI, 1);
    x86_mov_reg_imm64(c, X86_RSI, 0); /* placeholder for dot addr */
    int dot_patch = c->len - 8;
    x86_mov_reg_imm64(c, X86_RDX, 1);
    x86_syscall(c);

    /* --- Format fractional part (6 digits, zero-padded) --- */
    x86_lea_reg_mem(c, X86_RSI, X86_RBP, -24);
    x86_mov_reg_reg(c, X86_RAX, X86_R12);
    x86_mov_reg_imm64(c, X86_R8, 10);
    for (int digit = 0; digit < 6; digit++) {
        x86_xor_reg_reg(c, X86_RDX, X86_RDX);
        x86_div_reg(c, X86_R8);
        x86_add_reg_imm(c, X86_RDX, '0');
        x86_dec_reg(c, X86_RSI);
        codebuf_emit(c, 0x88); codebuf_emit(c, 0x16);
    }

    /* Write fractional part */
    x86_mov_reg_imm64(c, X86_RAX, 1);
    x86_mov_reg_imm64(c, X86_RDI, 1);
    x86_mov_reg_imm64(c, X86_RDX, 6);
    x86_syscall(c);

    /* Write newline */
    x86_mov_reg_imm64(c, X86_RAX, 1);
    x86_mov_reg_imm64(c, X86_RDI, 1);
    x86_mov_reg_imm64(c, X86_RSI, 0); /* placeholder for newline addr */
    int nl_patch = c->len - 8;
    x86_mov_reg_imm64(c, X86_RDX, 1);
    x86_syscall(c);

    /* Patch data addresses */
    Patch mp = {0};
    mp.code_pos = minus_patch;
    mp.type = PATCH_DATA_ADDR;
    mp.block_idx = e->data_minus;
    add_patch(e, mp);

    Patch dp = {0};
    dp.code_pos = dot_patch;
    dp.type = PATCH_DATA_ADDR;
    dp.block_idx = e->data_dot;
    add_patch(e, dp);

    Patch npatch = {0};
    npatch.code_pos = nl_patch;
    npatch.type = PATCH_DATA_ADDR;
    npatch.block_idx = e->data_newline;
    add_patch(e, npatch);

    x86_pop(c, X86_R12);
    x86_pop(c, X86_RBX);
    x86_leave(c);
    x86_ret(c);
}

/*
 * _htb_strlen(rdi = str_ptr) -> rax = length:
 *   Counts bytes until null terminator.  Leaf function, no frame.
 */
static void emit_runtime_strlen(ElfEmitCtx *e) {
    e->rt_strlen = e->code.len;
    CodeBuf *c = &e->code;

    /* xor rax, rax */
    x86_xor_reg_reg(c, X86_RAX, X86_RAX);

    /* loop: cmp byte [rdi], 0 */
    int loop_top = c->len;
    codebuf_emit(c, 0x80); codebuf_emit(c, 0x3F); codebuf_emit(c, 0x00);

    /* je done (short) */
    int je_done = c->len;
    codebuf_emit(c, 0x74); codebuf_emit(c, 0x00);

    x86_inc_reg(c, X86_RDI);
    x86_inc_reg(c, X86_RAX);

    /* jmp loop (short) */
    codebuf_emit(c, 0xEB);
    codebuf_emit(c, (uint8_t)(int8_t)(loop_top - (c->len + 1)));

    /* done: patch je */
    c->code[je_done + 1] = (uint8_t)(c->len - (je_done + 2));

    x86_ret(c);
}

/*
 * _htb_alloc(rdi = size) -> rax = ptr:
 *   Bump allocator using brk syscall.
 */
static void emit_runtime_alloc(ElfEmitCtx *e) {
    e->rt_alloc = e->code.len;
    CodeBuf *c = &e->code;

    x86_push(c, X86_RBX);
    x86_push(c, X86_R12);

    /* save size */
    x86_mov_reg_reg(c, X86_RBX, X86_RDI);

    /* brk(0) */
    x86_xor_reg_reg(c, X86_RDI, X86_RDI);
    x86_mov_reg_imm64(c, X86_RAX, 12);
    x86_syscall(c);
    x86_mov_reg_reg(c, X86_R12, X86_RAX); /* save current break */

    /* brk(current + size) */
    x86_mov_reg_reg(c, X86_RDI, X86_RAX);
    x86_add_reg_reg(c, X86_RDI, X86_RBX);
    x86_mov_reg_imm64(c, X86_RAX, 12);
    x86_syscall(c);

    /* return old break */
    x86_mov_reg_reg(c, X86_RAX, X86_R12);

    x86_pop(c, X86_R12);
    x86_pop(c, X86_RBX);
    x86_ret(c);
}

/*
 * _htb_str_concat(rdi = s1, rsi = s2) -> rax = new_str:
 *   Concatenates two null-terminated strings into a freshly allocated buffer.
 */
static void emit_runtime_str_concat(ElfEmitCtx *e) {
    e->rt_str_concat = e->code.len;
    CodeBuf *c = &e->code;

    x86_push(c, X86_RBX);
    x86_push(c, X86_R12);
    x86_push(c, X86_R13);
    x86_push(c, X86_R14);
    x86_sub_reg_imm(c, X86_RSP, 8); /* align stack to 16 */

    /* save s1, s2 */
    x86_mov_reg_reg(c, X86_R12, X86_RDI); /* r12 = s1 */
    x86_mov_reg_reg(c, X86_R13, X86_RSI); /* r13 = s2 */

    /* strlen(s1): rdi already = s1 */
    {
        int32_t rel = e->rt_strlen - (c->len + 5);
        x86_call_rel32(c, rel);
    }
    x86_mov_reg_reg(c, X86_RBX, X86_RAX); /* rbx = len(s1) */

    /* strlen(s2) */
    x86_mov_reg_reg(c, X86_RDI, X86_R13);
    {
        int32_t rel = e->rt_strlen - (c->len + 5);
        x86_call_rel32(c, rel);
    }
    x86_mov_reg_reg(c, X86_R14, X86_RAX); /* r14 = len(s2) */

    /* alloc(len1 + len2 + 1) */
    x86_mov_reg_reg(c, X86_RDI, X86_RBX);
    x86_add_reg_reg(c, X86_RDI, X86_R14);
    x86_inc_reg(c, X86_RDI);
    {
        int32_t rel = e->rt_alloc - (c->len + 5);
        x86_call_rel32(c, rel);
    }
    /* rax = new buffer */

    /* copy s1 bytes */
    x86_mov_reg_reg(c, X86_RDI, X86_RAX);  /* dst = buffer */
    x86_mov_reg_reg(c, X86_RSI, X86_R12);  /* src = s1 */
    x86_mov_reg_reg(c, X86_RCX, X86_RBX);  /* count = len(s1) */
    x86_mov_reg_reg(c, X86_R12, X86_RAX);  /* save buffer ptr (overwrites s1) */

    /* test rcx, rcx; je s2_copy */
    x86_test_reg_reg(c, X86_RCX, X86_RCX);
    int je_s2 = c->len + 2; /* skip 0F 84 */
    x86_je_rel32(c, 0);

    /* s1_loop: */
    int s1_loop = c->len;
    codebuf_emit(c, 0x0F); codebuf_emit(c, 0xB6); codebuf_emit(c, 0x16); /* movzx edx, byte [rsi] */
    codebuf_emit(c, 0x88); codebuf_emit(c, 0x17); /* mov byte [rdi], dl */
    x86_inc_reg(c, X86_RSI);
    x86_inc_reg(c, X86_RDI);
    x86_dec_reg(c, X86_RCX);
    {
        int32_t rel = s1_loop - (c->len + 6);
        x86_jne_rel32(c, rel);
    }

    /* s2_copy: patch je */
    {
        int target = c->len;
        int32_t rel = target - (je_s2 + 4);
        memcpy(c->code + je_s2, &rel, 4);
    }

    /* copy s2 bytes + null terminator */
    x86_mov_reg_reg(c, X86_RSI, X86_R13);  /* src = s2 */
    x86_mov_reg_reg(c, X86_RCX, X86_R14);  /* count = len(s2) */
    x86_inc_reg(c, X86_RCX);               /* +1 for null */

    int s2_loop = c->len;
    codebuf_emit(c, 0x0F); codebuf_emit(c, 0xB6); codebuf_emit(c, 0x16); /* movzx edx, byte [rsi] */
    codebuf_emit(c, 0x88); codebuf_emit(c, 0x17); /* mov byte [rdi], dl */
    x86_inc_reg(c, X86_RSI);
    x86_inc_reg(c, X86_RDI);
    x86_dec_reg(c, X86_RCX);
    {
        int32_t rel = s2_loop - (c->len + 6);
        x86_jne_rel32(c, rel);
    }

    /* return buffer */
    x86_mov_reg_reg(c, X86_RAX, X86_R12);

    x86_add_reg_imm(c, X86_RSP, 8);
    x86_pop(c, X86_R14);
    x86_pop(c, X86_R13);
    x86_pop(c, X86_R12);
    x86_pop(c, X86_RBX);
    x86_ret(c);
}

/* ------------------------------------------------------------------ */
/*  Instruction emission                                               */
/* ------------------------------------------------------------------ */

static const int arg_regs[] = { X86_RDI, X86_RSI, X86_RDX, X86_RCX, X86_R8, X86_R9 };

static void emit_inst(ElfEmitCtx *e, IRInst *inst, IRFunc *fn, IRProg *prog) {
    CodeBuf *c = &e->code;

    switch (inst->op) {

    case IR_CONST_INT:
    case IR_CONST_BOOL: {
        int64_t val = inst->int_val;
        if (val >= -2147483648LL && val <= 2147483647LL) {
            x86_mov_mem_imm32(c, X86_RBP, temp_disp(inst->dest), (int32_t)val);
        } else {
            x86_mov_reg_imm64(c, X86_RAX, val);
            store_temp(e, X86_RAX, inst->dest);
        }
        break;
    }

    case IR_CONST_STR: {
        /* Load virtual address of string from .data segment */
        x86_mov_reg_imm64(c, X86_RAX, 0); /* placeholder */
        Patch p = {0};
        p.code_pos = c->len - 8;
        p.type = PATCH_STRING_ADDR;
        p.block_idx = (int)inst->int_val; /* string pool index */
        add_patch(e, p);
        store_temp(e, X86_RAX, inst->dest);
        break;
    }

    case IR_COPY:
        load_temp(e, X86_RAX, inst->src1);
        store_temp(e, X86_RAX, inst->dest);
        break;

    case IR_ADD:
        load_temp(e, X86_RAX, inst->src1);
        x86_add_reg_mem(c, X86_RAX, X86_RBP, temp_disp(inst->src2));
        store_temp(e, X86_RAX, inst->dest);
        break;

    case IR_SUB:
        load_temp(e, X86_RAX, inst->src1);
        x86_sub_reg_mem(c, X86_RAX, X86_RBP, temp_disp(inst->src2));
        store_temp(e, X86_RAX, inst->dest);
        break;

    case IR_MUL:
        load_temp(e, X86_RAX, inst->src1);
        x86_imul_reg_mem(c, X86_RAX, X86_RBP, temp_disp(inst->src2));
        store_temp(e, X86_RAX, inst->dest);
        break;

    case IR_DIV:
        load_temp(e, X86_RAX, inst->src1);
        x86_cqo(c);
        x86_idiv_mem(c, X86_RBP, temp_disp(inst->src2));
        store_temp(e, X86_RAX, inst->dest);
        break;

    case IR_MOD:
        load_temp(e, X86_RAX, inst->src1);
        x86_cqo(c);
        x86_idiv_mem(c, X86_RBP, temp_disp(inst->src2));
        store_temp(e, X86_RDX, inst->dest);
        break;

    case IR_NEG:
        load_temp(e, X86_RAX, inst->src1);
        x86_neg_reg(c, X86_RAX);
        store_temp(e, X86_RAX, inst->dest);
        break;

    /* --- Float constant --- */
    case IR_CONST_FLOAT: {
        /* int_val holds the bitcast double; store as 64-bit immediate */
        x86_mov_reg_imm64(c, X86_RAX, inst->int_val);
        store_temp(e, X86_RAX, inst->dest);
        break;
    }

    /* --- Float arithmetic --- */
    case IR_FADD:
        x86_movsd_xmm_mem(c, X86_XMM0, X86_RBP, temp_disp(inst->src1));
        x86_addsd(c, X86_XMM0, X86_RBP, temp_disp(inst->src2));
        x86_movsd_mem_xmm(c, X86_RBP, temp_disp(inst->dest), X86_XMM0);
        break;

    case IR_FSUB:
        x86_movsd_xmm_mem(c, X86_XMM0, X86_RBP, temp_disp(inst->src1));
        x86_subsd(c, X86_XMM0, X86_RBP, temp_disp(inst->src2));
        x86_movsd_mem_xmm(c, X86_RBP, temp_disp(inst->dest), X86_XMM0);
        break;

    case IR_FMUL:
        x86_movsd_xmm_mem(c, X86_XMM0, X86_RBP, temp_disp(inst->src1));
        x86_mulsd(c, X86_XMM0, X86_RBP, temp_disp(inst->src2));
        x86_movsd_mem_xmm(c, X86_RBP, temp_disp(inst->dest), X86_XMM0);
        break;

    case IR_FDIV:
        x86_movsd_xmm_mem(c, X86_XMM0, X86_RBP, temp_disp(inst->src1));
        x86_divsd(c, X86_XMM0, X86_RBP, temp_disp(inst->src2));
        x86_movsd_mem_xmm(c, X86_RBP, temp_disp(inst->dest), X86_XMM0);
        break;

    case IR_FNEG:
        /* Flip sign bit (bit 63) of the bitcast int64 */
        load_temp(e, X86_RAX, inst->src1);
        x86_btc_reg_imm(c, X86_RAX, 63);
        store_temp(e, X86_RAX, inst->dest);
        break;

    /* --- Float comparisons --- */
    case IR_FCMP_EQ: case IR_FCMP_NE: case IR_FCMP_LT:
    case IR_FCMP_GT: case IR_FCMP_LE: case IR_FCMP_GE: {
        x86_movsd_xmm_mem(c, X86_XMM0, X86_RBP, temp_disp(inst->src1));
        x86_ucomisd(c, X86_XMM0, X86_RBP, temp_disp(inst->src2));
        int cc;
        switch (inst->op) {
        case IR_FCMP_EQ: cc = X86_CC_E;  break;
        case IR_FCMP_NE: cc = X86_CC_NE; break;
        case IR_FCMP_LT: cc = X86_CC_B;  break;  /* below (unsigned) */
        case IR_FCMP_GT: cc = X86_CC_A;  break;  /* above (unsigned) */
        case IR_FCMP_LE: cc = X86_CC_BE; break;  /* below or equal */
        case IR_FCMP_GE: cc = X86_CC_AE; break;  /* above or equal */
        default: cc = X86_CC_E; break;
        }
        x86_setcc(c, cc, X86_RAX);
        x86_movzx_reg_reg8(c, X86_RAX, X86_RAX);
        store_temp(e, X86_RAX, inst->dest);
        break;
    }

    case IR_CMP_EQ: case IR_CMP_NE: case IR_CMP_LT:
    case IR_CMP_GT: case IR_CMP_LE: case IR_CMP_GE: {
        load_temp(e, X86_RAX, inst->src1);
        x86_cmp_reg_mem(c, X86_RAX, X86_RBP, temp_disp(inst->src2));
        int cc;
        switch (inst->op) {
        case IR_CMP_EQ: cc = X86_CC_E;  break;
        case IR_CMP_NE: cc = X86_CC_NE; break;
        case IR_CMP_LT: cc = X86_CC_L;  break;
        case IR_CMP_GT: cc = X86_CC_G;  break;
        case IR_CMP_LE: cc = X86_CC_LE; break;
        case IR_CMP_GE: cc = X86_CC_GE; break;
        default: cc = X86_CC_E; break;
        }
        x86_setcc(c, cc, X86_RAX);
        x86_movzx_reg_reg8(c, X86_RAX, X86_RAX);
        store_temp(e, X86_RAX, inst->dest);
        break;
    }

    case IR_AND:
        load_temp(e, X86_RAX, inst->src1);
        x86_and_reg_mem(c, X86_RAX, X86_RBP, temp_disp(inst->src2));
        store_temp(e, X86_RAX, inst->dest);
        break;

    case IR_OR:
        load_temp(e, X86_RAX, inst->src1);
        x86_or_reg_mem(c, X86_RAX, X86_RBP, temp_disp(inst->src2));
        store_temp(e, X86_RAX, inst->dest);
        break;

    case IR_NOT:
        load_temp(e, X86_RAX, inst->src1);
        x86_xor_reg_imm(c, X86_RAX, 1);
        store_temp(e, X86_RAX, inst->dest);
        break;

    case IR_BIT_AND:
        load_temp(e, X86_RAX, inst->src1);
        x86_and_reg_mem(c, X86_RAX, X86_RBP, temp_disp(inst->src2));
        store_temp(e, X86_RAX, inst->dest);
        break;

    case IR_BIT_OR:
        load_temp(e, X86_RAX, inst->src1);
        x86_or_reg_mem(c, X86_RAX, X86_RBP, temp_disp(inst->src2));
        store_temp(e, X86_RAX, inst->dest);
        break;

    case IR_BIT_XOR:
        load_temp(e, X86_RAX, inst->src1);
        x86_xor_reg_mem(c, X86_RAX, X86_RBP, temp_disp(inst->src2));
        store_temp(e, X86_RAX, inst->dest);
        break;

    case IR_BIT_NOT:
        load_temp(e, X86_RAX, inst->src1);
        x86_not_reg(c, X86_RAX);
        store_temp(e, X86_RAX, inst->dest);
        break;

    case IR_SHL:
        load_temp(e, X86_RAX, inst->src1);
        load_temp(e, X86_RCX, inst->src2);
        x86_shl_reg_cl(c, X86_RAX);
        store_temp(e, X86_RAX, inst->dest);
        break;

    case IR_SHR:
        load_temp(e, X86_RAX, inst->src1);
        load_temp(e, X86_RCX, inst->src2);
        x86_sar_reg_cl(c, X86_RAX);
        store_temp(e, X86_RAX, inst->dest);
        break;

    case IR_ALLOCA: {
        e->alloca_offset += (int)inst->int_val;
        int off = fn->temp_count * 8 + e->alloca_offset;
        x86_lea_reg_mem(c, X86_RAX, X86_RBP, -off);
        store_temp(e, X86_RAX, inst->dest);
        break;
    }

    case IR_LOAD: {
        load_temp(e, X86_RAX, inst->src1);
        if (inst->src2 >= 0) {
            load_temp(e, X86_RCX, inst->src2);
            x86_add_reg_reg(c, X86_RAX, X86_RCX);
        }
        if (inst->int_val)
            x86_add_reg_imm(c, X86_RAX, (int32_t)inst->int_val);
        x86_mov_reg_ind(c, X86_RAX, X86_RAX);
        store_temp(e, X86_RAX, inst->dest);
        break;
    }

    case IR_STORE: {
        load_temp(e, X86_RAX, inst->src1);
        if (inst->src2 >= 0) {
            load_temp(e, X86_RCX, inst->src2);
            x86_add_reg_reg(c, X86_RAX, X86_RCX);
        }
        if (inst->int_val)
            x86_add_reg_imm(c, X86_RAX, (int32_t)inst->int_val);
        load_temp(e, X86_RDX, inst->dest);
        x86_mov_ind_reg(c, X86_RAX, X86_RDX);
        break;
    }

    case IR_PARAM:
        store_temp(e, arg_regs[inst->src1], inst->dest);
        break;

    case IR_CALL: {
        int argc = (int)inst->int_val;
        for (int i = 0; i < argc && i < 6; i++)
            load_temp(e, arg_regs[i], inst->src1 + i);

        Patch p = {0};
        p.code_pos = c->len + 1; /* skip E8 opcode */
        p.type = PATCH_FUNC_CALL;
        p.func_name = inst->str_val;
        x86_call_rel32(c, 0);
        add_patch(e, p);

        if (inst->dest >= 0)
            store_temp(e, X86_RAX, inst->dest);
        break;
    }

    case IR_PRINT_INT: {
        load_temp(e, X86_RDI, inst->src1);
        Patch p = {0};
        p.code_pos = c->len + 1;
        p.type = PATCH_RUNTIME;
        p.runtime_offset = e->rt_print_int;
        x86_call_rel32(c, 0);
        add_patch(e, p);
        break;
    }

    case IR_PRINT_STR: {
        load_temp(e, X86_RDI, inst->src1);
        Patch p = {0};
        p.code_pos = c->len + 1;
        p.type = PATCH_RUNTIME;
        p.runtime_offset = e->rt_print_str;
        x86_call_rel32(c, 0);
        add_patch(e, p);
        break;
    }

    case IR_PRINT_BOOL: {
        load_temp(e, X86_RDI, inst->src1);
        Patch p = {0};
        p.code_pos = c->len + 1;
        p.type = PATCH_RUNTIME;
        p.runtime_offset = e->rt_print_bool;
        x86_call_rel32(c, 0);
        add_patch(e, p);
        break;
    }

    case IR_PRINT_FLOAT: {
        load_temp(e, X86_RDI, inst->src1);
        Patch p = {0};
        p.code_pos = c->len + 1;
        p.type = PATCH_RUNTIME;
        p.runtime_offset = e->rt_print_float;
        x86_call_rel32(c, 0);
        add_patch(e, p);
        break;
    }

    case IR_STRLEN: {
        load_temp(e, X86_RDI, inst->src1);
        Patch p = {0};
        p.code_pos = c->len + 1;
        p.type = PATCH_RUNTIME;
        p.runtime_offset = e->rt_strlen;
        x86_call_rel32(c, 0);
        add_patch(e, p);
        store_temp(e, X86_RAX, inst->dest);
        break;
    }

    case IR_STR_INDEX: {
        /* str[idx] -> 1-char string in alloca buffer */
        load_temp(e, X86_RAX, inst->src1);   /* str ptr */
        load_temp(e, X86_RCX, inst->src2);   /* idx */
        x86_add_reg_reg(c, X86_RAX, X86_RCX); /* rax = &str[idx] */
        /* movzx edx, byte [rax] */
        codebuf_emit(c, 0x0F); codebuf_emit(c, 0xB6); codebuf_emit(c, 0x10);
        /* load dest (buffer ptr from alloca) into r11 */
        load_temp(e, X86_R11, inst->dest);
        /* mov byte [r11], dl */
        codebuf_emit(c, 0x41); codebuf_emit(c, 0x88); codebuf_emit(c, 0x13);
        /* mov byte [r11+1], 0 */
        codebuf_emit(c, 0x41); codebuf_emit(c, 0xC6); codebuf_emit(c, 0x43);
        codebuf_emit(c, 0x01); codebuf_emit(c, 0x00);
        break;
    }

    case IR_STR_CONCAT: {
        load_temp(e, X86_RDI, inst->src1);
        load_temp(e, X86_RSI, inst->src2);
        Patch p = {0};
        p.code_pos = c->len + 1;
        p.type = PATCH_RUNTIME;
        p.runtime_offset = e->rt_str_concat;
        x86_call_rel32(c, 0);
        add_patch(e, p);
        store_temp(e, X86_RAX, inst->dest);
        break;
    }

    case IR_BRANCH: {
        load_temp(e, X86_RAX, inst->src1);
        x86_cmp_reg_imm(c, X86_RAX, 0);

        /* je false_block */
        Patch p_false = {0};
        p_false.code_pos = c->len + 2; /* skip 0F 84 */
        p_false.type = PATCH_BLOCK_JMP;
        p_false.func_idx = e->cur_func;
        p_false.block_idx = (int)inst->int_val;
        x86_je_rel32(c, 0);
        add_patch(e, p_false);

        /* jmp true_block */
        Patch p_true = {0};
        p_true.code_pos = c->len + 1; /* skip E9 */
        p_true.type = PATCH_BLOCK_JMP;
        p_true.func_idx = e->cur_func;
        p_true.block_idx = inst->label;
        x86_jmp_rel32(c, 0);
        add_patch(e, p_true);
        break;
    }

    case IR_JUMP: {
        Patch p = {0};
        p.code_pos = c->len + 1;
        p.type = PATCH_BLOCK_JMP;
        p.func_idx = e->cur_func;
        p.block_idx = inst->label;
        x86_jmp_rel32(c, 0);
        add_patch(e, p);
        break;
    }

    case IR_RET:
        if (inst->src1 >= 0)
            load_temp(e, X86_RAX, inst->src1);
        else
            x86_xor_reg_reg(c, X86_RAX, X86_RAX);
        x86_leave(c);
        x86_ret(c);
        break;

    case IR_EXIT:
        load_temp(e, X86_RDI, inst->src1);
        x86_mov_reg_imm64(c, X86_RAX, 60);  /* sys_exit */
        x86_syscall(c);
        break;

    case IR_SQRT:
        /* sqrtsd xmm0, [src1]; movsd [dest], xmm0 */
        x86_sqrtsd(c, X86_XMM0, X86_RBP, temp_disp(inst->src1));
        x86_movsd_mem_xmm(c, X86_RBP, temp_disp(inst->dest), X86_XMM0);
        break;

    case IR_SIN:
        /* fld [src1]; fsin; fstp [dest] */
        x86_fld_mem(c, X86_RBP, temp_disp(inst->src1));
        x86_fsin(c);
        x86_fstp_mem(c, X86_RBP, temp_disp(inst->dest));
        break;

    case IR_COS:
        /* fld [src1]; fcos; fstp [dest] */
        x86_fld_mem(c, X86_RBP, temp_disp(inst->src1));
        x86_fcos(c);
        x86_fstp_mem(c, X86_RBP, temp_disp(inst->dest));
        break;

    case IR_FLOOR:
        /* roundsd xmm0, [src1], 0x09 (floor); movsd [dest], xmm0 */
        x86_roundsd(c, X86_XMM0, X86_RBP, temp_disp(inst->src1), 0x09);
        x86_movsd_mem_xmm(c, X86_RBP, temp_disp(inst->dest), X86_XMM0);
        break;

    case IR_CEIL:
        /* roundsd xmm0, [src1], 0x0A (ceil); movsd [dest], xmm0 */
        x86_roundsd(c, X86_XMM0, X86_RBP, temp_disp(inst->src1), 0x0A);
        x86_movsd_mem_xmm(c, X86_RBP, temp_disp(inst->dest), X86_XMM0);
        break;
    }

    (void)prog;
}

/* ------------------------------------------------------------------ */
/*  Function emission                                                  */
/* ------------------------------------------------------------------ */

static void emit_func(ElfEmitCtx *e, IRFunc *fn, int func_idx, IRProg *prog) {
    CodeBuf *c = &e->code;

    e->cur_func = func_idx;
    e->func_offsets[func_idx] = c->len;

    /* Prologue */
    x86_push(c, X86_RBP);
    x86_mov_reg_reg(c, X86_RBP, X86_RSP);

    /* Compute total alloca size */
    int total_alloca = 0;
    for (int bi = 0; bi < fn->block_count; bi++)
        for (int ii = 0; ii < fn->blocks[bi].count; ii++)
            if (fn->blocks[bi].instrs[ii].op == IR_ALLOCA)
                total_alloca += (int)fn->blocks[bi].instrs[ii].int_val;
    fn->alloca_size = total_alloca;

    int frame_size = fn->temp_count * 8 + total_alloca;
    if (frame_size % 16 != 0) frame_size += 8;
    if (frame_size > 0)
        x86_sub_reg_imm(c, X86_RSP, frame_size);

    e->alloca_offset = 0;

    /* Allocate block offset tracking */
    e->block_offsets[func_idx] = malloc(fn->block_count * sizeof(int));

    /* Emit blocks */
    for (int bi = 0; bi < fn->block_count; bi++) {
        IRBlock *blk = &fn->blocks[bi];
        e->block_offsets[func_idx][bi] = c->len;

        for (int ii = 0; ii < blk->count; ii++)
            emit_inst(e, &blk->instrs[ii], fn, prog);
    }
}

/* ------------------------------------------------------------------ */
/*  Top-level emission                                                 */
/* ------------------------------------------------------------------ */

void emit_elf(IRProg *prog, const char *output_path) {
    ElfEmitCtx e = {0};
    codebuf_init(&e.code);

    /* Initialize data segment with runtime strings */
    e.data_cap = 256;
    e.data = malloc(e.data_cap);
    e.data_len = 0;

    e.data_newline = data_add(&e, "\n", 1);
    e.data_true = data_add(&e, "true\n", 5);
    e.data_false = data_add(&e, "false\n", 6);
    e.data_dot = data_add(&e, ".", 1);
    e.data_minus = data_add(&e, "-", 1);

    /* Add user string pool to .data */
    int *string_offsets = NULL;
    if (prog->string_count > 0) {
        string_offsets = malloc(prog->string_count * sizeof(int));
        for (int i = 0; i < prog->string_count; i++)
            string_offsets[i] = data_add_string(&e, prog->strings[i]);
    }

    /* --- Emit runtime routines --- */
    emit_runtime_print_int(&e);
    emit_runtime_print_str(&e);
    emit_runtime_print_bool(&e);
    emit_runtime_print_float(&e);
    emit_runtime_strlen(&e);
    emit_runtime_alloc(&e);
    emit_runtime_str_concat(&e);

    /* --- Emit user functions --- */
    e.func_offsets = malloc(prog->func_count * sizeof(int));
    e.block_offsets = malloc(prog->func_count * sizeof(int *));

    for (int i = 0; i < prog->func_count; i++)
        emit_func(&e, &prog->funcs[i], i, prog);

    /* --- Emit _start entry point --- */
    e.rt_start = e.code.len;
    {
        CodeBuf *c = &e.code;
        /* find main function */
        int main_idx = -1;
        for (int i = 0; i < prog->func_count; i++) {
            if (strcmp(prog->funcs[i].name, "main") == 0) {
                main_idx = i;
                break;
            }
        }
        if (main_idx >= 0) {
            int32_t rel = e.func_offsets[main_idx] - (c->len + 5);
            x86_call_rel32(c, rel);
        }
        /* mov rdi, rax (exit code from main) */
        x86_mov_reg_reg(c, X86_RDI, X86_RAX);
        /* mov rax, 60 (sys_exit) */
        x86_mov_reg_imm64(c, X86_RAX, 60);
        x86_syscall(c);
    }

    /* --- Resolve patches --- */
    uint64_t data_vaddr = ELF_DATA_VADDR;

    for (int i = 0; i < e.patch_count; i++) {
        Patch *p = &e.patches[i];

        switch (p->type) {
        case PATCH_FUNC_CALL: {
            int target = -1;
            for (int fi = 0; fi < prog->func_count; fi++) {
                if (strcmp(prog->funcs[fi].name, p->func_name) == 0) {
                    target = e.func_offsets[fi];
                    break;
                }
            }
            if (target >= 0) {
                int32_t rel = target - (p->code_pos + 4);
                memcpy(e.code.code + p->code_pos, &rel, 4);
            }
            break;
        }
        case PATCH_BLOCK_JMP: {
            int target = e.block_offsets[p->func_idx][p->block_idx];
            int32_t rel = target - (p->code_pos + 4);
            memcpy(e.code.code + p->code_pos, &rel, 4);
            break;
        }
        case PATCH_RUNTIME: {
            int32_t rel = p->runtime_offset - (p->code_pos + 4);
            memcpy(e.code.code + p->code_pos, &rel, 4);
            break;
        }
        case PATCH_STRING_ADDR: {
            uint64_t addr = data_vaddr + string_offsets[p->block_idx];
            memcpy(e.code.code + p->code_pos, &addr, 8);
            break;
        }
        case PATCH_DATA_ADDR: {
            uint64_t addr = data_vaddr + p->block_idx;
            memcpy(e.code.code + p->code_pos, &addr, 8);
            break;
        }
        }
    }

    /* --- Write ELF64 binary --- */
    elf64_write(output_path,
                e.code.code, e.code.len,
                e.data, e.data_len,
                e.rt_start);

    /* Cleanup */
    for (int i = 0; i < prog->func_count; i++)
        free(e.block_offsets[i]);
    free(e.block_offsets);
    free(e.func_offsets);
    free(e.patches);
    free(e.data);
    free(string_offsets);
    codebuf_free(&e.code);
}
