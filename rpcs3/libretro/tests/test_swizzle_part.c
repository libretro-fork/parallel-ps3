/* Parts of swizzled textures (Emu/RSX/Common/swizzle_part.c) against the
 * order worked out texel by texel, bit by bit. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"
#include "../../Emu/RSX/Common/swizzle_part.h"

#define SIDE 64

static uint32_t seed = 1;

static uint32_t next(uint32_t range)
{
   seed = seed * 1664525u + 1013904223u;
   return (seed >> 8) % range;
}

/* x's lowest bit, y's lowest, x's next, ... as long as a side has bits */
static uint32_t order(uint32_t x, uint32_t y, uint32_t width, uint32_t height)
{
   uint32_t at = 0, bit = 0, side;
   for (side = 1; side < SIDE; side <<= 1)
   {
      if (side < width)
         at |= (uint32_t)!!(x & side) << bit++;
      if (side < height)
         at |= (uint32_t)!!(y & side) << bit++;
   }
   return at;
}

int main(void)
{
   static uint8_t texture[SIDE * SIDE * 4], expected[SIDE * SIDE * 4], rows[SIDE * SIDE * 8], back[SIDE * SIDE * 8];
   uint32_t round, i, x, y, parts = 0;

   for (round = 0; round < 20000 && !test_failures; round++)
   {
      const uint32_t width  = 1u << next(7);
      const uint32_t height = 1u << next(7);
      const uint32_t texel  = 1u << next(3);
      const uint32_t part_x = next(width),  part_w = 1 + next(width - part_x);
      const uint32_t part_y = next(height), part_h = 1 + next(height - part_y);
      const uint32_t pitch  = (part_w + next(8)) * texel;

      for (i = 0; i < sizeof(texture); i++)
         texture[i] = expected[i] = (uint8_t)next(256);
      for (i = 0; i < pitch * part_h; i++)
         rows[i] = (uint8_t)next(256);
      for (y = 0; y < part_h; y++)
         for (x = 0; x < part_w; x++)
            memcpy(expected + order(part_x + x, part_y + y, width, height) * texel, rows + y * pitch + x * texel, texel);

      TEST_CHECK(rsx_swizzle_part_write(texture, width, height, part_x, part_y, part_w, part_h, rows, pitch, texel));
      TEST_CHECK(!memcmp(texture, expected, sizeof(texture)));

      memcpy(back, rows, pitch * part_h);
      for (y = 0; y < part_h; y++)
         memset(back + y * pitch, 0, part_w * texel);
      TEST_CHECK(rsx_swizzle_part_read(texture, width, height, part_x, part_y, part_w, part_h, back, pitch, texel));
      TEST_CHECK(!memcmp(back, rows, pitch * part_h));
      parts++;
   }

   memcpy(expected, texture, sizeof(texture));
   TEST_CHECK(!rsx_swizzle_part_write(texture, 48, 32, 0, 0, 1, 1, rows, 4, 4));
   TEST_CHECK(!rsx_swizzle_part_write(texture, 32, 0, 0, 0, 1, 1, rows, 4, 4));
   TEST_CHECK(!rsx_swizzle_part_write(texture, 32, 32, 30, 0, 3, 1, rows, 12, 4));
   TEST_CHECK(!rsx_swizzle_part_write(texture, 32, 32, 33, 0, 1, 1, rows, 4, 4));
   TEST_CHECK(!rsx_swizzle_part_write(texture, 32, 32, 0, 31, 1, 0xFFFFFFFFu, rows, 4, 4));
   TEST_CHECK(!rsx_swizzle_part_write(texture, 32, 32, 0, 0, 1, 1, rows, 4, 3));
   TEST_CHECK(!memcmp(texture, expected, sizeof(texture)));

   printf("test_swizzle_part: %u parts written and read back: %s\n", parts, test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
