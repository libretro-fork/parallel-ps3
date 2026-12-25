/* Texels made into ones a GPU takes (texture_texels.h). C89. */

#include <string.h>

#include <formats/rdds.h>

#include "texture_texels.h"

#define TEXELS_SWAP16(v) ((uint16_t)(((v) << 8) | ((v) >> 8)))

/* 1, 4, 5 and 6 bits to 8 */
#define TEXELS_1(v) (((v) & 1) * 255)
#define TEXELS_4(v) (((v) & 15) * 17)
#define TEXELS_5(v) (((v) * 527 + 23) >> 6)
#define TEXELS_6(v) (((v) * 259 + 33) >> 6)
#define TEXELS_BGRA(b, g, r, a) ((uint32_t)(b) | ((uint32_t)(g) << 8) | ((uint32_t)(r) << 16) | ((uint32_t)(a) << 24))

/* As many of a row at a time */
#define TEXELS_PART 256u

/* A part of a row; from is in the console's byte order */
static void texels_part(void *to, const uint16_t *from, uint32_t count, enum rsx_texels_kind kind)
{
   uint32_t *t = (uint32_t*)to;
   uint32_t i;

#define TEXELS_EACH(b, g, r, a) \
   for (i = 0; i < count; i++) \
   { \
      const uint32_t v = TEXELS_SWAP16(from[i]); \
      t[i] = TEXELS_BGRA(b, g, r, a); \
   } \
   break

   switch (kind)
   {
      case RSX_TEXELS_R6G5B5_R5G6B5:
         {
            uint16_t *t16 = (uint16_t*)to;
            for (i = 0; i < count; i++)
            {
               const uint32_t v = TEXELS_SWAP16(from[i]);
               t16[i] = (uint16_t)((v & 0xF81F) | ((v & 0x3E0) << 1));
            }
         }
         break;
      case RSX_TEXELS_R5G6B5:
         TEXELS_EACH(TEXELS_5(v & 0x1F), TEXELS_6((v >> 5) & 0x3F), TEXELS_5(v >> 11), 255);
      case RSX_TEXELS_R6G5B5:
         TEXELS_EACH(TEXELS_5(v & 0x1F), TEXELS_5((v >> 5) & 0x1F), TEXELS_6(v >> 10), 255);
      case RSX_TEXELS_A4R4G4B4:
         /* (its channels where the 16-bit format it stands for has them:
          * the view puts them in their order) */
         TEXELS_EACH(TEXELS_4(v >> 4), TEXELS_4(v >> 8), TEXELS_4(v >> 12), TEXELS_4(v));
      case RSX_TEXELS_A1R5G5B5:
         TEXELS_EACH(TEXELS_5(v & 0x1F), TEXELS_5((v >> 5) & 0x1F), TEXELS_5((v >> 10) & 0x1F), TEXELS_1(v >> 15));
      case RSX_TEXELS_D1R5G5B5:
         TEXELS_EACH(TEXELS_5(v & 0x1F), TEXELS_5((v >> 5) & 0x1F), TEXELS_5((v >> 10) & 0x1F), 255);
      case RSX_TEXELS_R5G5B5A1:
         TEXELS_EACH(TEXELS_5((v >> 1) & 0x1F), TEXELS_5((v >> 6) & 0x1F), TEXELS_5(v >> 11), TEXELS_1(v));
   }
#undef TEXELS_EACH
}

/* The bits of x, y and z in turn for as long as the side has any, x's
 * lowest first */
static void texels_masks(const uint32_t *sides, uint32_t *masks)
{
   uint32_t i, bit, at = 0;

   masks[0] = masks[1] = masks[2] = 0;
   for (bit = 0; bit < 16; bit++)
      for (i = 0; i < 3; i++)
         if (((uint32_t)1 << bit) < sides[i])
            masks[i] |= (uint32_t)1 << at++;
}

