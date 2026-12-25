/* Rows of a picture in tiled memory (tiled_rows.h). How the places are
 * worked out: https://envytools.readthedocs.io/en/latest/hw/memory/vram.html */

#include "tiled_rows.h"

#include <string.h>

#define TILE_WIDTH  256
#define TILE_HEIGHT 64
#define TILE_UNIT   32

/* What the pitch, in tiles, is besides one of 3, 5, 7, 11, 13. 0: no pitch
 * the console has */
static uint32_t tiled_factor(uint32_t pitch)
{
   static const uint8_t primes[5] = { 3, 5, 7, 11, 13 };
   const uint32_t base = pitch / TILE_WIDTH;
   unsigned i;

   if (!(pitch & (pitch - 1)))
      return base;

   for (i = 0; i < 5; i++)
      if (!(base % primes[i]))
         return base / primes[i];

   return 0;
}

/* Where the 32 bytes at offset are, from the region's start */
static uint32_t tiled_place(const struct rsx_tiled_region *region, uint32_t factor, uint32_t offset)
{
   static const uint8_t banks[16] = { 0, 1, 2, 3, 2, 3, 0, 1, 1, 2, 3, 0, 3, 0, 1, 2 };
   const uint32_t across  = region->tiled_pitch / TILE_WIDTH;
   const uint32_t address = region->tiled_address + offset;
   const uint32_t unit    = offset / TILE_WIDTH;
   const uint32_t line    = unit / across;
   const uint32_t tile_y  = line / TILE_HEIGHT;
   const uint32_t tile    = (tile_y * across + unit % across + (region->tiled_address >> 14)) & 0x3FFFF;
   uint32_t bank          = 0;
   uint32_t place;

   if (factor == 1)
      bank = tile & 3;
   else if (factor == 2)
      bank = banks[((tile + ((tile_y & 1) << 1)) & 3) * 4 + (tile_y & 3)];
   else if (factor >= 4)
      bank = banks[(tile & 3) * 4 + (tile_y & 3)];

   bank   = (bank + region->tiled_bank) & 3;

   place  = ((tile >> 2) & 0xFFFF) << 16;
   place |= bank << 14;
   place |= ((line >> 3) & 7) << 11;                      /* the line's bits 3 to 5 */
   place |= ((address >> 5) & 7) << 8;
   place |= (((line >> 2) ^ (address >> 6)) & 1) << 7;
   place |= (line & 3) << 5;
   place ^= (((place >> 12) ^ bank ^ tile ^ (place >> 14)) & 1) << 9;
   place ^= ((place >> 11) & 1) << 10;

   return place - region->tiled_address;
}

static void tiled_rows(const struct rsx_tiled_region *region, uint32_t offset,
      uint8_t *rows, uint32_t row_pitch, uint32_t row_size, uint32_t count, int write)
{
   const uint32_t factor = tiled_factor(region->tiled_pitch);

   if (region->tiled_pitch < TILE_WIDTH)
      return;

   for (; count; count--, rows += row_pitch, offset += region->tiled_pitch)
   {
      uint32_t x = 0;

      while (x < row_size)
      {
         const uint32_t at    = offset + x;
         const uint32_t in    = (region->tiled_address + at) & (TILE_UNIT - 1);
         const uint32_t place = tiled_place(region, factor, at - in);
         uint32_t size        = TILE_UNIT - in;

         if (size > row_size - x)
            size = row_size - x;

         if (place < region->tiled_size && region->tiled_size - place >= in + size)
         {
            uint8_t *memory = (uint8_t*)region->tiled_memory + place + in;

            if (size == TILE_UNIT)
            {
               /* (a size the compiler knows) */
               if (write)
                  memcpy(memory, rows + x, TILE_UNIT);
               else
                  memcpy(rows + x, memory, TILE_UNIT);
            }
            else if (write)
               memcpy(memory, rows + x, size);
            else
               memcpy(rows + x, memory, size);
         }

         x += size;
      }
   }
}

void rsx_tiled_rows_write(const struct rsx_tiled_region *region, uint32_t offset,
      const void *rows, uint32_t row_pitch, uint32_t row_size, uint32_t count)
{
   tiled_rows(region, offset, (uint8_t*)rows, row_pitch, row_size, count, 1);
}

void rsx_tiled_rows_read(const struct rsx_tiled_region *region, uint32_t offset,
      void *rows, uint32_t row_pitch, uint32_t row_size, uint32_t count)
{
   tiled_rows(region, offset, (uint8_t*)rows, row_pitch, row_size, count, 0);
}
