/* x86-64 instructions as bytes: see x64_emit.h. C89. */

#include "x64_emit.h"

void x64_byte(struct x64_buf *buf, unsigned int byte)
{
   if (buf->x64_size < buf->x64_room)
      buf->x64_code[buf->x64_size] = (uint8_t)byte;
   buf->x64_size++;
}

void x64_u32(struct x64_buf *buf, uint32_t word)
{
   x64_byte(buf, word & 0xFF);
   x64_byte(buf, (word >> 8) & 0xFF);
   x64_byte(buf, (word >> 16) & 0xFF);
   x64_byte(buf, word >> 24);
}

void x64_put_u32(struct x64_buf *buf, size_t at, uint32_t word)
{
   int i;
   for (i = 0; i < 4; i++, at++)
      if (at < buf->x64_room)
         buf->x64_code[at] = (uint8_t)(word >> (i * 8));
}

/* Prefixes and opcode. low: the register whose fourth bit is REX.B */
static void x64_head(struct x64_buf *buf, uint32_t op, unsigned int width, int reg, int index, int low, int byte_rm)
{
   unsigned int rex = 0;

   if (width & X64_H)
      x64_byte(buf, 0x66);
   if (op >> 16)
      x64_byte(buf, op >> 16);
   if (width & X64_W)
      rex |= 0x48;
   if (reg & 8)
      rex |= 0x44;
   if (index > 0 && (index & 8))
      rex |= 0x42;
   if (low > 0 && (low & 8))
      rex |= 0x41;
   /* SPL, BPL, SIL and DIL, not AH to BH */
   if ((width & X64_B) && ((reg & 15) >= 4 || (byte_rm && low >= 4)))
      rex |= 0x40;
   if (rex)
      x64_byte(buf, rex);
   if (op & 0x0F00)
   {
      x64_byte(buf, 0x0F);
      if ((op & 0x0F00) != X64_0F)
         x64_byte(buf, (op & 0x0F00) == X64_0F38 ? 0x38 : 0x3A);
   }
   x64_byte(buf, op & 0xFF);
}

void x64_rr(struct x64_buf *buf, uint32_t op, unsigned int width, int reg, int rm)
{
   x64_head(buf, op, width, reg, 0, rm, 1);
   x64_byte(buf, 0xC0u | ((unsigned int)(reg & 7) << 3) | (unsigned int)(rm & 7));
}

/* What says where the memory is, with r in the middle of it */
/* (large: no distance is written as one byte) */
static void x64_where(struct x64_buf *buf, int reg, const struct x64_mem *mem, int large)
{
   const unsigned int r = (unsigned int)(reg & 7) << 3;
   const int base  = mem->x64_base;
   const int index = mem->x64_index;
   unsigned int mod;

   if (base == X64_RIP)
   {
      x64_byte(buf, r | 5);
      x64_u32(buf, (uint32_t)mem->x64_disp);
      return;
   }
   if (base < 0)
   {
      /* disp32, by way of an index that can be none: without it the
       * address would be of the instruction */
      x64_byte(buf, r | 4);
      x64_byte(buf, ((unsigned int)mem->x64_scale << 6) | ((unsigned int)(index < 0 ? 4 : index & 7) << 3) | 5);
      x64_u32(buf, (uint32_t)mem->x64_disp);
      return;
   }

   if (!mem->x64_disp && (base & 7) != 5)
      mod = 0;
   else if (!large && mem->x64_disp >= -128 && mem->x64_disp <= 127)
      mod = 0x40;
   else
      mod = 0x80;

   if (index >= 0 || (base & 7) == 4)
   {
      x64_byte(buf, mod | r | 4);
      x64_byte(buf, ((unsigned int)mem->x64_scale << 6) | ((unsigned int)(index < 0 ? 4 : index & 7) << 3) | (unsigned int)(base & 7));
   }
   else
      x64_byte(buf, mod | r | (unsigned int)(base & 7));

   if (mod == 0x40)
      x64_byte(buf, (unsigned int)mem->x64_disp & 0xFF);
   else if (mod == 0x80)
      x64_u32(buf, (uint32_t)mem->x64_disp);
}