/* The next place along a side */
#define TEXELS_NEXT(at, mask) (((at) - (mask)) & (mask))

static uint32_t texels_side(uint32_t side)
{
   uint32_t up = 1;
   while (up < side)
      up <<= 1;
   return up;
}

void rsx_texels_convert(const struct rsx_texture_texels *texels, enum rsx_texels_kind kind, int swizzled)
{
   const uint32_t size   = kind == RSX_TEXELS_R6G5B5_R5G6B5 ? 2 : 4;
   const uint32_t border = texels->texels_border;
   uint8_t *to           = (uint8_t*)texels->texels_to;
   uint32_t slice, row, col, i;

   if (!swizzled)
   {
      const uint8_t *from = (const uint8_t*)texels->texels_from;
      for (slice = 0; slice < texels->texels_depth; slice++)
      {
         from += texels->texels_from_pitch * border;
         for (row = 0; row < texels->texels_height; row++)
         {
            texels_part(to, (const uint16_t*)from + border, texels->texels_width, kind);
            from += texels->texels_from_pitch;
            to   += texels->texels_to_pitch;
         }
         from += texels->texels_from_pitch * border;
      }
   }
   else
   {
      const uint16_t *from = (const uint16_t*)texels->texels_from;
      uint32_t sides[3], masks[3], left = 0, top = 0, z = 0;
      uint16_t part[TEXELS_PART];

      sides[0] = texels_side(texels->texels_width + border * 2);
      sides[1] = texels_side(texels->texels_height + border * 2);
      sides[2] = texels_side(texels->texels_depth);
      texels_masks(sides, masks);
      for (i = 0; i < border; i++)
      {
         left = TEXELS_NEXT(left, masks[0]);
         top  = TEXELS_NEXT(top, masks[1]);
      }

      for (slice = 0; slice < texels->texels_depth; slice++, z = TEXELS_NEXT(z, masks[2]))
      {
         uint32_t y = top;
         for (row = 0; row < texels->texels_height; row++, y = TEXELS_NEXT(y, masks[1]))
         {
            const uint16_t *line = from + (y | z);
            uint32_t x = left;
            for (col = 0; col < texels->texels_width; col += i)
            {
               const uint32_t count = texels->texels_width - col < TEXELS_PART ? texels->texels_width - col : TEXELS_PART;
               for (i = 0; i < count; i++, x = TEXELS_NEXT(x, masks[0]))
                  part[i] = line[x];
               texels_part(to + (size_t)col * size, part, count, kind);
            }
            to += texels->texels_to_pitch;
         }
      }
   }
}

void rsx_texels_pairs(const struct rsx_texture_texels *texels, int blue_first)
{
   const uint32_t rows = texels->texels_height * texels->texels_depth;
   const uint8_t *from = (const uint8_t*)texels->texels_from;
   uint8_t *to         = (uint8_t*)texels->texels_to;
   uint32_t row, i;

   for (row = 0; row < rows; row++)
   {
      uint32_t *t = (uint32_t*)to;
      if (blue_first)
         for (i = 0; i < texels->texels_width; i++)
         {
            const uint8_t *f     = from + (size_t)i * 4;
            const uint32_t other = TEXELS_BGRA(f[0], f[2], 0, 255);
            t[i * 2]     = other | ((uint32_t)f[1] << 16);
            t[i * 2 + 1] = other | ((uint32_t)f[3] << 16);
         }
      else
         for (i = 0; i < texels->texels_width; i++)
         {
            const uint8_t *f     = from + (size_t)i * 4;
            const uint32_t other = TEXELS_BGRA(f[1], f[3], 0, 255);
            t[i * 2]     = other | ((uint32_t)f[0] << 16);
            t[i * 2 + 1] = other | ((uint32_t)f[2] << 16);
         }
      from += texels->texels_from_pitch;
      to   += texels->texels_to_pitch;
   }
}

