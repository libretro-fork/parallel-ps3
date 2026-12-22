/* Vertex data a frame has already put on the heap: see vertex_ranges.h.
 * C89. */

#include "vertex_ranges.h"

#include <stdlib.h>
#include <string.h>

bool rsx_vertex_ranges_make(struct rsx_vertex_ranges *ranges)
{
   memset(ranges, 0, sizeof(*ranges));
   ranges->ranges_slots = (struct rsx_vertex_range*)calloc(RSX_VERTEX_RANGES_SLOTS, sizeof(*ranges->ranges_slots));
   ranges->ranges_frame = 1;
   return ranges->ranges_slots != NULL;
}

void rsx_vertex_ranges_free(struct rsx_vertex_ranges *ranges)
{
   free(ranges->ranges_slots);
   memset(ranges, 0, sizeof(*ranges));
}

void rsx_vertex_ranges_next(struct rsx_vertex_ranges *ranges)
{
   ranges->ranges_used = 0;
   if (++ranges->ranges_frame == 0)
   {
      /* once in four thousand million frames: the slots' numbers would
       * mean something again */
      if (ranges->ranges_slots)
         memset(ranges->ranges_slots, 0, RSX_VERTEX_RANGES_SLOTS * sizeof(*ranges->ranges_slots));
      ranges->ranges_frame = 1;
   }
}

/* The slot of a range, or the empty one it would go into */
static struct rsx_vertex_range *rsx_vertex_ranges_slot(const struct rsx_vertex_ranges *ranges,
      uint32_t address, uint32_t size)
{
   uint32_t at = (address ^ (size * 0x9E3779B1u)) * 0x85EBCA77u;
   at ^= at >> 15;
   for (;;)
   {
      struct rsx_vertex_range *range = &ranges->ranges_slots[at & (RSX_VERTEX_RANGES_SLOTS - 1u)];
      if (range->range_frame != ranges->ranges_frame
            || (range->range_address == address && range->range_size == size))
         return range;
      at++;
   }
}

static void rsx_vertex_ranges_words(const void *data, uint32_t size, uint64_t words[3])
{
   const uint8_t *bytes = (const uint8_t*)data;
   uint32_t some = size < 8u ? size : 8u;
   words[0] = words[1] = words[2] = 0;
   memcpy(&words[0], bytes, some);
   memcpy(&words[1], bytes + (size - some) / 2u, some);
   memcpy(&words[2], bytes + (size - some), some);
}

bool rsx_vertex_ranges_find(const struct rsx_vertex_ranges *ranges, uint32_t address, uint32_t size,
      const void *data, uint32_t epoch, uint32_t *offset)
{
   const struct rsx_vertex_range *range;
   uint64_t words[3];

   if (!ranges->ranges_slots)
      return false;
   range = rsx_vertex_ranges_slot(ranges, address, size);
   if (range->range_frame != ranges->ranges_frame || range->range_epoch != epoch)
      return false;
   rsx_vertex_ranges_words(data, size, words);
   if (memcmp(words, range->range_words, sizeof(words)))
      return false;
   *offset = range->range_offset;
   return true;
}

void rsx_vertex_ranges_keep(struct rsx_vertex_ranges *ranges, uint32_t address, uint32_t size,
      const void *data, uint32_t epoch, uint32_t offset)
{
   struct rsx_vertex_range *range;

   if (!ranges->ranges_slots)
      return;
   range = rsx_vertex_ranges_slot(ranges, address, size);
   if (range->range_frame != ranges->ranges_frame)
   {
      if (ranges->ranges_used >= RSX_VERTEX_RANGES_SLOTS / 4u * 3u)
         return;
      ranges->ranges_used++;
   }
   rsx_vertex_ranges_words(data, size, range->range_words);
   range->range_address = address;
   range->range_size    = size;
   range->range_offset  = offset;
   range->range_epoch   = epoch;
   range->range_frame   = ranges->ranges_frame;
}
