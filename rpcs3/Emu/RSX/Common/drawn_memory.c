/* What was drawn, back into the console's memory: see drawn_memory.h. C89. */

#include "drawn_memory.h"

#include <string.h>

uint32_t rsx_drawn_texel_size(int texel)
{
   switch (texel)
   {
      case RSX_DRAWN_BYTES1: return 1;
      case RSX_DRAWN_Z24S8:
      case RSX_DRAWN_Z24FS8:
      case RSX_DRAWN_WORD1:  return 4;
      case RSX_DRAWN_HALF4:  return 8;
      case RSX_DRAWN_WORD4:  return 16;
      default:               return 2;
   }
}

#define DRAWN_SWAP16(v) ((uint16_t)(((v) << 8) | ((v) >> 8)))
#define DRAWN_SWAP32(v) (((v) << 24) | (((v) & 0xFF00u) << 8) | (((v) >> 8) & 0xFF00u) | ((v) >> 24))

static void drawn_row_swap16(uint16_t *to, const uint16_t *from, uint32_t count)
{
   uint32_t i;
   for (i = 0; i < count; i++)
   {
      const uint16_t v = from[i];
      to[i] = DRAWN_SWAP16(v);
   }
}

static void drawn_row_swap32(uint32_t *to, const uint32_t *from, uint32_t count)
{
   uint32_t i;
   for (i = 0; i < count; i++)
   {
      const uint32_t v = from[i];
      to[i] = DRAWN_SWAP32(v);
   }
}

/* 8 bits a channel to 5 or 6, the nearest */
static uint16_t drawn_r5g6b5(uint32_t v)
{
   const uint32_t r = (((v >> 16) & 0xFF) * 31 + 127) / 255;
   const uint32_t g = (((v >> 8) & 0xFF) * 63 + 127) / 255;
   const uint32_t b = ((v & 0xFF) * 31 + 127) / 255;
   return (uint16_t)((r << 11) | (g << 5) | b);
}

static uint16_t drawn_x1r5g5b5(uint32_t v)
{
   const uint32_t r = (((v >> 16) & 0xFF) * 31 + 127) / 255;
   const uint32_t g = (((v >> 8) & 0xFF) * 31 + 127) / 255;
   const uint32_t b = ((v & 0xFF) * 31 + 127) / 255;
   return (uint16_t)((v >> 31 << 15) | (r << 10) | (g << 5) | b);
}

/* 24 bits of depth as the highest 24 of a float with no sign, which is 1.0
 * at the most */
static uint32_t drawn_z24f(uint32_t depth)
{
   union { float number; uint32_t bits; } value;
   value.number = (float)depth / 16777215.0f;
   return value.bits >> 7;
}

/* The same as four bits of exponent, from 2 to the -7 on, over twelve. What
 * is less is nothing */
static uint16_t drawn_z16f(uint32_t depth)
{
   union { float number; uint32_t bits; } value;
   value.number = (float)depth / 16777215.0f;
   return (uint16_t)(value.bits < 120u << 23 ? 0 : (value.bits - (120u << 23)) >> 11);
}

static float drawn_number_z16f(uint32_t depth)
{
   union { float number; uint32_t bits; } value;
   value.bits = depth ? (depth << 11) + (120u << 23) : 0;
   return value.number < 1.0f ? value.number : 1.0f;
}

static void drawn_row_depth(void *to, const uint32_t *from, const uint8_t *stencil, uint32_t width, int texel)
{
   uint32_t i;
   if (texel == RSX_DRAWN_Z16)
      for (i = 0; i < width; i++)
      {
         /* the nearest of 16 bits, which is what was drawn */
         const uint16_t z = (uint16_t)(((uint64_t)(from[i] & 0xFFFFFFu) * 0xFFFFu + 0x7FFFFFu) / 0xFFFFFFu);
         ((uint16_t*)to)[i] = DRAWN_SWAP16(z);
      }
   else if (texel == RSX_DRAWN_Z16F)
      for (i = 0; i < width; i++)
      {
         const uint16_t z = drawn_z16f(from[i] & 0xFFFFFFu);
         ((uint16_t*)to)[i] = DRAWN_SWAP16(z);
      }
   else
      for (i = 0; i < width; i++)
      {
         const uint32_t depth = from[i] & 0xFFFFFFu;
         const uint32_t v     = ((texel == RSX_DRAWN_Z24FS8 ? drawn_z24f(depth) : depth) << 8)
            | (stencil ? stencil[i] : from[i] >> 24);
         ((uint32_t*)to)[i] = DRAWN_SWAP32(v);
      }
}

