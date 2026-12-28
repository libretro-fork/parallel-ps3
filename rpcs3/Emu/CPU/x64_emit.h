/* x86-64 instructions as bytes: what the code generator (cg_x64.c) writes.
 * C89. */

#ifndef X64_EMIT_H
#define X64_EMIT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum x64_reg
{
   X64_XMM  = -3,          /* as a base: the vector register x64_disp, no memory */
   X64_RIP  = -2,          /* as a base: what follows the instruction */
   X64_NONE = -1,
   X64_RAX, X64_RCX, X64_RDX, X64_RBX, X64_RSP, X64_RBP, X64_RSI, X64_RDI,
   X64_R8,  X64_R9,  X64_R10, X64_R11, X64_R12, X64_R13, X64_R14, X64_R15
};

/* An opcode: its byte, the map it is in and the prefix that is part of it */
#define X64_0F     0x0100u
#define X64_0F38   0x0200u
#define X64_0F3A   0x0300u
#define X64_P66  0x660000u
#define X64_PF2  0xF20000u
#define X64_PF3  0xF30000u

/* How wide: 32 bits when none is given */
#define X64_W      1u    /* 64 bits */
#define X64_H      2u    /* 16 bits */
#define X64_B      4u    /* a register operand is one byte */
#define X64_L      8u    /* 256 bits: of VEX instructions */
#define X64_LL     16u   /* 512 bits, */
#define X64_EVEX   32u   /* and what a VEX instruction is an EVEX one with: its
                          * vector registers can be any of 32 */
#define X64_K1     64u   /* of that: only where K1 has a bit */

struct x64_buf
{
   uint8_t *x64_code;
   size_t   x64_size;
   size_t   x64_room;    /* what does not fit is counted and not written */
};

/* base + (index << scale) + disp; either register can be X64_NONE */
struct x64_mem
{
   int     x64_base;
   int     x64_index;    /* not RSP */
   int     x64_scale;
   int32_t x64_disp;
};

void x64_byte(struct x64_buf *buf, unsigned int byte);
void x64_u32(struct x64_buf *buf, uint32_t word);
void x64_put_u32(struct x64_buf *buf, size_t at, uint32_t word);

/* op reg, rm: reg can be the digit of an opcode that has one */
void x64_rr(struct x64_buf *buf, uint32_t op, unsigned int width, int reg, int rm);

/* op reg, [mem] */
void x64_rm(struct x64_buf *buf, uint32_t op, unsigned int width, int reg, const struct x64_mem *mem);

/* A VEX instruction: op reg, third, rm; third can be X64_NONE, and memory
 * X64_XMM */
void x64_vex_rr(struct x64_buf *buf, uint32_t op, unsigned int width, int reg, int third, int rm);
void x64_vex_rm(struct x64_buf *buf, uint32_t op, unsigned int width, int reg, int third, const struct x64_mem *mem);

/* The number to a register, the shortest way that leaves the flags alone */
void x64_mov_imm(struct x64_buf *buf, int reg, uint64_t number);

#ifdef __cplusplus
}
#endif

#endif
