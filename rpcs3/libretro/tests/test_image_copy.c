/* The 2D unit's copies (Emu/RSX/Common/image_copy.c) against a copy made
 * texel by texel the way the core makes them in memory: mirrored first,
 * then scaled (the nearest texel), then clipped. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"
#include "../../Emu/RSX/Common/image_copy.h"

#define BUFFER_W 96
#define BUFFER_H 72

static uint32_t next(uint32_t *seed)
{
   *seed = *seed * 1664525u + 1013904223u;
   return *seed >> 8;
}

/* Two pictures in the same rows, against a map of their bytes */
static void apart(void)
{
   static uint8_t map[4096];
   uint32_t seed = 7, round, x, y, both = 0, beside = 0;
   for (round = 0; round < 50000; round++)
   {
      const uint32_t pitch = 8 + next(&seed) % 56;
      const uint32_t aw = next(&seed) % (pitch + 1), ah = next(&seed) % 12, a = next(&seed) % 512;
      const uint32_t bw = next(&seed) % (pitch + 1), bh = next(&seed) % 12, b = next(&seed) % 512;
      bool meet = false;
      memset(map, 0, sizeof(map));
      for (y = 0; y < ah; y++)
         for (x = 0; x < aw; x++)
            map[a + y * pitch + x] = 1;
      for (y = 0; y < bh; y++)
         for (x = 0; x < bw; x++)
            meet = meet || map[b + y * pitch + x];
      TEST_CHECK(rsx_image_apart(a, aw, ah, b, bw, bh, pitch) == !meet);
      both   += meet;
      beside += !meet;
   }
   TEST_CHECK(both > 1000 && beside > 1000);
   TEST_CHECK(!rsx_image_apart(0, 65, 2, 64, 1, 1, 64));
   TEST_CHECK(rsx_image_apart(0, 32, 4, 224, 5000, 1, 64));
   TEST_CHECK(!rsx_image_apart(0, 32, 4, 223, 5000, 1, 64));
}

/* What a buffer is drawn at, and where its texels are then */
static void scales(void)
{
   uint32_t percent, x, w;

   TEST_CHECK(rsx_image_scale_of(1280, 720, 200, 16) == 200);
   TEST_CHECK(rsx_image_scale_of(1280, 720, 0, 16) == 100);
   TEST_CHECK(rsx_image_scale_of(16, 16, 200, 16) == 100);
   TEST_CHECK(rsx_image_scale_of(17, 1, 200, 16) == 200);
   TEST_CHECK(rsx_image_scale_of(4096, 64, 400, 16) == 400);
   TEST_CHECK(rsx_image_scale_of(4096, 64, 500, 16) == 100);
   TEST_CHECK(rsx_image_scaled(77, 100) == 77 && rsx_image_scaled(77, 150) == 115);
   TEST_CHECK(rsx_image_scaled_side(1, 25) == 1 && rsx_image_scaled_side(720, 200) == 1440);

   /* parts side by side leave nothing between them and stay within */
   for (percent = 25; percent <= 800; percent += 25)
      for (x = 0; x < 300; x += 7)
         for (w = 1; x + w <= 300; w += 13)
            TEST_CHECK(rsx_image_scaled(x, percent) <= rsx_image_scaled(x + w, percent)
                  && rsx_image_scaled(x + w, percent) <= rsx_image_scaled_side(300, percent));
}

