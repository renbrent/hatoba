#include "x86enc.h"
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/*  CodeBuf helpers                                                    */
/* ------------------------------------------------------------------ */

void codebuf_init(CodeBuf *c) {
    c->cap = 4096;
    c->code = malloc(c->cap);
    c->len = 0;
}

void codebuf_free(CodeBuf *c) {
    free(c->code);
    c->code = NULL;
    c->len = c->cap = 0;
}

void codebuf_emit(CodeBuf *c, uint8_t byte) {
    if (c->len >= c->cap) {
        c->cap *= 2;
        c->code = realloc(c->code, c->cap);
    }
    c->code[c->len++] = byte;
}

static void emit_bytes(CodeBuf *c, const void *data, int n) {
    for (int i = 0; i < n; i++)
        codebuf_emit(c, ((const uint8_t *)data)[i]);
}

static void emit32(CodeBuf *c, int32_t v) {
    emit_bytes(c, &v, 4);
}

static void emit64(CodeBuf *c, int64_t v) {
    emit_bytes(c, &v, 8);
}

/* ------------------------------------------------------------------ */
/*  x86_64 encoding helpers                                            */
/* ------------------------------------------------------------------ */

/* REX prefix: 0100 WRXB */
static uint8_t rex(int w, int r, int x, int b) {
    return 0x40 | (w << 3) | (r << 2) | (x << 1) | b;
}

/* Does this register require the REX.B or REX.R extension? */
static int is_ext(int reg) { return reg >= 8; }

/* Low 3 bits of register encoding */
static int reg3(int reg) { return reg & 7; }

/*
 * Emit REX prefix for 64-bit operation.
 * r = register used in ModR/M.reg field (or opcode extension)
 * b = register used in ModR/M.r/m field (base register)
 */
static void emit_rex_w(CodeBuf *c, int r, int b) {
    codebuf_emit(c, rex(1, is_ext(r), 0, is_ext(b)));
}

/*
 * Emit ModR/M + optional SIB + displacement for [base + disp32].
 * reg = the reg/opcode field (3 bits).
 * base = the base register.
 * disp = displacement.
 *
 * We always use mod=10 (disp32) for simplicity, which always works
 * (mod=01 with disp8 would save bytes but complicates the encoder).
 * Special case: base=RSP (4) needs a SIB byte.
 * Special case: base=RBP (5) with mod=00 means RIP-relative, not [rbp],
 * so we always use mod=10 with disp32 for [rbp+disp].
 */
static void emit_modrm_mem(CodeBuf *c, int reg_field, int base, int32_t disp) {
    int mod = 0x80; /* mod=10: [base + disp32] */
    int rm = reg3(base);

    if (rm == 4) {
        /* RSP/R12 as base: need SIB byte (no index, base=RSP) */
        codebuf_emit(c, (uint8_t)(mod | (reg3(reg_field) << 3) | 4));
        codebuf_emit(c, 0x24); /* SIB: scale=00, index=100(none), base=100(RSP) */
    } else {
        codebuf_emit(c, (uint8_t)(mod | (reg3(reg_field) << 3) | rm));
    }
    emit32(c, disp);
}

/* Emit ModR/M for register-register (mod=11) */
static void emit_modrm_rr(CodeBuf *c, int reg_field, int rm) {
    codebuf_emit(c, (uint8_t)(0xC0 | (reg3(reg_field) << 3) | reg3(rm)));
}

/* Emit ModR/M for [base] with no displacement (mod=00) */
static void emit_modrm_ind(CodeBuf *c, int reg_field, int base) {
    int rm = reg3(base);
    if (rm == 5) {
        /* RBP/R13 with mod=00 means RIP-relative; use mod=01 disp8=0 instead */
        codebuf_emit(c, (uint8_t)(0x40 | (reg3(reg_field) << 3) | rm));
        codebuf_emit(c, 0); /* disp8 = 0 */
    } else if (rm == 4) {
        /* RSP/R12: need SIB byte */
        codebuf_emit(c, (uint8_t)(0x00 | (reg3(reg_field) << 3) | 4));
        codebuf_emit(c, 0x24);
    } else {
        codebuf_emit(c, (uint8_t)(0x00 | (reg3(reg_field) << 3) | rm));
    }
}

