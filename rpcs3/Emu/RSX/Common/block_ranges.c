/* The free parts of a block of memory (block_ranges.h). C89. */

#include <string.h>

#include "block_ranges.h"

void rsx_block_ranges_reset(struct rsx_block_ranges *ranges, uint32_t units)
{
   ranges->ranges_at[0]   = 0;
   ranges->ranges_size[0] = (uint16_t)units;
   ranges->ranges_count   = 1;
   ranges->ranges_free    = units;
   ranges->ranges_units   = units;
}

static void ranges_close(struct rsx_block_ranges *ranges, uint32_t i)
{
   const uint32_t after = ranges->ranges_count - i - 1;
   memmove(&ranges->ranges_at[i],   &ranges->ranges_at[i + 1],   after * sizeof(uint16_t));
   memmove(&ranges->ranges_size[i], &ranges->ranges_size[i + 1], after * sizeof(uint16_t));
   ranges->ranges_count--;
}

/* A free range at i, next to none. With the array full the smallest there
 * is, or this one, is not kept: it is as if somebody had it */
static void ranges_open(struct rsx_block_ranges *ranges, uint32_t i, uint32_t at, uint32_t size)
{
   uint32_t after;

   if (ranges->ranges_count == RSX_BLOCK_RANGES_MOST)
   {
      uint32_t k, smallest = 0;
      for (k = 1; k < ranges->ranges_count; k++)
         if (ranges->ranges_size[k] < ranges->ranges_size[smallest])
            smallest = k;
      if (ranges->ranges_size[smallest] >= size)
      {
         ranges->ranges_free -= size;
         return;
      }
      ranges->ranges_free -= ranges->ranges_size[smallest];
      ranges_close(ranges, smallest);
      if (smallest < i)
         i--;
   }

   after = ranges->ranges_count - i;
   memmove(&ranges->ranges_at[i + 1],   &ranges->ranges_at[i],   after * sizeof(uint16_t));
   memmove(&ranges->ranges_size[i + 1], &ranges->ranges_size[i], after * sizeof(uint16_t));
   ranges->ranges_at[i]   = (uint16_t)at;
   ranges->ranges_size[i] = (uint16_t)size;
   ranges->ranges_count++;
}

uint32_t rsx_block_ranges_take(struct rsx_block_ranges *ranges, uint32_t size, uint32_t align)
{
   uint32_t i, best = RSX_BLOCK_RANGES_NONE, best_size = RSX_BLOCK_RANGES_NONE;
   uint32_t at, start, end;

   if (!size || size > ranges->ranges_free)
      return RSX_BLOCK_RANGES_NONE;

   for (i = 0; i < ranges->ranges_count; i++)
   {
      const uint32_t before = (0u - ranges->ranges_at[i]) & (align - 1);
      const uint32_t there  = ranges->ranges_size[i];
      if (there >= before + size && there < best_size)
      {
         best      = i;
         best_size = there;
         if (there == size)
            break;
      }
   }

   if (best == RSX_BLOCK_RANGES_NONE)
      return RSX_BLOCK_RANGES_NONE;

   start = ranges->ranges_at[best];
   end   = start + ranges->ranges_size[best];
   at    = (start + align - 1) & ~(align - 1);
   ranges->ranges_free -= size;

   if (at == start && at + size == end)
      ranges_close(ranges, best);
   else if (at == start)
   {
      ranges->ranges_at[best]   = (uint16_t)(at + size);
      ranges->ranges_size[best] = (uint16_t)(end - at - size);
   }
   else
   {
      ranges->ranges_size[best] = (uint16_t)(at - start);
      if (at + size != end)
         ranges_open(ranges, best + 1, at + size, end - at - size);
   }

   return at;
}

void rsx_block_ranges_give(struct rsx_block_ranges *ranges, uint32_t at, uint32_t size)
{
   uint32_t low = 0, high = ranges->ranges_count;
   int before, after;

   /* The first that lies after it */
   while (low < high)
   {
      const uint32_t middle = (low + high) / 2;
      if (ranges->ranges_at[middle] < at)
         low = middle + 1;
      else
         high = middle;
   }

   ranges->ranges_free += size;
   before = low > 0 && (uint32_t)ranges->ranges_at[low - 1] + ranges->ranges_size[low - 1] == at;
   after  = low < ranges->ranges_count && ranges->ranges_at[low] == at + size;

   if (before && after)
   {
      ranges->ranges_size[low - 1] = (uint16_t)(ranges->ranges_size[low - 1] + size + ranges->ranges_size[low]);
      ranges_close(ranges, low);
   }
   else if (before)
      ranges->ranges_size[low - 1] = (uint16_t)(ranges->ranges_size[low - 1] + size);
   else if (after)
   {
      ranges->ranges_at[low]   = (uint16_t)at;
      ranges->ranges_size[low] = (uint16_t)(ranges->ranges_size[low] + size);
   }
   else
      ranges_open(ranges, low, at, size);
}