int main(void)
{
   uint32_t seed = 1, i, x, y, at_x, at_y;
   unsigned exact = 0, scaled = 0, mirrored = 0, none = 0, wrong = 0;

   for (i = 0; i < 200000; i++)
   {
      struct rsx_image_copy copy;
      struct rsx_image_region region;
      uint32_t from_x = next(&seed) % BUFFER_W, from_y = next(&seed) % BUFFER_H;
      bool found;

      memset(&copy, 0, sizeof(copy));
      copy.copy_width         = 1 + next(&seed) % BUFFER_W;
      copy.copy_height        = 1 + next(&seed) % BUFFER_H;
      copy.copy_scaled_width  = copy.copy_width;
      copy.copy_scaled_height = copy.copy_height;
      if (next(&seed) & 1)
      {
         copy.copy_scaled_width  = 1 + next(&seed) % (2 * BUFFER_W);
         copy.copy_scaled_height = 1 + next(&seed) % (2 * BUFFER_H);
      }
      copy.copy_mirror_x    = !(next(&seed) % 4);
      copy.copy_mirror_y    = !(next(&seed) % 4);
      copy.copy_clip_x      = (next(&seed) & 1) ? next(&seed) % BUFFER_W : 0;
      copy.copy_clip_y      = (next(&seed) & 1) ? next(&seed) % BUFFER_H : 0;
      copy.copy_clip_width  = 1 + next(&seed) % (2 * BUFFER_W);
      copy.copy_clip_height = 1 + next(&seed) % (2 * BUFFER_H);

      found = rsx_image_region_of(&copy, from_x, from_y, BUFFER_W, BUFFER_H, &region);
      if (!found)
      {
         none++;
         /* only when there is nothing: the clip past the image, or an
          * exact copy that starts past the buffer */
         if (     copy.copy_clip_x < copy.copy_scaled_width && copy.copy_clip_y < copy.copy_scaled_height
               && from_x + copy.copy_clip_x < BUFFER_W && from_y + copy.copy_clip_y < BUFFER_H)
            wrong++;
         continue;
      }
      if (region.region_exact)
         exact++;
      else
         scaled++;
      if (copy.copy_mirror_x || copy.copy_mirror_y)
         mirrored++;
      if (     region.region_width > copy.copy_clip_width || region.region_height > copy.copy_clip_height
            || copy.copy_clip_x + region.region_width > copy.copy_scaled_width
            || copy.copy_clip_y + region.region_height > copy.copy_scaled_height)
         wrong++;

      for (y = 0; y < region.region_height; y += 5)
         for (x = 0; x < region.region_width; x += 5)
         {
            /* the texel in memory's order */
            double along  = (x + copy.copy_clip_x + 0.5) * copy.copy_width  / copy.copy_scaled_width;
            double down   = (y + copy.copy_clip_y + 0.5) * copy.copy_height / copy.copy_scaled_height;
            double want_x = from_x + (copy.copy_mirror_x ? copy.copy_width - along : along);
            double want_y = from_y + (copy.copy_mirror_y ? 1.0 - down : down);
            /* and what a rectangle drawn with those edges reads there */
            double got_x  = region.region_left + (region.region_right  - region.region_left) * (x + 0.5) / region.region_width;
            double got_y  = region.region_top  + (region.region_bottom - region.region_top)  * (y + 0.5) / region.region_height;
            if (got_x - want_x > 0.001 || want_x - got_x > 0.001 || got_y - want_y > 0.001 || want_y - got_y > 0.001)
               wrong++;
            if (region.region_exact && (region.region_x + x + 0.5 != want_x || region.region_y + y + 0.5 != want_y
                     || region.region_x + x >= BUFFER_W || region.region_y + y >= BUFFER_H))
               wrong++;
         }
   }
   TEST_CHECK(wrong == 0);
   TEST_CHECK(exact > 1000 && scaled > 1000 && mirrored > 1000 && none > 0);

   TEST_CHECK(rsx_image_texel_at(0xC0000000u, 0xC0000000u, 5120, 4, 1280, 720, &at_x, &at_y) && at_x == 0 && at_y == 0);
   TEST_CHECK(rsx_image_texel_at(0xC0000000u + 60 * 5120 + 1024 * 4, 0xC0000000u, 5120, 4, 1280, 720, &at_x, &at_y) && at_x == 1024 && at_y == 60);
   TEST_CHECK(!rsx_image_texel_at(0xC0000000u + 720 * 5120, 0xC0000000u, 5120, 4, 1280, 720, &at_x, &at_y));
   TEST_CHECK(!rsx_image_texel_at(0xC0000000u + 1280 * 4, 0xC0000000u, 8192, 4, 1280, 720, &at_x, &at_y));
   TEST_CHECK(!rsx_image_texel_at(0xC0000002u, 0xC0000000u, 5120, 4, 1280, 720, &at_x, &at_y));
   TEST_CHECK(rsx_image_texel_at(0xC0000000u + 3 * 2560 + 7 * 2, 0xC0000000u, 2560, 2, 1280, 720, &at_x, &at_y) && at_x == 7 && at_y == 3);
   TEST_CHECK(rsx_image_texel_at(0xC0000000u + 3 * 10240 + 7 * 8, 0xC0000000u, 10240, 8, 1280, 720, &at_x, &at_y) && at_x == 7 && at_y == 3);
   TEST_CHECK(!rsx_image_texel_at(0xC0000004u, 0xC0000000u, 10240, 8, 1280, 720, &at_x, &at_y));
   TEST_CHECK(!rsx_image_texel_at(0xBFFFFFFCu, 0xC0000000u, 5120, 4, 1280, 720, &at_x, &at_y));

   apart();
   scales();

   printf("test_image_copy: %u exact, %u scaled, %u mirrored, %u of nothing, %u wrong: %s\n",
         exact, scaled, mirrored, none, wrong, test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
