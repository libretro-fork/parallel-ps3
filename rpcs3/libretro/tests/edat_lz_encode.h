/* An encoder for the compression of an EDAT's blocks (Crypto/edat_lz.h), for
 * the tests: it finds runs the slow way. C89, and C++ can have it. */

#ifndef EDAT_LZ_ENCODE_H
#define EDAT_LZ_ENCODE_H

#include <stddef.h>
#include <string.h>

#define EDAT_LZ_BLOCK 0x4000

struct lzenc
{
   unsigned char model[0xCC8];
   unsigned char out[EDAT_LZ_BLOCK * 2];
   size_t        size;
   unsigned int  low, range;
};

static void lzenc_put(struct lzenc *e, unsigned int byte)
{
   e->out[e->size++] = (unsigned char)byte;
}

static void lzenc_add_low(struct lzenc *e, unsigned int v)
{
   unsigned int was = e->low;
   e->low += v;
   if (e->low < was)
   {
      size_t i = e->size;
      while (!++e->out[--i])
         ;
   }
}

static void lzenc_more(struct lzenc *e)
{
   if (!(e->range >> 24))
   {
      lzenc_put(e, e->low >> 24);
      e->low   <<= 8;
      e->range <<= 8;
   }
}

static void lzenc_bit(struct lzenc *e, unsigned char *chance, unsigned int b)
{
   unsigned int part;
   lzenc_more(e);
   part     = (e->range >> 8) * *chance;
   *chance -= *chance >> 3;
   if (b)
   {
      e->range = part;
      *chance += 31;
   }
   else
   {
      lzenc_add_low(e, part);
      e->range -= part;
   }
}

/* count + 1 bits of value below its first */
static void lzenc_number(struct lzenc *e, unsigned char *chance, int step, int count, unsigned int value)
{
   int left = count;
#define NEXT ((value >> left--) & 1)
   if (count >= 3)
   {
      lzenc_bit(e, chance + step * 3, NEXT);
      if (count >= 4)
      {
         lzenc_bit(e, chance + step * 3, NEXT);
         if (count >= 5)
         {
            int k;
            lzenc_more(e);
            for (k = count; k >= 5; k--)
            {
               e->range >>= 1;
               if (!NEXT)
                  lzenc_add_low(e, e->range);
            }
         }
      }
   }
   lzenc_bit(e, chance, NEXT);
   if (count >= 1)
   {
      lzenc_bit(e, chance + step, NEXT);
      if (count >= 2)
         lzenc_bit(e, chance + step * 2, NEXT);
   }
#undef NEXT
}

static int lzenc_log2(unsigned int v)
{
   int n = -1;
   for (; v; v >>= 1)
      n++;
   return n;
}

static void lzenc_encode(struct lzenc *e, const unsigned char *in, size_t n, int head, int end)
{
   size_t at = 0;
   unsigned int state = 0, prev = 0;
   int i;

   memset(e->model, 0, sizeof(e->model));
   memset(e->model, 0x80, 0xCA8);
   e->size  = 0;
   e->low   = 0;
   e->range = 0xFFFFFFFFu;
   lzenc_put(e, (unsigned int)head);

   while (at < n || end)
   {
      unsigned int best = 0, from = 0, d;
      unsigned char *chance = e->model + state + 0xB68;

      for (d = 1; at < n && d <= at && d < 0x3000; d += d < 300 ? 1 : 97)
      {
         unsigned int k = 0;
         while (k < 254 && at + k < n && in[at + k] == in[at + k - d])
            k++;
         if (k > best && k >= 2 && (k > 3 || d < 200))
         {
            best = k;
            from = d;
         }
      }

      if (at == n || best)
      {
         const unsigned int length = at == n ? 0xFF : best - 1;
         const int index = lzenc_log2(length) - 1;
         unsigned int block, shift, k;
         int c;

         lzenc_bit(e, chance, 1);
         for (i = 0; i <= index; i++)
            lzenc_bit(e, chance += 8, 1);
         if (index < 6)
            lzenc_bit(e, chance + 8, 0);
         if (index >= 0)
            lzenc_number(e, e->model + 0xBA8 + ((index << 5) | ((((unsigned int)at << index) & 3) << 3) | (state & 7)), 8, index, length);
         if (at == n)
            break;

         block  = length <= 2 ? 4 : 22;
         chance = e->model + 0x7F1 + index + (length <= 2 ? 0xF8 : 0);
         c      = lzenc_log2(from) - 1;          /* -1: one back */
         shift  = block + (unsigned int)(c + 1) / 2;
         k      = 1;
         for (i = lzenc_log2(shift) - 1; i >= 0; i--)
         {
            unsigned int b = (shift >> i) & 1;
            lzenc_bit(e, chance + (k << 3), b);
            k = k * 2 + b;
         }
         lzenc_bit(e, chance + (k << 3), c >= 0 && !(c & 1));
         if (c >= 0)
            lzenc_number(e, e->model + 0x928 + c * 8, 1, c, from);

         at   += best;
         state = (((unsigned int)at + 1) & 1) + 6;
      }
      else
      {
         unsigned int k = 1;
         lzenc_bit(e, chance, 0);
         if (state)
            state--;
         chance = e->model + ((((((unsigned int)at & 7) << 8) + prev) >> head) & 7) * 0xFF - 1;
         for (i = 7; i >= 0; i--)
         {
            unsigned int b = (in[at] >> i) & 1;
            lzenc_bit(e, chance + k, b);
            k = k * 2 + b;
         }
         at++;
      }
      prev = in[at - 1];
   }

   /* A full block ends where a byte would come that has no room */
   if (!end)
      lzenc_bit(e, e->model + state + 0xB68, 0);
   for (i = 0; i < 4; i++)
   {
      lzenc_put(e, e->low >> 24);
      e->low <<= 8;
   }
}

#endif