/* ------------------------------------------------------------------ */
/*  MOV instructions                                                   */
/* ------------------------------------------------------------------ */

/* mov reg, [base + disp32] */
void x86_mov_reg_mem(CodeBuf *c, int reg, int base, int32_t disp) {
    emit_rex_w(c, reg, base);
    codebuf_emit(c, 0x8B);
    emit_modrm_mem(c, reg, base, disp);
}

/* mov [base + disp32], reg */
void x86_mov_mem_reg(CodeBuf *c, int base, int32_t disp, int reg) {
    emit_rex_w(c, reg, base);
    codebuf_emit(c, 0x89);
    emit_modrm_mem(c, reg, base, disp);
}

/* mov qword [base + disp32], imm32 (sign-extended to 64-bit) */
void x86_mov_mem_imm32(CodeBuf *c, int base, int32_t disp, int32_t imm) {
    emit_rex_w(c, 0, base);
    codebuf_emit(c, 0xC7);
    emit_modrm_mem(c, 0, base, disp); /* /0 */
    emit32(c, imm);
}

/* mov reg, imm64 (REX.W + B8+rd + imm64) */
void x86_mov_reg_imm64(CodeBuf *c, int reg, int64_t imm) {
    codebuf_emit(c, rex(1, 0, 0, is_ext(reg)));
    codebuf_emit(c, (uint8_t)(0xB8 + reg3(reg)));
    emit64(c, imm);
}

/* mov dst, src (reg-reg) */
void x86_mov_reg_reg(CodeBuf *c, int dst, int src) {
    emit_rex_w(c, src, dst);
    codebuf_emit(c, 0x89);
    emit_modrm_rr(c, src, dst);
}

/* mov dst, [base] (indirect, no displacement) */
void x86_mov_reg_ind(CodeBuf *c, int dst, int base) {
    emit_rex_w(c, dst, base);
    codebuf_emit(c, 0x8B);
    emit_modrm_ind(c, dst, base);
}

/* mov [base], src (indirect, no displacement) */
void x86_mov_ind_reg(CodeBuf *c, int base, int src) {
    emit_rex_w(c, src, base);
    codebuf_emit(c, 0x89);
    emit_modrm_ind(c, src, base);
}

/* ------------------------------------------------------------------ */
/*  LEA                                                                */
/* ------------------------------------------------------------------ */

/* lea reg, [base + disp32] */
void x86_lea_reg_mem(CodeBuf *c, int reg, int base, int32_t disp) {
    emit_rex_w(c, reg, base);
    codebuf_emit(c, 0x8D);
    emit_modrm_mem(c, reg, base, disp);
}

/* ------------------------------------------------------------------ */
/*  Arithmetic                                                         */
/* ------------------------------------------------------------------ */

/* add reg, [base + disp32] */
void x86_add_reg_mem(CodeBuf *c, int reg, int base, int32_t disp) {
    emit_rex_w(c, reg, base);
    codebuf_emit(c, 0x03);
    emit_modrm_mem(c, reg, base, disp);
}

/* add dst, src (reg-reg) */
void x86_add_reg_reg(CodeBuf *c, int dst, int src) {
    emit_rex_w(c, src, dst);
    codebuf_emit(c, 0x01);
    emit_modrm_rr(c, src, dst);
}

/* add reg, imm32 */
void x86_add_reg_imm(CodeBuf *c, int reg, int32_t imm) {
    emit_rex_w(c, 0, reg);
    codebuf_emit(c, 0x81);
    emit_modrm_rr(c, 0, reg); /* /0 = add */
    emit32(c, imm);
}

