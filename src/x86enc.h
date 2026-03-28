#ifndef X86ENC_H
#define X86ENC_H

#include <stdint.h>

/* Register encoding constants */
enum {
    X86_RAX = 0, X86_RCX = 1, X86_RDX = 2, X86_RBX = 3,
    X86_RSP = 4, X86_RBP = 5, X86_RSI = 6, X86_RDI = 7,
    X86_R8  = 8, X86_R9  = 9, X86_R10 = 10, X86_R11 = 11
};

/* Condition codes for setcc/jcc */
enum {
    X86_CC_E  = 0x4,   /* equal (ZF=1) */
    X86_CC_NE = 0x5,   /* not equal (ZF=0) */
    X86_CC_L  = 0xC,   /* less (SF!=OF) */
    X86_CC_GE = 0xD,   /* greater or equal (SF=OF) */
    X86_CC_LE = 0xE,   /* less or equal (ZF=1 or SF!=OF) */
    X86_CC_G  = 0xF    /* greater (ZF=0 and SF=OF) */
};

/* Growable byte buffer for machine code */
typedef struct {
    uint8_t *code;
    int      len;
    int      cap;
} CodeBuf;

void codebuf_init(CodeBuf *c);
void codebuf_free(CodeBuf *c);
void codebuf_emit(CodeBuf *c, uint8_t byte);

/* --- MOV --- */
void x86_mov_reg_mem(CodeBuf *c, int reg, int base, int32_t disp);
void x86_mov_mem_reg(CodeBuf *c, int base, int32_t disp, int reg);
void x86_mov_mem_imm32(CodeBuf *c, int base, int32_t disp, int32_t imm);
void x86_mov_reg_imm64(CodeBuf *c, int reg, int64_t imm);
void x86_mov_reg_reg(CodeBuf *c, int dst, int src);
void x86_mov_reg_ind(CodeBuf *c, int dst, int base);      /* mov dst, [base] */
void x86_mov_ind_reg(CodeBuf *c, int base, int src);      /* mov [base], src */

/* --- LEA --- */
void x86_lea_reg_mem(CodeBuf *c, int reg, int base, int32_t disp);

/* --- Arithmetic --- */
void x86_add_reg_mem(CodeBuf *c, int reg, int base, int32_t disp);
void x86_add_reg_reg(CodeBuf *c, int dst, int src);
void x86_add_reg_imm(CodeBuf *c, int reg, int32_t imm);
void x86_sub_reg_mem(CodeBuf *c, int reg, int base, int32_t disp);
void x86_sub_reg_reg(CodeBuf *c, int dst, int src);
void x86_sub_reg_imm(CodeBuf *c, int reg, int32_t imm);
void x86_imul_reg_mem(CodeBuf *c, int reg, int base, int32_t disp);
void x86_cqo(CodeBuf *c);
void x86_idiv_mem(CodeBuf *c, int base, int32_t disp);
void x86_div_reg(CodeBuf *c, int reg);              /* unsigned div rax by reg */
void x86_neg_reg(CodeBuf *c, int reg);
void x86_inc_reg(CodeBuf *c, int reg);
void x86_dec_reg(CodeBuf *c, int reg);

/* --- Compare --- */
void x86_cmp_reg_mem(CodeBuf *c, int reg, int base, int32_t disp);
void x86_cmp_reg_imm(CodeBuf *c, int reg, int32_t imm);
void x86_test_reg_reg(CodeBuf *c, int r1, int r2);

/* --- Setcc --- */
void x86_setcc(CodeBuf *c, int cc, int reg);
void x86_movzx_reg_reg8(CodeBuf *c, int dst, int src8);

/* --- Logic --- */
void x86_and_reg_mem(CodeBuf *c, int reg, int base, int32_t disp);
void x86_or_reg_mem(CodeBuf *c, int reg, int base, int32_t disp);
void x86_xor_reg_imm(CodeBuf *c, int reg, int32_t imm);
void x86_xor_reg_reg(CodeBuf *c, int dst, int src);

/* --- Stack --- */
void x86_push(CodeBuf *c, int reg);
void x86_pop(CodeBuf *c, int reg);

/* --- Control flow --- */
void x86_call_rel32(CodeBuf *c, int32_t rel);
void x86_jmp_rel32(CodeBuf *c, int32_t rel);
void x86_je_rel32(CodeBuf *c, int32_t rel);
void x86_jne_rel32(CodeBuf *c, int32_t rel);
void x86_jge_rel32(CodeBuf *c, int32_t rel);

/* --- Misc --- */
void x86_leave(CodeBuf *c);
void x86_ret(CodeBuf *c);
void x86_syscall(CodeBuf *c);

#endif
