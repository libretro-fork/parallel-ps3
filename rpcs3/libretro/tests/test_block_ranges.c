/* The free parts of a block of memory (Emu/RSX/Common/block_ranges.c): no
 * unit is had by two, all come back and are one range again, and a place is
 * found whenever there is one. */

#include <stdio.h>
#include <string.h>

#include "../../Emu/RSX/Common/block_ranges.h"
#include "test_common.h"

#define UNITS 16384u
#define HELD  3000u

static struct rsx_block_ranges ranges;
static uint8_t  taken[RSX_BLOCK_RANGES_UNITS];
static uint32_t held_at[HELD], held_size[HELD];
static unsigned seed = 1;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return seed >> 8; }

/* The ranges are what is not taken, in order, none next to another */
static void whole(void)
{
   uint32_t i, k, end = 0, count = 0;
   int bad = 0;
   for (i = 0; i < ranges.ranges_count; i++)
   {
      bad |= !ranges.ranges_size[i] || (i && ranges.ranges_at[i] <= end);
      for (k = 0; k < ranges.ranges_size[i]; k++)
         bad |= taken[ranges.ranges_at[i] + k];
      end    = (uint32_t)ranges.ranges_at[i] + ranges.ranges_size[i];
      count += ranges.ranges_size[i];
   }
   for (k = i = 0; i < UNITS; i++)
      k += !taken[i];
   TEST_CHECK(!bad && end <= UNITS && count == ranges.ranges_free && count == k);
}

static int there_is(uint32_t size, uint32_t align)
{
   uint32_t at, k;
   for (at = 0; at + size <= UNITS; at += align)
   {
      for (k = 0; k < size && !taken[at + k]; k++) {}
      if (k == size)
         return 1;
   }
   return 0;
}

int main(void)
{
   uint32_t i, k, n, at, round, refused = 0, most = 0;

   rsx_block_ranges_reset(&ranges, UNITS);
   TEST_CHECK(rsx_block_ranges_take(&ranges, UNITS + 1, 1) == RSX_BLOCK_RANGES_NONE);
   TEST_CHECK(rsx_block_ranges_take(&ranges, 0, 1) == RSX_BLOCK_RANGES_NONE);
   TEST_CHECK(rsx_block_ranges_take(&ranges, UNITS, 16) == 0 && !ranges.ranges_count && !ranges.ranges_free);
   TEST_CHECK(rsx_block_ranges_take(&ranges, 1, 1) == RSX_BLOCK_RANGES_NONE);
   rsx_block_ranges_give(&ranges, 0, UNITS);
   TEST_CHECK(ranges.ranges_count == 1 && ranges.ranges_free == UNITS);

   for (round = 0; round < 200000; round++)
   {
      i = rnd() % HELD;
      if (held_size[i])
      {
         for (k = 0; k < held_size[i]; k++)
            taken[held_at[i] + k] = 0;
         rsx_block_ranges_give(&ranges, held_at[i], held_size[i]);
         held_size[i] = 0;
      }
      else
      {
         const uint32_t align = rnd() % 3 ? 16 : 1;
         const uint32_t size  = align == 1 ? 1 + rnd() % 15 : 16 * (1 + rnd() % (rnd() % 8 ? 2 : 24));
         int bad = 0;
         at = rsx_block_ranges_take(&ranges, size, align);
         if (at == RSX_BLOCK_RANGES_NONE)
         {
            if (!(refused++ % 16))
               TEST_CHECK(!there_is(size, align));
            continue;
         }
         for (k = 0; k < size; k++)
         {
            bad |= taken[at + k];
            taken[at + k] = 1;
         }
         TEST_CHECK(!bad && !(at % align) && at + size <= UNITS);
         held_at[i]   = at;
         held_size[i] = size;
      }
      if (ranges.ranges_count > most)
         most = ranges.ranges_count;
      if (!(round % 97))
         whole();
   }

   for (i = 0; i < HELD; i++)
      if (held_size[i])
         rsx_block_ranges_give(&ranges, held_at[i], held_size[i]);
   TEST_CHECK(ranges.ranges_count == 1 && !ranges.ranges_at[0] && ranges.ranges_free == UNITS);

   /* More holes than the array has room for: none is handed out twice */
   rsx_block_ranges_reset(&ranges, UNITS);
   memset(taken, 0, sizeof(taken));
   for (i = 0; i < UNITS; i++)
      TEST_CHECK(rsx_block_ranges_take(&ranges, 1, 1) == i);
   for (i = 0; i < UNITS; i += 4)
      rsx_block_ranges_give(&ranges, i, 1 + (i / 4) % 2);
   TEST_CHECK(ranges.ranges_count == RSX_BLOCK_RANGES_MOST);
   for (n = 0; (at = rsx_block_ranges_take(&ranges, 1, 1)) != RSX_BLOCK_RANGES_NONE; n++)
   {
      TEST_CHECK(at < UNITS && !taken[at] && at % 4 < 2);
      taken[at] = 1;
   }
   TEST_CHECK(n >= RSX_BLOCK_RANGES_MOST && !ranges.ranges_free);

   printf("test_block_ranges: 200000 places taken and given back, up to %u ranges, %u times no place: %s\n",
         (unsigned)most, (unsigned)refused, test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