/* sub reg, [base + disp32] */
void x86_sub_reg_mem(CodeBuf *c, int reg, int base, int32_t disp) {
    emit_rex_w(c, reg, base);
    codebuf_emit(c, 0x2B);
    emit_modrm_mem(c, reg, base, disp);
}

/* sub dst, src (reg-reg) */
void x86_sub_reg_reg(CodeBuf *c, int dst, int src) {
    emit_rex_w(c, src, dst);
    codebuf_emit(c, 0x29);
    emit_modrm_rr(c, src, dst);
}

/* sub reg, imm32 */
void x86_sub_reg_imm(CodeBuf *c, int reg, int32_t imm) {
    emit_rex_w(c, 0, reg);
    codebuf_emit(c, 0x81);
    emit_modrm_rr(c, 5, reg); /* /5 = sub */
    emit32(c, imm);
}

/* imul reg, [base + disp32] */
void x86_imul_reg_mem(CodeBuf *c, int reg, int base, int32_t disp) {
    emit_rex_w(c, reg, base);
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0xAF);
    emit_modrm_mem(c, reg, base, disp);
}

/* cqo — sign-extend RAX into RDX:RAX */
void x86_cqo(CodeBuf *c) {
    codebuf_emit(c, rex(1, 0, 0, 0));
    codebuf_emit(c, 0x99);
}

/* idiv qword [base + disp32] */
void x86_idiv_mem(CodeBuf *c, int base, int32_t disp) {
    emit_rex_w(c, 0, base);
    codebuf_emit(c, 0xF7);
    emit_modrm_mem(c, 7, base, disp); /* /7 = idiv */
}

/* neg reg */
void x86_neg_reg(CodeBuf *c, int reg) {
    emit_rex_w(c, 0, reg);
    codebuf_emit(c, 0xF7);
    emit_modrm_rr(c, 3, reg); /* /3 = neg */
}

/* inc reg */
void x86_inc_reg(CodeBuf *c, int reg) {
    emit_rex_w(c, 0, reg);
    codebuf_emit(c, 0xFF);
    emit_modrm_rr(c, 0, reg); /* /0 = inc */
}

/* dec reg */
void x86_dec_reg(CodeBuf *c, int reg) {
    emit_rex_w(c, 0, reg);
    codebuf_emit(c, 0xFF);
    emit_modrm_rr(c, 1, reg); /* /1 = dec */
}

/* unsigned div: rdx:rax / reg → rax=quotient, rdx=remainder */
void x86_div_reg(CodeBuf *c, int reg) {
    emit_rex_w(c, 0, reg);
    codebuf_emit(c, 0xF7);
    emit_modrm_rr(c, 6, reg); /* /6 = div */
}

/* ------------------------------------------------------------------ */
/*  Compare                                                            */
/* ------------------------------------------------------------------ */

/* cmp reg, [base + disp32] */
void x86_cmp_reg_mem(CodeBuf *c, int reg, int base, int32_t disp) {
    emit_rex_w(c, reg, base);
    codebuf_emit(c, 0x3B);
    emit_modrm_mem(c, reg, base, disp);
}

/* cmp reg, imm32 */
void x86_cmp_reg_imm(CodeBuf *c, int reg, int32_t imm) {
    emit_rex_w(c, 0, reg);
    codebuf_emit(c, 0x81);
    emit_modrm_rr(c, 7, reg); /* /7 = cmp */
    emit32(c, imm);
}

/* test r1, r2 (reg-reg, sets flags based on r1 AND r2) */
void x86_test_reg_reg(CodeBuf *c, int r1, int r2) {
    emit_rex_w(c, r1, r2);
    codebuf_emit(c, 0x85);
    emit_modrm_rr(c, r1, r2);
}

