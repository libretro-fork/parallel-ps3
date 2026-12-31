/* What ARM64 instructions are encoded as: those cg_a64.c uses. A register is
 * 0 to 31; 31 is one that is always 0, or the stack for an ADD or SUB with a
 * number and for an address. C89. */

#ifndef A64_EMIT_H
#define A64_EMIT_H

#include <stddef.h>
#include <stdint.h>

struct a64_buf
{
   uint8_t *a64_code;
   size_t   a64_size;        /* also what there was no room for */
   size_t   a64_room;
};

enum a64_cond
{
   A64_EQ, A64_NE, A64_HS, A64_LO, A64_MI, A64_PL, A64_VS, A64_VC, A64_HI, A64_LS, A64_GE, A64_LT, A64_GT, A64_LE
};

#define A64_ZERO 31u
#define A64_SP   31u
#define A64_X    0x80000000u    /* 64 bits and not 32, for most */

/* d, n and m; m can be moved to the left by a number at bit 10 */
#define A64_ADD   0x0B000000u
#define A64_SUB   0x4B000000u
#define A64_SUBS  0x6B000000u
#define A64_AND   0x0A000000u
#define A64_BIC   0x0A200000u
#define A64_ORR   0x2A000000u
#define A64_ORN   0x2A200000u
#define A64_EOR   0x4A000000u
#define A64_ANDS  0x6A000000u
#define A64_MUL   0x1B007C00u
#define A64_UMULH 0x9BC07C00u
#define A64_UDIV  0x1AC00800u
#define A64_SDIV  0x1AC00C00u
#define A64_LSLV  0x1AC02000u
#define A64_LSRV  0x1AC02400u
#define A64_ASRV  0x1AC02800u
#define A64_RORV  0x1AC02C00u
#define A64_EXTR  0x13800000u   /* n and m in a row, from a bit of m on: that at 10; 64 bits: and bit 22 */
#define A64_EON   0x4A200000u
#define A64_MADD  0x1B000000u   /* what is added at 10; */
#define A64_FROM  0x00008000u   /* or what it is taken from */
#define A64_WIDER 0x00200000u   /* an ADD or SUB: m is as wide as at 13 */
#define A64_CSEL  0x1A800000u   /* (condition at bit 12) */
#define A64_CSINC 0x1A800400u
#define A64_CSINV 0x5A800000u

/* d and n */
#define A64_REV16 0x5AC00400u
#define A64_REV_W 0x5AC00800u
#define A64_REV_X 0xDAC00C00u
#define A64_CLZ   0x5AC01000u

/* With a number */
#define A64_ADD_N  0x11000000u  /* 12 bits at 10; bit 22: by 4096 */
#define A64_SUB_N  0x51000000u
#define A64_SUBS_N 0x71000000u
#define A64_ADDS_N 0x31000000u
#define A64_AND_N  0x12000000u  /* as a64_bitmask has it */
#define A64_ORR_N  0x32000000u
#define A64_EOR_N  0x52000000u
#define A64_ANDS_N 0x72000000u
#define A64_MOVN   0x12800000u  /* 16 bits at 5; which of them at 21 */
#define A64_MOVZ   0x52800000u
#define A64_MOVK   0x72800000u
#define A64_SBFM   0x13000000u  /* from at 16, to at 10; 64 bits: and bit 22 */
#define A64_UBFM   0x53000000u

#define A64_B     0x14000000u
#define A64_BL    0x94000000u
#define A64_B_IF  0x54000000u
#define A64_CBZ   0x34000000u
#define A64_CBNZ  0x35000000u
#define A64_BR    0xD61F0000u
#define A64_BLR   0xD63F0000u
#define A64_RET   0xD65F03C0u
#define A64_NOP   0xD503201Fu
#define A64_DMB   0xD5033BBFu
#define A64_ADR   0x10000000u

#define A64_LDAXR 0x085FFC00u   /* the size at bit 30 */
#define A64_STLXR 0x0800FC00u

/* Loads and stores: size at 30, how at 22; these are how they are addressed */
#define A64_AT_NUMBER 0x39000000u  /* 12 bits at 10, times the size */
#define A64_AT_NEAR   0x38000000u  /* 9 bits with a sign at 12 */
#define A64_AT_INDEX  0x38206800u  /* m; bit 12: times the size */
#define A64_AT_VECTOR 0x04000000u
#define A64_LITERAL   0x18000000u  /* 19 bits at 5; size at 30 */