/* A row whose texels are the picture's, one for one */
static void drawn_row(void *to, const void *from, const uint8_t *stencil, uint32_t width, int texel)
{
   uint32_t i;
   switch (texel)
   {
      case RSX_DRAWN_BYTES1:
         memcpy(to, from, width);
         break;
      case RSX_DRAWN_HALF1:
         drawn_row_swap16((uint16_t*)to, (const uint16_t*)from, width);
         break;
      case RSX_DRAWN_HALF4:
         drawn_row_swap16((uint16_t*)to, (const uint16_t*)from, width * 4);
         break;
      case RSX_DRAWN_WORD1:
         drawn_row_swap32((uint32_t*)to, (const uint32_t*)from, width);
         break;
      case RSX_DRAWN_WORD4:
         drawn_row_swap32((uint32_t*)to, (const uint32_t*)from, width * 4);
         break;
      case RSX_DRAWN_Z24S8:
      case RSX_DRAWN_Z24FS8:
      case RSX_DRAWN_Z16:
      case RSX_DRAWN_Z16F:
         drawn_row_depth(to, (const uint32_t*)from, stencil, width, texel);
         break;
      default:
         for (i = 0; i < width; i++)
         {
            const uint32_t v = ((const uint32_t*)from)[i];
            const uint16_t c = texel == RSX_DRAWN_R5G6B5 ? drawn_r5g6b5(v) : drawn_x1r5g5b5(v);
            ((uint16_t*)to)[i] = DRAWN_SWAP16(c);
         }
         break;
   }
}

uint32_t rsx_drawn_texel_host(int texel)
{
   return texel >= RSX_DRAWN_R5G6B5 ? 4 : rsx_drawn_texel_size(texel);
}

/* Each channel's upper bits again below it */
static uint32_t drawn_from_r5g6b5(uint32_t v)
{
   const uint32_t r = v >> 11, g = (v >> 5) & 63, b = v & 31;
   return 0xFF000000u | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
}

static uint32_t drawn_from_x1r5g5b5(uint32_t v)
{
   const uint32_t r = (v >> 10) & 31, g = (v >> 5) & 31, b = v & 31;
   return ((v >> 15) ? 0xFF000000u : 0) | (((r << 3) | (r >> 2)) << 16) | (((g << 3) | (g >> 2)) << 8) | ((b << 3) | (b >> 2));
}

static uint32_t drawn_from_z24f(uint32_t depth)
{
   union { float number; uint32_t bits; } value;
   value.bits = depth << 7;
   /* (more than 1.0, or no number, is all there is) */
   return !(value.number < 1.0f) ? 0xFFFFFFu : (uint32_t)((double)value.number * 16777215.0 + 0.5);
}

void rsx_drawn_z24f_words(uint32_t *to, const uint32_t *from, size_t count)
{
   size_t i;
   for (i = 0; i < count; i++)
   {
      const uint32_t v = from[i];
      to[i] = (v << 24) | drawn_from_z24f(v >> 8);
   }
}

void rsx_drawn_z16f_words(uint16_t *to, const uint16_t *from, size_t count)
{
   size_t i;
   for (i = 0; i < count; i++)
      to[i] = (uint16_t)(drawn_number_z16f(from[i]) * 65535.0f + 0.5f);
}

