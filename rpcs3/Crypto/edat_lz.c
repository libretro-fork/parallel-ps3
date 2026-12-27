/* The compression of an EDAT's blocks: see edat_lz.h. C89.
 *
 * Copyright (C) 2014 Hykem <hykem@hotmail.com>
 * Licensed under the terms of the GNU GPL, version 2.0 or later versions.
 * http://www.gnu.org/licenses/gpl-2.0.txt */

#include <string.h>

#include "edat_lz.h"

/* The model: how likely each kind of bit is, in 256ths */
#define LZ_MODEL       0xCC8
#define LZ_MODEL_SET   0xCA8   /* as far as this at an even chance to begin with */
#define LZ_IS_RUN      0xB68   /* whether a run comes, by what came last */
#define LZ_LENGTH      0xBA8
#define LZ_DISTANCE    0x928
#define LZ_DISTANCE_OF 0x7F1

/* The coder looks ahead of what it needs: how far that can be past the end
 * of a block that is whole */
#define LZ_AHEAD       16

struct lz_state
{
   unsigned int         lz_range;
   unsigned int         lz_code;
   const unsigned char *lz_in;
   const unsigned char *lz_end;
   unsigned int         lz_past;       /* bytes that were not there */
};

static void lz_more(struct lz_state *lz)
{
   if (!(lz->lz_range >> 24))
   {
      unsigned int next = 0;

      if (lz->lz_in < lz->lz_end)
         next = *lz->lz_in++;
      else
         lz->lz_past++;
      lz->lz_range <<= 8;
      lz->lz_code    = (lz->lz_code << 8) + next;
   }
}

/* One bit; and shifted into number, when there is one */
static int lz_bit(struct lz_state *lz, unsigned int *number, unsigned char *chance)
{
   unsigned int part;

   lz_more(lz);
   part     = (lz->lz_range >> 8) * *chance;
   *chance -= *chance >> 3;
   if (number)
      *number <<= 1;

   if (lz->lz_code < part)
   {
      lz->lz_range = part;
      *chance     += 31;
      if (number)
         (*number)++;
      return 1;
   }

   lz->lz_code  -= part;
   lz->lz_range -= part;
   return 0;
}

/* A number of count bits after its first: the middle ones are at an even
 * chance, the others have one each, step apart */
static unsigned int lz_number(struct lz_state *lz, unsigned char *chance,
      int step, int count, int *last)
{
   unsigned int number = 1;

   if (count >= 3)
   {
      lz_bit(lz, &number, chance + step * 3);
      if (count >= 4)
      {
         lz_bit(lz, &number, chance + step * 3);
         if (count >= 5)
         {
            lz_more(lz);
            for (; count >= 5; count--)
            {
               number     <<= 1;
               lz->lz_range >>= 1;
               if (lz->lz_code < lz->lz_range)
                  number++;
               else
                  lz->lz_code -= lz->lz_range;
            }
         }
      }
   }

   *last = lz_bit(lz, &number, chance);
   if (count >= 1)
   {
      lz_bit(lz, &number, chance + step);
      if (count >= 2)
         lz_bit(lz, &number, chance + step * 2);
   }
   return number;
}

int edat_lz_decode(unsigned char *out, size_t out_size,
      const unsigned char *in, size_t in_size)
{
   unsigned char   model[LZ_MODEL];
   struct lz_state lz;
   size_t          at    = 0;
   unsigned int    state = 0;
   unsigned int    prev  = 0;
   unsigned int    head;

   if (in_size < 5 || out_size > 0x7FFFFFFF)
      return -1;

   head        = in[0];
   lz.lz_range = 0xFFFFFFFFu;
   lz.lz_code  = ((unsigned int)in[1] << 24) | ((unsigned int)in[2] << 16)
               | ((unsigned int)in[3] << 8) | in[4];
   lz.lz_in    = in + 5;
   lz.lz_end   = in + in_size;
   lz.lz_past  = 0;

   if (head > 0x80)
   {
      /* Stored as it is */
      if (lz.lz_code > out_size || lz.lz_code > in_size - 5)
         return -1;
      memcpy(out, in + 5, lz.lz_code);
      return (int)lz.lz_code;
   }
   if (head > 31)
      head = 31;     /* (no more than all of it is shifted away) */

   memset(model, 0x80, LZ_MODEL_SET);
   memset(model + LZ_MODEL_SET, 0, LZ_MODEL - LZ_MODEL_SET);

   while (lz.lz_past <= LZ_AHEAD)
   {
      unsigned char *chance = model + state + LZ_IS_RUN;

      if (!lz_bit(&lz, NULL, chance))
      {
         /* A byte */
         unsigned int number = 1;

         if (state)
            state--;
         if (at == out_size)
            return (int)at;

         chance = model + ((((((unsigned int)at & 7) << 8) + prev) >> head) & 7) * 0xFF - 1;
         do
            lz_bit(&lz, &number, chance + number);
         while (!(number >> 8));
         out[at++] = (unsigned char)number;
      }
      else
      {
         /* A run: how long, and from how far back */
         unsigned int   length   = 1;
         unsigned int   distance = 1;
         unsigned int   shift    = 1;
         int            block    = 0x160;
         int            index    = -1;
         int            bit, diff;
         unsigned char *far_off;

         do
         {
            chance += 8;
            bit     = lz_bit(&lz, NULL, chance);
            index  += bit;
         } while (bit && index < 6);

         far_off = model + LZ_DISTANCE_OF + index;
         if (index >= 0)
         {
            length = lz_number(&lz, model + LZ_LENGTH
                  + (((unsigned int)index << 5) | (((((unsigned int)at << index) & 3)) << 3) | (state & 7)),
                  8, index, &bit);
            if (length == 0xFF)
               return (int)at;
         }

         if (length <= 2)
         {
            far_off += 0xF8;
            block    = 0x40;
         }

         do
         {
            diff = (int)(shift << 4) - block;
            bit  = lz_bit(&lz, &shift, far_off + (shift << 3));
         } while (diff < 0);

         if (diff > 0 || bit)
         {
            if (!bit)
               diff -= 8;
            distance = lz_number(&lz, model + LZ_DISTANCE + diff, 1, diff / 8, &bit);
         }

         if (!distance || distance > at || length + 1 > out_size - at)
            return -1;

         /* (it may go on into what it makes) */
         for (length++; length; length--, at++)
            out[at] = out[at - distance];
         state = (((unsigned int)at + 1) & 1) + 6;
      }

      prev = out[at - 1];
   }

   return -1;
}