/* Vectors, 128 bits: d, n and m; the size of each at 22 */
#define A64_V     0x4E200400u
#define A64_V_U   0x20000000u
#define A64_V3(u, op)    (A64_V | ((uint32_t)(u) << 29) | ((uint32_t)(op) << 11))
#define A64_V2(u, op)    (0x4E200800u | ((uint32_t)(u) << 29) | ((uint32_t)(op) << 12))
#define A64_VACROSS(u, op) (0x4E300800u | ((uint32_t)(u) << 29) | ((uint32_t)(op) << 12))
#define A64_VSIZE(s)     ((uint32_t)(s) << 22)
#define A64_VHALF 0x40000000u   /* without it: of the lower half, or to it */
#define A64_V_AND  0x4E201C00u
#define A64_V_BIC  0x4E601C00u
#define A64_V_ORR  0x4EA01C00u
#define A64_V_ORN  0x4EE01C00u
#define A64_V_EOR  0x6E201C00u
#define A64_V_BSL  0x6E601C00u  /* d ? n : m */
#define A64_V_BIT  0x6EA01C00u  /* m ? n : d */
#define A64_V_BIF  0x6EE01C00u  /* m ? d : n */
#define A64_V_NOT  0x6E205800u
#define A64_V_SSHR 0x4F000400u  /* the number at 16, twice the size less it */
#define A64_V_USHR 0x6F000400u
#define A64_V_SHL  0x4F005400u  /* the size and it */
#define A64_V_SXTL 0x0F00A400u
#define A64_V_ADDP 0x4E20BC00u
#define A64_V_SMULL 0x0E20C000u
#define A64_V_EXT  0x6E000000u  /* from which byte on at 11 */
#define A64_V_TBL  0x4E000000u  /* bit 13: of n and the one after it */
#define A64_V_UZP1 0x4E001800u
#define A64_V_UZP2 0x4E005800u
#define A64_V_TRN1 0x4E002800u
#define A64_V_TRN2 0x4E006800u
#define A64_V_ZIP1 0x4E003800u
#define A64_V_ZIP2 0x4E007800u
#define A64_V_DUP  0x4E000400u  /* A64_PART */
#define A64_V_DUPR 0x4E000C00u
#define A64_V_INSR 0x4E001C00u
#define A64_V_INS  0x6E000400u  /* and at 11 which byte of n */
#define A64_V_UMOV 0x0E003C00u
#define A64_V_ZERO 0x6F00E400u
#define A64_V_MOVI 0x4F000400u
#define A64_PART(size, which) (((((uint32_t)(which) << 1) | 1u) << (size)) << 16)

/* One number of floating point, bit 22: of 64 bits */
#define A64_FD     0x00400000u
#define A64_FMUL   0x1E200800u
#define A64_FDIV   0x1E201800u
#define A64_FADD   0x1E202800u
#define A64_FSUB   0x1E203800u
#define A64_FCMP   0x1E202000u
#define A64_FCSEL  0x1E200C00u
#define A64_FMADD  0x1F000000u  /* the one that is added at 10 */
#define A64_FSQRT  0x1E21C000u
#define A64_FRINTN 0x1E244000u
#define A64_FRINTP 0x1E24C000u
#define A64_FRINTM 0x1E254000u
#define A64_FRINTZ 0x1E25C000u
#define A64_FCVT_D 0x1E22C000u
#define A64_FCVT_S 0x1E624000u
#define A64_SCVTF  0x9E620000u
#define A64_FCVTZS 0x1E780000u
#define A64_FMOV_W_S 0x1E260000u
#define A64_FMOV_S_W 0x1E270000u
#define A64_FMOV_X_D 0x9E660000u
#define A64_FMOV_D_X 0x9E670000u

static void a64_put(struct a64_buf *b, uint32_t word)
{
   if (b->a64_size + 4 <= b->a64_room)
   {
      b->a64_code[b->a64_size]     = (uint8_t)word;
      b->a64_code[b->a64_size + 1] = (uint8_t)(word >> 8);
      b->a64_code[b->a64_size + 2] = (uint8_t)(word >> 16);
      b->a64_code[b->a64_size + 3] = (uint8_t)(word >> 24);
   }
   b->a64_size += 4;
}

/* More bits of an instruction that is there */
static void a64_more(struct a64_buf *b, size_t at, uint32_t bits)
{
   int i;
   if (at + 4 <= b->a64_room)
      for (i = 0; i < 4; i++)
         b->a64_code[at + (size_t)i] |= (uint8_t)(bits >> (i * 8));
}

static void a64_3(struct a64_buf *b, uint32_t op, unsigned int d, unsigned int n, unsigned int m)
{
   a64_put(b, op | m << 16 | n << 5 | d);
}

static void a64_2(struct a64_buf *b, uint32_t op, unsigned int d, unsigned int n)
{
   a64_put(b, op | n << 5 | d);
}

/* A number of an AND, ORR or EOR: ones in a row, turned around, and that as
 * often as it fits: where its bits go, or A64_NOT_ONE */
#define A64_NOT_ONE 1u
static uint32_t a64_bitmask(uint64_t n, int is_64)
{
   unsigned int size = 64, low = 0, ones = 0, around = 0;
   uint64_t mask;

   if (!is_64)
      n = (n & 0xFFFFFFFFu) | n << 32;
   if (!n || !~n)
      return A64_NOT_ONE;
   while (size > 2)
   {
      mask = ((uint64_t)1 << size / 2) - 1;
      if ((n & mask) != (n >> size / 2 & mask))
         break;
      size /= 2;
   }
   mask = ~(uint64_t)0 >> (64 - size);
   n   &= mask;
   if ((n & 1) && (n >> (size - 1) & 1))
   {
      /* (the zeros are in a row then) */
      n      = ~n & mask;
      around = 1;
   }
   while (!(n >> low & 1))
      low++;
   while (low + ones < size && (n >> (low + ones) & 1))
      ones++;
   if (n >> low != (((uint64_t)1 << (ones - 1)) << 1) - 1)
      return A64_NOT_ONE;
   if (around)
   {
      low += ones;
      ones = size - ones;
   }
   return (uint32_t)(size == 64) << 22 | ((size - low) & (size - 1)) << 16
      | ((0x3Fu & ~(size * 2 - 1)) | (ones - 1)) << 10;
}

#endif