/* The steps are what the compiler knows where they are a texel's */
#define DRAWN_FROM(type, unit, from_expr) \
   do { \
      const uint8_t *at = (const uint8_t*)memory; \
      if (step == (unit)) \
         for (i = 0; i < width; i++, at += (unit)) \
         { const type v = *(const type*)at; ((uint32_t*)to)[i] = (from_expr); } \
      else \
         for (i = 0; i < width; i++, at += step) \
         { const type v = *(const type*)at; ((uint32_t*)to)[i] = (from_expr); } \
   } while (0)

void rsx_drawn_from_memory(void *to, const void *memory, uint32_t step, uint32_t width, int texel)
{
   const uint32_t size = rsx_drawn_texel_size(texel);
   uint32_t i;

   switch (texel)
   {
      case RSX_DRAWN_WORD1:
      case RSX_DRAWN_Z24S8:
         DRAWN_FROM(uint32_t, 4, DRAWN_SWAP32(v));
         return;
      case RSX_DRAWN_Z24FS8:
         DRAWN_FROM(uint32_t, 4, drawn_from_z24f(DRAWN_SWAP32(v) >> 8) << 8 | v >> 24);
         return;
      case RSX_DRAWN_Z16:
         DRAWN_FROM(uint16_t, 2, (uint32_t)(((uint64_t)DRAWN_SWAP16(v) * 0xFFFFFFu + 0x7FFFu) / 0xFFFFu) << 8);
         return;
      case RSX_DRAWN_Z16F:
         DRAWN_FROM(uint16_t, 2, (uint32_t)((double)drawn_number_z16f(DRAWN_SWAP16(v)) * 16777215.0 + 0.5) << 8);
         return;
      case RSX_DRAWN_R5G6B5:
         DRAWN_FROM(uint16_t, 2, drawn_from_r5g6b5(DRAWN_SWAP16(v)));
         return;
      case RSX_DRAWN_X1R5G5B5:
         DRAWN_FROM(uint16_t, 2, drawn_from_x1r5g5b5(DRAWN_SWAP16(v)));
         return;
      default:
         break;
   }

   /* What stays as it is, but for the order of the bytes */
   if (step == size)
      drawn_row(to, memory, NULL, width, texel);
   else
      for (i = 0; i < width; i++)
         drawn_row((uint8_t*)to + (size_t)i * size, (const uint8_t*)memory + (size_t)i * step, NULL, 1, texel);
}

/* The middle of the at-th of of, as one of scaled */
static uint32_t drawn_at(uint32_t at, uint32_t of, uint32_t scaled)
{
   return (uint32_t)(((uint64_t)at * 2 + 1) * scaled / ((uint64_t)of * 2));
}

void rsx_drawn_to_memory(void *memory, uint32_t pitch, const struct rsx_drawn_picture *p)
{
   const uint32_t size   = rsx_drawn_texel_size(p->picture_texel);
   /* of the GPU's */
   const uint32_t from   = p->picture_texel >= RSX_DRAWN_R5G6B5 ? 4 : size;
   const int      plain  = p->picture_scaled_width == p->picture_width && p->picture_across == 1;
   const uint32_t bytes  = p->picture_width * p->picture_across * size;
   uint8_t       *row    = (uint8_t*)memory;
   uint32_t y, x, k;

   for (y = 0; y < p->picture_height; y++)
   {
      const uint32_t line    = p->picture_scaled_height == p->picture_height ? y
         : drawn_at(y, p->picture_height, p->picture_scaled_height);
      const uint8_t *texels  = (const uint8_t*)p->picture_texels + p->picture_row_pitch * line;
      const uint8_t *stencil = p->picture_stencil ? (const uint8_t*)p->picture_stencil + p->picture_stencil_pitch * line : NULL;
      uint8_t *first = row;

      if (plain)
         drawn_row(row, texels, stencil, p->picture_width, p->picture_texel);
      else
         for (x = 0; x < p->picture_width; x++)
         {
            const uint32_t at = p->picture_scaled_width == p->picture_width ? x
               : drawn_at(x, p->picture_width, p->picture_scaled_width);
            for (k = 0; k < p->picture_across; k++)
               drawn_row(row + (x * p->picture_across + k) * size, texels + (size_t)at * from, stencil ? stencil + at : NULL, 1, p->picture_texel);
         }
      row += pitch;
      for (k = 1; k < p->picture_down; k++, row += pitch)
         memcpy(row, first, bytes);
   }
}