/* ------------------------------------------------------------------ */
/*  Setcc / movzx                                                      */
/* ------------------------------------------------------------------ */

/* setcc al (cc = condition code, e.g. X86_CC_E for sete) */
void x86_setcc(CodeBuf *c, int cc, int reg) {
    if (is_ext(reg))
        codebuf_emit(c, rex(0, 0, 0, 1));
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, (uint8_t)(0x90 + cc));
    emit_modrm_rr(c, 0, reg);
}

/* movzx reg64, reg8 (zero-extend byte to 64-bit) */
void x86_movzx_reg_reg8(CodeBuf *c, int dst, int src8) {
    emit_rex_w(c, dst, src8);
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0xB6);
    emit_modrm_rr(c, dst, src8);
}

/* ------------------------------------------------------------------ */
/*  Logic                                                              */
/* ------------------------------------------------------------------ */

/* and reg, [base + disp32] */
void x86_and_reg_mem(CodeBuf *c, int reg, int base, int32_t disp) {
    emit_rex_w(c, reg, base);
    codebuf_emit(c, 0x23);
    emit_modrm_mem(c, reg, base, disp);
}

/* or reg, [base + disp32] */
void x86_or_reg_mem(CodeBuf *c, int reg, int base, int32_t disp) {
    emit_rex_w(c, reg, base);
    codebuf_emit(c, 0x0B);
    emit_modrm_mem(c, reg, base, disp);
}

/* xor reg, imm32 */
void x86_xor_reg_imm(CodeBuf *c, int reg, int32_t imm) {
    emit_rex_w(c, 0, reg);
    codebuf_emit(c, 0x81);
    emit_modrm_rr(c, 6, reg); /* /6 = xor */
    emit32(c, imm);
}

/* xor dst, src (reg-reg) */
void x86_xor_reg_reg(CodeBuf *c, int dst, int src) {
    emit_rex_w(c, src, dst);
    codebuf_emit(c, 0x31);
    emit_modrm_rr(c, src, dst);
}

/* not reg — REX.W F7 /2 */
void x86_not_reg(CodeBuf *c, int reg) {
    emit_rex_w(c, 0, reg);
    codebuf_emit(c, 0xF7);
    emit_modrm_rr(c, 2, reg);
}

/* xor reg, [base + disp32] — REX.W 33 /r */
void x86_xor_reg_mem(CodeBuf *c, int reg, int base, int32_t disp) {
    emit_rex_w(c, reg, base);
    codebuf_emit(c, 0x33);
    emit_modrm_mem(c, reg, base, disp);
}

/* shl reg, cl — REX.W D3 /4 */
void x86_shl_reg_cl(CodeBuf *c, int reg) {
    emit_rex_w(c, 0, reg);
    codebuf_emit(c, 0xD3);
    emit_modrm_rr(c, 4, reg);
}

/* sar reg, cl — REX.W D3 /7 */
void x86_sar_reg_cl(CodeBuf *c, int reg) {
    emit_rex_w(c, 0, reg);
    codebuf_emit(c, 0xD3);
    emit_modrm_rr(c, 7, reg);
}

/* ------------------------------------------------------------------ */
/*  Stack                                                              */
/* ------------------------------------------------------------------ */

/* push reg */
void x86_push(CodeBuf *c, int reg) {
    if (is_ext(reg))
        codebuf_emit(c, rex(0, 0, 0, 1));
    codebuf_emit(c, (uint8_t)(0x50 + reg3(reg)));
}

/* pop reg */
void x86_pop(CodeBuf *c, int reg) {
    if (is_ext(reg))
        codebuf_emit(c, rex(0, 0, 0, 1));
    codebuf_emit(c, (uint8_t)(0x58 + reg3(reg)));
}

/* ------------------------------------------------------------------ */
/*  Control flow                                                       */
/* ------------------------------------------------------------------ */

