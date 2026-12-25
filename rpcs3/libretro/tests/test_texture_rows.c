/* The texels of a texture's level as rows (Emu/RSX/Common/texture_rows.c),
 * against the plain way: each texel's place worked out from the bits of
 * where it is. With an argument: how fast. */

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "../../Emu/RSX/Common/texture_rows.h"
#include "test_common.h"

static unsigned seed = 1;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return seed >> 8; }

static uint32_t log2_up(uint32_t v)
{
   uint32_t n = 0;
   while ((1u << n) < v)
      n++;
   return n;
}

static uint32_t place(uint32_t x, uint32_t y, uint32_t z, uint32_t w, uint32_t h, uint32_t d)
{
   uint32_t at = 0, bit = 0;
   while (w || h || d)
   {
      if (w) { at |= (x & 1) << bit++; x >>= 1; w--; }
      if (h) { at |= (y & 1) << bit++; y >>= 1; h--; }
      if (d) { at |= (z & 1) << bit++; z >>= 1; d--; }
   }
   return at;
}

#define ROOM (1 << 22)

static void one(int swizzled, uint32_t width, uint32_t height, uint32_t depth,
      uint32_t left, uint32_t top, uint32_t texel, uint32_t word, int ssse3)
{
   static uint8_t *from, *to;
   struct rsx_texture_rows rows;
   uint32_t x, y, z, k, bad = 0;
   uint8_t *start;

   if (!from)
   {
      from = (uint8_t*)malloc(ROOM);
      to   = (uint8_t*)malloc(ROOM);
      for (x = 0; x < ROOM; x++)
         from[x] = (uint8_t)rnd();
   }

   rows.rows_width      = width - left * 2;
   rows.rows_height     = height - top * 2;
   rows.rows_depth      = depth;
   rows.rows_texel      = texel;
   rows.rows_word       = word;
   rows.rows_ssse3      = ssse3;
   rows.rows_from       = from;
   rows.rows_from_pitch = (size_t)(width + (rnd() % 2 ? 4 : 0)) * texel;
   rows.rows_to_pitch   = (size_t)(rows.rows_width + (rnd() % 2 ? rnd() % 9 : 0)) * texel;
   start                = to + 16 + (rnd() % 3) * texel;
   rows.rows_to         = start;
   memset(to, 0xA5, 32 + (rows.rows_to_pitch * rows.rows_height + 1) * depth + 64);

   if (swizzled)
      rsx_texture_rows_swizzled(&rows, width, height, left, top);
   else
      rsx_texture_rows_linear(&rows);

   for (z = 0; z < depth; z++)
      for (y = 0; y < rows.rows_height; y++)
      {
         const uint8_t *row = start + rows.rows_to_pitch * (z * rows.rows_height + y);
         for (x = 0; x < rows.rows_width; x++)
         {
            const uint8_t *f = swizzled
               ? from + (size_t)place(x + left, y + top, z, log2_up(width), log2_up(height), log2_up(depth)) * texel
               : from + rows.rows_from_pitch * (z * rows.rows_height + y) + x * texel;
            for (k = 0; k < texel; k++)
               bad += row[x * texel + k] != f[k ^ (word - 1)];
         }
         for (x = rows.rows_width * texel; x < rows.rows_to_pitch; x++)
            bad += row[x] != 0xA5;
      }

   for (x = 0; x < 16; x++)
      bad += to[x] != 0xA5 || start[rows.rows_to_pitch * rows.rows_height * depth + x] != 0xA5;

   if (bad)
      fprintf(stderr, "swizzled %d %ux%ux%u from %u,%u texel %u word %u ssse3 %d: %u\n",
            swizzled, width, height, depth, left, top, texel, word, ssse3, bad);
   TEST_CHECK(!bad);
}

static void speed(void)
{
   enum { SIDE = 1024 };
   static uint32_t from[SIDE * SIDE], to[SIDE * SIDE];
   struct rsx_texture_rows rows;
   int swizzled, ssse3, texel, k;
   memset(from, 1, sizeof(from));
   for (swizzled = 0; swizzled < 2; swizzled++)
      for (texel = 1; texel <= 4; texel *= 2)
         for (ssse3 = 0; ssse3 < 2; ssse3++)
         {
            clock_t start;
            rows.rows_from = from;
            rows.rows_to = to;
            rows.rows_to_pitch = rows.rows_from_pitch = SIDE * texel;
            rows.rows_width = rows.rows_height = SIDE;
            rows.rows_depth = 1;
            rows.rows_texel = rows.rows_word = texel;
            rows.rows_ssse3 = ssse3;
            start = clock();
            for (k = 0; k < 100; k++)
               if (swizzled)
                  rsx_texture_rows_swizzled(&rows, SIDE, SIDE, 0, 0);
               else
                  rsx_texture_rows_linear(&rows);
            printf("%s, %d bytes, ssse3 %d: %.2f ms for 1024x1024\n", swizzled ? "swizzled" : "linear", texel, ssse3,
                  (double)(clock() - start) / CLOCKS_PER_SEC * 1000 / 100);
         }
}

int main(int argc, char **argv)
{
   static const uint32_t words[7][2] = { {1,1}, {2,1}, {2,2}, {4,1}, {4,2}, {4,4}, {0,0} };
   uint32_t w, h, d, i;
   int ssse3 = 0, pass;
   (void)argv;
#if defined(__x86_64__)
   __builtin_cpu_init();
   ssse3 = !!__builtin_cpu_supports("ssse3");
#endif
   if (argc > 1)
   {
      speed();
      return 0;
   }

   for (i = 0; words[i][0]; i++)
      for (pass = 0; pass < 2; pass++)
      {
         const uint32_t texel = words[i][0], word = words[i][1];
         const int with       = pass & ssse3;
         for (w = 1; w <= 128; w *= 2)
            for (h = 1; h <= 128; h *= 2)
            {
               one(1, w, h, 1, 0, 0, texel, word, with);
               if (w >= 16 && h >= 16)
               {
                  one(1, w, h, 1, 4, 4, texel, word, with);
                  one(1, w, h, 1, 1, 1, texel, word, with);
                  one(1, w, h, 1, 8, 2, texel, word, with);
               }
               if (w <= 32 && h <= 32)
                  for (d = 2; d <= 16; d *= 2)
                     one(1, w, h, d, 0, 0, texel, word, with);
            }
         /* sides that are not powers of two are taken up to them */
         one(1, 100, 60, 1, 0, 0, texel, word, with);
         one(1, 37, 128, 1, 0, 0, texel, word, with);
         for (w = 1; w < 70; w++)
         {
            one(0, w, 5, 1, 0, 0, texel, word, with);
            one(0, w, 4, 3, 0, 0, texel, word, with);
         }
      }

   printf("test_texture_rows: %s\n", test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