static int drawn_reads_find(const struct rsx_drawn_reads *reads, uint32_t address)
{
   int i;
   for (i = 0; i < RSX_DRAWN_READS; i++)
      if (reads->reads_of[i].read_address == address)
         return i;
   return -1;
}

unsigned rsx_drawn_reads_asked(struct rsx_drawn_reads *reads, uint32_t address)
{
   int at = drawn_reads_find(reads, address);
   struct rsx_drawn_read *read;

   if (at < 0)
   {
      unsigned i;
      at = 0;
      for (i = 0; i < RSX_DRAWN_READS; i++)
      {
         read = &reads->reads_of[i];
         if (!read->read_address)
         {
            at = (int)i;
            break;
         }
         if (reads->reads_clock - read->read_used > reads->reads_clock - reads->reads_of[at].read_used)
            at = (int)i;
      }
      read = &reads->reads_of[at];
      if (!read->read_address)
         reads->reads_count++;
      read->read_address = address;
      read->read_ahead   = 0;
   }
   read              = &reads->reads_of[at];
   read->read_used   = ++reads->reads_clock;
   read->read_asking = 0;
   return (unsigned)at;
}

int rsx_drawn_reads_drawn(struct rsx_drawn_reads *reads, uint32_t address, int *ahead)
{
   struct rsx_drawn_read *read;
   int at;

   *ahead = 0;
   if (!reads->reads_count || !address || (at = drawn_reads_find(reads, address)) < 0)
      return -1;
   read = &reads->reads_of[at];
   if (read->read_asking)
   {
      /* it was drawn again, and the last was not looked at */
      memset(read, 0, sizeof(*read));
      reads->reads_count--;
      return -1;
   }
   read->read_used = ++reads->reads_clock;
   if (++read->read_ahead % RSX_DRAWN_READS_ASK == 0)
      read->read_asking = 1;
   else
      *ahead = 1;
   return at;
}

static float drawn_half(uint32_t half)
{
   union { uint32_t word; float value; } v;
   const uint32_t sign = (half & 0x8000u) << 16;
   const uint32_t bits = half & 0x7FFFu;

   if (bits >= 0x7C00u)
      v.word = sign | 0x7F800000u | (bits & 0x3FFu) << 13;
   else if (bits >= 0x400u)
      v.word = sign | ((bits << 13) + (112u << 23));
   else
   {
      v.value = (float)bits / 16777216.0f;
      v.word |= sign;
   }

   return v.value;
}

int rsx_drawn_cleared(float *colour, uint32_t word, int texel)
{
   union { uint32_t word; float value; } v;
   const uint32_t high = word >> 16;
   const uint32_t low  = word & 0xFFFFu;

   v.word    = word;
   colour[0] = colour[1] = colour[2] = colour[3] = 0.0f;

   switch (texel)
   {
      case RSX_DRAWN_WORD1:
         colour[0] = v.value;
         return 1;
      case RSX_DRAWN_WORD4:
         colour[0] = colour[1] = colour[2] = colour[3] = v.value;
         return 1;
      case RSX_DRAWN_HALF4:
         colour[0] = colour[2] = drawn_half(high);
         colour[1] = colour[3] = drawn_half(low);
         return 1;
      case RSX_DRAWN_HALF1:
         if (high != low)
            return 0;
         colour[0] = (float)(low & 0xFFu) / 255.0f;
         colour[1] = (float)(low >> 8) / 255.0f;
         return 1;
      case RSX_DRAWN_BYTES1:
         if (word != (word & 0xFFu) * 0x01010101u)
            return 0;
         colour[0] = (float)(word & 0xFFu) / 255.0f;
         return 1;
      default:
         return 0;
   }
}