/* Every step-th block of a run, or a run to every step-th place */
static void texels_apart(uint8_t *to, const uint8_t *from, uint32_t count, uint32_t bytes, size_t to_step, size_t from_step)
{
   uint32_t i;
   if (bytes == 8)
      for (i = 0; i < count; i++)
         memcpy(to + i * to_step, from + i * from_step, 8);
   else
      for (i = 0; i < count; i++)
         memcpy(to + i * to_step, from + i * from_step, 16);
}

void rsx_texels_volume_apart(const struct rsx_texture_texels *texels, uint32_t bytes)
{
   const size_t line = (size_t)texels->texels_width * bytes;
   uint8_t *to       = (uint8_t*)texels->texels_to;
   uint32_t slice, row;

   for (slice = 0; slice < texels->texels_depth; slice++)
   {
      /* four, or as many as are left at the end */
      const uint32_t first    = slice & ~3u;
      const uint32_t together = texels->texels_depth - first < 4 ? texels->texels_depth - first : 4;
      const uint8_t *from     = (const uint8_t*)texels->texels_from
         + line * texels->texels_height * first + (size_t)(slice - first) * bytes;
      for (row = 0; row < texels->texels_height; row++)
      {
         texels_apart(to, from, texels->texels_width, bytes, bytes, (size_t)together * bytes);
         from += line * together;
         to   += texels->texels_to_pitch;
      }
   }
}

void rsx_texels_volume_together(const struct rsx_texture_texels *texels, uint32_t bytes)
{
   const size_t line   = (size_t)texels->texels_width * bytes;
   const uint8_t *from = (const uint8_t*)texels->texels_from;
   uint32_t slice, row;

   for (slice = 0; slice < texels->texels_depth; slice++)
   {
      const uint32_t first    = slice & ~3u;
      const uint32_t together = texels->texels_depth - first < 4 ? texels->texels_depth - first : 4;
      uint8_t *to             = (uint8_t*)texels->texels_to
         + line * texels->texels_height * first + (size_t)(slice - first) * bytes;
      for (row = 0; row < texels->texels_height; row++)
      {
         texels_apart(to, from, texels->texels_width, bytes, (size_t)together * bytes, bytes);
         to   += line * together;
         from += texels->texels_from_pitch;
      }
   }
}

void rsx_texels_blocks(const struct rsx_texture_texels *texels, uint32_t kind)
{
   const uint32_t rows  = texels->texels_height * texels->texels_depth;
   const uint32_t bytes = kind == 1 ? 8 : 16;
   const int pitch      = (int)texels->texels_to_pitch;
   const uint8_t *from  = (const uint8_t*)texels->texels_from;
   uint8_t *to          = (uint8_t*)texels->texels_to;
   void (*decode)(const void *block, void *out, int pitch) = kind == 1 ? rdds_decode_block_bc1_bgra
      : (kind == 2 ? rdds_decode_block_bc2_bgra : rdds_decode_block_bc3_bgra);
   uint32_t row, i;

   for (row = 0; row < rows; row++)
   {
      for (i = 0; i < texels->texels_width; i++)
         decode(from + (size_t)i * bytes, to + (size_t)i * 16, pitch);
      from += texels->texels_from_pitch;
      to   += texels->texels_to_pitch * 4;
   }
}

void rsx_texels_depth24f(uint32_t *to, const uint32_t *from, size_t count)
{
   size_t i;
   for (i = 0; i < count; i++)
   {
      const uint32_t v = from[i];
      to[i * 2]     = v >> 8 << 7;
      to[i * 2 + 1] = v & 0xFF;
   }
}

void rsx_texels_depth16f(uint32_t *to, const uint16_t *from, size_t count)
{
   size_t i;
   for (i = 0; i < count; i++)
   {
      const uint32_t v = from[i];
      to[i] = v ? (v << 11) + (120u << 23) : 0;
   }
}
