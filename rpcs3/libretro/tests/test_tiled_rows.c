/* Rows of a picture in tiled memory (Emu/RSX/Common/tiled_rows.c), 32 bytes
 * at a time, against the console's way worked out for each texel (as in
 * RPCS3's tiled_dma_copy.hpp). */

#include <stdlib.h>
#include <string.h>

#include "../../Emu/RSX/Common/tiled_rows.h"
#include "test_common.h"

static unsigned seed = 1;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return seed >> 8; }

static uint32_t place(uint32_t base, uint32_t pitch, uint32_t bank_sense, uint32_t offset)
{
   static const uint32_t lookup[16] = { 0, 1, 2, 3, 2, 3, 0, 1, 1, 2, 3, 0, 3, 0, 1, 2 };
   static const uint32_t primes[5]  = { 3, 5, 7, 11, 13 };
   const uint32_t address = base + offset;
   uint32_t prime = 1, factor = pitch >> 8, across, texel, tile_x, tile_y, selector, row, bank = 0, line, column, partition, out, i;

   if (pitch & (pitch - 1))
      for (i = 0, factor = prime = 0; i < 5; i++)
         if (!((pitch >> 8) % primes[i]))
         {
            prime  = primes[i];
            factor = (pitch >> 8) / prime;
            break;
         }
   across   = prime * factor;
   texel    = (address - base) / 256;
   tile_x   = texel % across;
   tile_y   = texel / across / 64;
   selector = (tile_y * across + tile_x + (base >> 14)) & 0x3ffff;
   row      = (selector >> 2) & 0xffff;
   if (factor == 1)
      bank = selector & 3;
   else if (factor == 2)
      bank = lookup[((selector + ((tile_y & 1) << 1)) & 3) * 4 + (tile_y & 3)];
   else if (factor >= 4)
      bank = lookup[(selector & 3) * 4 + (tile_y & 3)];
   bank      = (bank + bank_sense) & 3;
   line      = texel / across % 64;
   column    = ((line >> 3) & 7) << 7 | ((address >> 5) & 7) << 4 | (line & 3) << 2;
   partition = (((line >> 2) & 1) + ((address >> 6) & 1)) & 1;
   out       = row << 16 | bank << 14 | ((column >> 4) & 0x3F) << 8 | partition << 7 | ((column >> 2) & 3) << 5 | (address & 31);
   out      ^= (((out >> 12) ^ ((bank ^ selector) & 1) ^ (out >> 14)) & 1) << 9;
   out      ^= ((out >> 11) & 1) << 10;
   return out - base;
}

int main(void)
{
   static const uint32_t pitches[10] = { 256, 512, 768, 1024, 1280, 1536, 2048, 2816, 5120, 6656 };
   static const uint32_t bases[3]    = { 0x100000, 0x30000000, 0x20310000 };
   uint8_t *memory = (uint8_t*)malloc(0x400000);
   uint8_t *want   = (uint8_t*)malloc(0x400000);
   uint8_t *rows   = (uint8_t*)malloc(0x400000);
   uint8_t *back   = (uint8_t*)malloc(0x400000);
   int i, b, pass;

   for (i = 0; i < 0x400000; i++)
      rows[i] = (uint8_t)rnd();

   for (i = 0; i < 10; i++)
      for (b = 0; b < 3; b++)
         for (pass = 0; pass < 4; pass++)
         {
            struct rsx_tiled_region region;
            const uint32_t width  = pass ? 1 + rnd() % (pitches[i] / 4) : pitches[i] / 4;
            const uint32_t height = 1 + rnd() % 200;
            const uint32_t first  = pass == 2 ? rnd() % 64 * pitches[i] : 0;
            const uint32_t offset = first + (pass == 3 ? (rnd() % (pitches[i] / 4 - width + 1)) * 4 : 0);
            uint32_t x, y, bad = 0;

            region.tiled_memory  = memory;
            region.tiled_address = bases[b];
            region.tiled_pitch   = pitches[i];
            region.tiled_size    = (pitches[i] * 320 + 0xFFFF) & ~0xFFFFu;
            region.tiled_bank    = rnd() % 4;

            memset(memory, 0xA5, 0x400000);
            memset(want, 0xA5, 0x400000);
            memset(back, 0, pitches[i] * height);
            for (y = 0; y < height; y++)
               for (x = 0; x < width; x++)
               {
                  const uint32_t at = place(bases[b], pitches[i], region.tiled_bank, offset + y * pitches[i] + x * 4);
                  if (at < region.tiled_size)
                     memcpy(want + at, rows + y * pitches[i] + x * 4, 4);
               }
            rsx_tiled_rows_write(&region, offset, rows, pitches[i], width * 4, height);
            TEST_CHECK(!memcmp(memory, want, 0x400000));

            rsx_tiled_rows_read(&region, offset, back, pitches[i], width * 4, height);
            for (y = 0; y < height; y++)
               for (x = 0; x < width; x++)
               {
                  const uint32_t at = place(bases[b], pitches[i], region.tiled_bank, offset + y * pitches[i] + x * 4);
                  if (at < region.tiled_size)
                     bad += !!memcmp(back + y * pitches[i] + x * 4, rows + y * pitches[i] + x * 4, 4);
               }
            TEST_CHECK(!bad);
         }

   free(memory);
   free(want);
   free(rows);
   free(back);
   printf("test_tiled_rows: %s\n", test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
