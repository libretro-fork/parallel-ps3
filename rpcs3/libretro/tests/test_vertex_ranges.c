/* The table of vertex data already on the heap (Emu/RSX/Common/vertex_ranges.c)
 * against a plain list of what was kept: what it finds is always right, it
 * finds all it was given until it is full, and nothing of an earlier frame,
 * another heap page or changed memory. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"
#include "../../Emu/RSX/Common/vertex_ranges.h"

#define MEMORY 0x10000u
#define MOST   (RSX_VERTEX_RANGES_SLOTS + 100u)

static uint32_t next(uint32_t *seed)
{
   *seed = *seed * 1664525u + 1013904223u;
   return *seed >> 8;
}

int main(void)
{
   static uint8_t memory[MEMORY];
   static uint32_t address[MOST], size[MOST], at[MOST];
   struct rsx_vertex_ranges ranges;
   uint32_t seed = 7, frame, i, k, offset;
   unsigned found = 0, wrong = 0, missed = 0;

   memset(&ranges, 0, sizeof(ranges));
   TEST_CHECK(!rsx_vertex_ranges_find(&ranges, 0, 16, memory, 1, &offset));
   TEST_CHECK(rsx_vertex_ranges_make(&ranges));
   for (i = 0; i < MEMORY; i++)
      memory[i] = (uint8_t)next(&seed);

   for (frame = 0; frame < 200; frame++)
   {
      uint32_t count = 0, epoch = frame / 3;
      uint32_t draws = frame % 50 == 49 ? 3 * MOST : 1 + next(&seed) % 3000;

      /* begun just short of where the frames' number starts over */
      if (frame == 100)
         ranges.ranges_frame = 0xFFFFFFFDu;

      for (i = 0; i < draws; i++)
      {
         /* a frame of a few meshes drawn again and again, or of more than are kept */
         uint32_t a = (next(&seed) % (draws > MOST ? 6000 : 300)) * 4u, s = 1 + next(&seed) % (draws > MOST ? 40 : 6);
         for (k = 0; k < count; k++)
            if (address[k] == a && size[k] == s)
               break;
         offset = 0xFFFFFFFFu;
         if (rsx_vertex_ranges_find(&ranges, a, s, memory + a, epoch, &offset))
         {
            found++;
            if (k == count || at[k] != offset)
               wrong++;
         }
         else
         {
            if (k < count && ranges.ranges_used < RSX_VERTEX_RANGES_SLOTS / 4 * 3)
               missed++;
            rsx_vertex_ranges_keep(&ranges, a, s, memory + a, epoch, i);
            if (k == count && count < MOST)
               count++;
            if (k < MOST)
            {
               address[k] = a;
               size[k]    = s;
               at[k]      = i;
            }
         }
      }
      TEST_CHECK(ranges.ranges_used <= RSX_VERTEX_RANGES_SLOTS / 4 * 3);
      if (count && ranges.ranges_used < RSX_VERTEX_RANGES_SLOTS / 4 * 3)
      {
         /* another page of the heap; then a byte changed at the start, in
          * the middle, at the end */
         uint32_t a = address[count - 1], s = size[count - 1];
         uint32_t where[3];
         where[0] = 0; where[1] = s / 2; where[2] = s - 1;
         TEST_CHECK(rsx_vertex_ranges_find(&ranges, a, s, memory + a, epoch, &offset));
         TEST_CHECK(!rsx_vertex_ranges_find(&ranges, a, s, memory + a, epoch + 1, &offset));
         for (k = 0; k < 3; k++)
         {
            memory[a + where[k]] ^= 0x55;
            TEST_CHECK(!rsx_vertex_ranges_find(&ranges, a, s, memory + a, epoch, &offset));
            memory[a + where[k]] ^= 0x55;
         }
         rsx_vertex_ranges_next(&ranges);
         TEST_CHECK(!rsx_vertex_ranges_find(&ranges, a, s, memory + a, epoch, &offset));
      }
      else
         rsx_vertex_ranges_next(&ranges);
   }
   TEST_CHECK(wrong == 0 && missed == 0 && found > 10000);
   rsx_vertex_ranges_free(&ranges);
   printf("test_vertex_ranges: %u found, %u wrong, %u missed: %s\n", found, wrong, missed, test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