/* call rel32 — opcode E8 + 4 bytes relative offset */
void x86_call_rel32(CodeBuf *c, int32_t rel) {
    codebuf_emit(c, 0xE8);
    emit32(c, rel);
}

/* jmp rel32 — opcode E9 + 4 bytes relative offset */
void x86_jmp_rel32(CodeBuf *c, int32_t rel) {
    codebuf_emit(c, 0xE9);
    emit32(c, rel);
}

/* je rel32 — 0F 84 + 4 bytes */
void x86_je_rel32(CodeBuf *c, int32_t rel) {
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0x84);
    emit32(c, rel);
}

/* jne rel32 — 0F 85 + 4 bytes */
void x86_jne_rel32(CodeBuf *c, int32_t rel) {
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0x85);
    emit32(c, rel);
}

/* jge rel32 — 0F 8D + 4 bytes */
void x86_jge_rel32(CodeBuf *c, int32_t rel) {
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0x8D);
    emit32(c, rel);
}

/* ------------------------------------------------------------------ */
/*  Misc                                                               */
/* ------------------------------------------------------------------ */

/* leave — C9 */
void x86_leave(CodeBuf *c) {
    codebuf_emit(c, 0xC9);
}

/* ret — C3 */
void x86_ret(CodeBuf *c) {
    codebuf_emit(c, 0xC3);
}

/* syscall — 0F 05 */
void x86_syscall(CodeBuf *c) {
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0x05);
}

/* btc reg, imm8 — REX.W 0F BA /7 ib */
void x86_btc_reg_imm(CodeBuf *c, int reg, uint8_t bit) {
    emit_rex_w(c, 0, reg);
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0xBA);
    emit_modrm_rr(c, 7, reg);
    codebuf_emit(c, bit);
}

/* ------------------------------------------------------------------ */
/*  SSE2 scalar double instructions                                    */
/* ------------------------------------------------------------------ */

/*
 * SSE2 memory-operand encoding helper.
 * The XMM instructions use the same ModR/M encoding as GPR instructions,
 * with the xmm register number (0-7) in the reg field.
 */

/* movsd xmm, [base + disp32] — F2 0F 10 /r */
void x86_movsd_xmm_mem(CodeBuf *c, int xmm, int base, int32_t disp) {
    codebuf_emit(c, 0xF2);
    /* Need REX if base is extended register (R8-R15) */
    if (is_ext(base))
        codebuf_emit(c, rex(0, 0, 0, 1));
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0x10);
    emit_modrm_mem(c, xmm, base, disp);
}

/* movsd [base + disp32], xmm — F2 0F 11 /r */
void x86_movsd_mem_xmm(CodeBuf *c, int base, int32_t disp, int xmm) {
    codebuf_emit(c, 0xF2);
    if (is_ext(base))
        codebuf_emit(c, rex(0, 0, 0, 1));
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0x11);
    emit_modrm_mem(c, xmm, base, disp);
}

/* addsd xmm, [base + disp32] — F2 0F 58 /r */
void x86_addsd(CodeBuf *c, int dst_xmm, int base, int32_t disp) {
    codebuf_emit(c, 0xF2);
    if (is_ext(base))
        codebuf_emit(c, rex(0, 0, 0, 1));
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0x58);
    emit_modrm_mem(c, dst_xmm, base, disp);
}

/* subsd xmm, [base + disp32] — F2 0F 5C /r */
void x86_subsd(CodeBuf *c, int dst_xmm, int base, int32_t disp) {
    codebuf_emit(c, 0xF2);
    if (is_ext(base))
        codebuf_emit(c, rex(0, 0, 0, 1));
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0x5C);
    emit_modrm_mem(c, dst_xmm, base, disp);
}

/* mulsd xmm, [base + disp32] — F2 0F 59 /r */
void x86_mulsd(CodeBuf *c, int dst_xmm, int base, int32_t disp) {
    codebuf_emit(c, 0xF2);
    if (is_ext(base))
        codebuf_emit(c, rex(0, 0, 0, 1));
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0x59);
    emit_modrm_mem(c, dst_xmm, base, disp);
}

