#ifndef X86ENC_H
#define X86ENC_H

#include <stdint.h>

/* Register encoding constants */
enum {
    X86_RAX = 0, X86_RCX = 1, X86_RDX = 2, X86_RBX = 3,
    X86_RSP = 4, X86_RBP = 5, X86_RSI = 6, X86_RDI = 7,
    X86_R8  = 8, X86_R9  = 9, X86_R10 = 10, X86_R11 = 11,
    X86_R12 = 12, X86_R13 = 13, X86_R14 = 14, X86_R15 = 15
};

/* XMM register encoding constants */
enum {
    X86_XMM0 = 0, X86_XMM1 = 1, X86_XMM2 = 2, X86_XMM3 = 3,
    X86_XMM4 = 4, X86_XMM5 = 5, X86_XMM6 = 6, X86_XMM7 = 7
};

/* Condition codes for setcc/jcc */
enum {
    X86_CC_E  = 0x4,   /* equal (ZF=1) */
    X86_CC_NE = 0x5,   /* not equal (ZF=0) */
    X86_CC_L  = 0xC,   /* less (SF!=OF) */
    X86_CC_GE = 0xD,   /* greater or equal (SF=OF) */
    X86_CC_LE = 0xE,   /* less or equal (ZF=1 or SF!=OF) */
    X86_CC_G  = 0xF,   /* greater (ZF=0 and SF=OF) */
    /* unsigned condition codes (for float comparisons after ucomisd) */
    X86_CC_B  = 0x2,   /* below (CF=1) */
    X86_CC_AE = 0x3,   /* above or equal (CF=0) */
    X86_CC_BE = 0x6,   /* below or equal (CF=1 or ZF=1) */
    X86_CC_A  = 0x7    /* above (CF=0 and ZF=0) */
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

/* --- Bitwise --- */
void x86_not_reg(CodeBuf *c, int reg);                   /* not reg */
void x86_xor_reg_mem(CodeBuf *c, int reg, int base, int32_t disp);
void x86_shl_reg_cl(CodeBuf *c, int reg);                /* shl reg, cl */
void x86_sar_reg_cl(CodeBuf *c, int reg);                /* sar reg, cl */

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
void x86_btc_reg_imm(CodeBuf *c, int reg, uint8_t bit);  /* btc reg, imm8 */

/* --- SSE2 (scalar double) --- */
void x86_movsd_xmm_mem(CodeBuf *c, int xmm, int base, int32_t disp);
void x86_movsd_mem_xmm(CodeBuf *c, int base, int32_t disp, int xmm);
void x86_addsd(CodeBuf *c, int dst_xmm, int base, int32_t disp);
void x86_subsd(CodeBuf *c, int dst_xmm, int base, int32_t disp);
void x86_mulsd(CodeBuf *c, int dst_xmm, int base, int32_t disp);
void x86_divsd(CodeBuf *c, int dst_xmm, int base, int32_t disp);
void x86_ucomisd(CodeBuf *c, int xmm1, int base, int32_t disp);
void x86_cvttsd2si(CodeBuf *c, int gpr, int xmm);       /* truncate double→int64 */
void x86_cvtsi2sd(CodeBuf *c, int xmm, int gpr);        /* int64→double */
void x86_sqrtsd(CodeBuf *c, int dst_xmm, int base, int32_t disp);
void x86_roundsd(CodeBuf *c, int dst_xmm, int base, int32_t disp, uint8_t mode);
void x86_fld_mem(CodeBuf *c, int base, int32_t disp);   /* fld qword [base+disp] */
void x86_fstp_mem(CodeBuf *c, int base, int32_t disp);  /* fstp qword [base+disp] */
void x86_fsin(CodeBuf *c);                               /* fsin */
void x86_fcos(CodeBuf *c);                               /* fcos */

#endif