void x64_rm(struct x64_buf *buf, uint32_t op, unsigned int width, int reg, const struct x64_mem *mem)
{
   x64_head(buf, op, width, reg, mem->x64_index, mem->x64_base, 0);
   x64_where(buf, reg, mem, 0);
}

static void x64_vex(struct x64_buf *buf, uint32_t op, unsigned int width, int reg, int third, int index, int low)
{
   const uint32_t prefix = op >> 16;
   const unsigned int pp   = prefix == 0x66 ? 1 : prefix == 0xF3 ? 2 : prefix == 0xF2 ? 3 : 0;
   const unsigned int last = ((unsigned int)(~(third < 0 ? 0 : third) & 15) << 3) | ((width & X64_L) ? 4u : 0) | pp;
   const unsigned int r = (reg & 8) ? 0 : 0x80u;
   const unsigned int i = index > 0 && (index & 8) ? 0 : 0x40u;
   const unsigned int b = low > 0 && (low & 8) ? 0 : 0x20u;

   if (width & X64_EVEX)
   {
      /* (each has a bit more. That of rm is where an index has its own) */
      x64_byte(buf, 0x62);
      x64_byte(buf, r | i | b | ((reg & 16) ? 0 : 0x10u) | ((op >> 8) & 0x0F));
      x64_byte(buf, ((width & X64_W) ? 0x80u : 0) | ((unsigned int)(~(third < 0 ? 0 : third) & 15) << 3) | 4u | pp);
      x64_byte(buf, ((width & X64_LL) ? 0x40u : (width & X64_L) ? 0x20u : 0) | (third >= 16 ? 0 : 8u) | ((width & X64_K1) ? 1u : 0));
      x64_byte(buf, op & 0xFF);
      return;
   }

   if (i && b && !(width & X64_W) && (op & 0x0F00) == X64_0F)
   {
      x64_byte(buf, 0xC5);
      x64_byte(buf, r | last);
   }
   else
   {
      x64_byte(buf, 0xC4);
      x64_byte(buf, r | i | b | ((op >> 8) & 0x0F));
      x64_byte(buf, ((width & X64_W) ? 0x80u : 0) | last);
   }
   x64_byte(buf, op & 0xFF);
}

void x64_vex_rr(struct x64_buf *buf, uint32_t op, unsigned int width, int reg, int third, int rm)
{
   x64_vex(buf, op, width, reg, third, (rm & 16) ? 8 : 0, rm);
   x64_byte(buf, 0xC0u | ((unsigned int)(reg & 7) << 3) | (unsigned int)(rm & 7));
}

void x64_vex_rm(struct x64_buf *buf, uint32_t op, unsigned int width, int reg, int third, const struct x64_mem *mem)
{
   if (mem->x64_base == X64_XMM)
   {
      x64_vex_rr(buf, op, width, reg, third, (int)mem->x64_disp);
      return;
   }
   x64_vex(buf, op, width, reg, third, mem->x64_index, mem->x64_base);
   /* (EVEX counts one byte of distance in vectors) */
   x64_where(buf, reg, mem, (width & X64_EVEX) != 0);
}

void x64_mov_imm(struct x64_buf *buf, int reg, uint64_t number)
{
   if (number >> 32 == 0)
   {
      if (reg & 8)
         x64_byte(buf, 0x41);
      x64_byte(buf, 0xB8u | (unsigned int)(reg & 7));
      x64_u32(buf, (uint32_t)number);
   }
   else if (number >= (uint64_t)0 - ((uint64_t)1 << 31))
   {
      x64_rr(buf, 0xC7, X64_W, 0, reg);
      x64_u32(buf, (uint32_t)number);
   }
   else
   {
      x64_byte(buf, (reg & 8) ? 0x49 : 0x48);
      x64_byte(buf, 0xB8u | (unsigned int)(reg & 7));
      x64_u32(buf, (uint32_t)number);
      x64_u32(buf, (uint32_t)(number >> 32));
   }
}