/* divsd xmm, [base + disp32] — F2 0F 5E /r */
void x86_divsd(CodeBuf *c, int dst_xmm, int base, int32_t disp) {
    codebuf_emit(c, 0xF2);
    if (is_ext(base))
        codebuf_emit(c, rex(0, 0, 0, 1));
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0x5E);
    emit_modrm_mem(c, dst_xmm, base, disp);
}

/* ucomisd xmm, [base + disp32] — 66 0F 2E /r */
void x86_ucomisd(CodeBuf *c, int xmm1, int base, int32_t disp) {
    codebuf_emit(c, 0x66);
    if (is_ext(base))
        codebuf_emit(c, rex(0, 0, 0, 1));
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0x2E);
    emit_modrm_mem(c, xmm1, base, disp);
}

/* cvttsd2si gpr, xmm — F2 REX.W 0F 2C /r (mod=11) */
void x86_cvttsd2si(CodeBuf *c, int gpr, int xmm) {
    codebuf_emit(c, 0xF2);
    codebuf_emit(c, rex(1, is_ext(gpr), 0, is_ext(xmm)));
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0x2C);
    emit_modrm_rr(c, gpr, xmm);
}

/* cvtsi2sd xmm, gpr — F2 REX.W 0F 2A /r (mod=11) */
void x86_cvtsi2sd(CodeBuf *c, int xmm, int gpr) {
    codebuf_emit(c, 0xF2);
    codebuf_emit(c, rex(1, is_ext(xmm), 0, is_ext(gpr)));
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0x2A);
    emit_modrm_rr(c, xmm, gpr);
}

/* sqrtsd xmm, [base + disp32] — F2 0F 51 /r */
void x86_sqrtsd(CodeBuf *c, int dst_xmm, int base, int32_t disp) {
    codebuf_emit(c, 0xF2);
    if (is_ext(base))
        codebuf_emit(c, rex(0, 0, 0, 1));
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0x51);
    emit_modrm_mem(c, dst_xmm, base, disp);
}

/* roundsd xmm, [base + disp32], mode — 66 0F 3A 0B /r ib */
/* mode=0x09 for floor (round toward -inf), mode=0x0A for ceil (round toward +inf) */
void x86_roundsd(CodeBuf *c, int dst_xmm, int base, int32_t disp, uint8_t mode) {
    codebuf_emit(c, 0x66);
    if (is_ext(base))
        codebuf_emit(c, rex(0, 0, 0, 1));
    codebuf_emit(c, 0x0F);
    codebuf_emit(c, 0x3A);
    codebuf_emit(c, 0x0B);
    emit_modrm_mem(c, dst_xmm, base, disp);
    codebuf_emit(c, mode);
}

/* fld qword [base + disp32] — DD /0 */
void x86_fld_mem(CodeBuf *c, int base, int32_t disp) {
    if (is_ext(base))
        codebuf_emit(c, rex(0, 0, 0, 1));
    codebuf_emit(c, 0xDD);
    emit_modrm_mem(c, 0, base, disp);
}

/* fstp qword [base + disp32] — DD /3 */
void x86_fstp_mem(CodeBuf *c, int base, int32_t disp) {
    if (is_ext(base))
        codebuf_emit(c, rex(0, 0, 0, 1));
    codebuf_emit(c, 0xDD);
    emit_modrm_mem(c, 3, base, disp);
}

/* fsin — D9 FE */
void x86_fsin(CodeBuf *c) {
    codebuf_emit(c, 0xD9);
    codebuf_emit(c, 0xFE);
}

/* fcos — D9 FF */
void x86_fcos(CodeBuf *c) {
    codebuf_emit(c, 0xD9);
    codebuf_emit(c, 0xFF);
}
