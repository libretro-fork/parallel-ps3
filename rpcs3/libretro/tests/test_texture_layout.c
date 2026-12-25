/* Where the levels of a texture are (Emu/RSX/Common/texture_layout.c): each
 * begins where the one before ends, a cube's faces at 128 bytes, the size is
 * the end of the last, and levels known from the console. */

#include <stdio.h>
#include <string.h>

#include "../../Emu/RSX/Common/texture_layout.h"
#include "test_common.h"

static unsigned seed = 1;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return seed >> 8; }

static struct rsx_texture_shape shape_of(uint32_t w, uint32_t h, uint32_t d, uint32_t levels, uint32_t faces,
      uint32_t pitch, uint32_t bytes, uint32_t bw, uint32_t bh, int swizzled, int border)
{
   struct rsx_texture_shape s;
   s.shape_width        = w;
   s.shape_height       = h;
   s.shape_depth        = d;
   s.shape_levels       = levels;
   s.shape_faces        = faces;
   s.shape_pitch        = pitch;
   s.shape_block_bytes  = bytes;
   s.shape_block_width  = bw;
   s.shape_block_height = bh;
   s.shape_swizzled     = swizzled;
   s.shape_border       = border;
   return s;
}

int main(void)
{
   struct rsx_texture_shape s;
   struct rsx_texture_place p;
   unsigned round;
   uint32_t face, level;

   /* a swizzled cube of 16 by 16, all levels: 1364 bytes a face, at 1408 */
   s = shape_of(16, 16, 1, 5, 6, 0, 4, 1, 1, 1, 0);
   TEST_CHECK(rsx_texture_shape_size(&s) == 1408 * 5 + 1364);
   s.shape_faces = 1;
   TEST_CHECK(rsx_texture_shape_size(&s) == 1364);
   /* compressed, with sides that are no powers of two: 5, 3 and 2 blocks */
   s = shape_of(20, 20, 1, 3, 1, 0, 8, 4, 4, 1, 0);
   TEST_CHECK(rsx_texture_shape_size(&s) == (25 + 9 + 4) * 8);
   /* rows, with a border */
   s = shape_of(64, 32, 1, 2, 1, 512, 4, 1, 1, 0, 1);
   TEST_CHECK(rsx_texture_shape_size(&s) == 512 * (34 + 18));
   /* swizzled, with a border: 16 by 16 is 32 by 32 */
   s = shape_of(16, 16, 1, 1, 1, 0, 2, 1, 1, 1, 1);
   rsx_texture_place_first(&s, &p);
   TEST_CHECK(p.place_pitch == 32 && p.place_border == 4 && p.place_size == 32 * 32 * 2);
   s.shape_height = 0;
   TEST_CHECK(!rsx_texture_shape_size(&s));

   for (round = 0; round < 5000; round++)
   {
      static const uint32_t kinds[6][3] = { { 1, 1, 1 }, { 2, 1, 1 }, { 4, 1, 1 }, { 4, 2, 1 }, { 8, 4, 4 }, { 16, 4, 4 } };
      const uint32_t *kind = kinds[rnd() % 6];
      const uint32_t w = 1 + rnd() % 600, h = 1 + rnd() % 600, d = rnd() % 4 ? 1 : 1 + rnd() % 9;
      const uint32_t levels = 1 + rnd() % 10, faces = d == 1 && !(rnd() % 4) ? 6 : 1;
      const int swizzled = (int)(rnd() & 1), border = kind[2] == 1 && !(rnd() % 4);
      const uint32_t pitch = ((w + kind[1] - 1) / kind[1] + 2) * kind[0] + rnd() % 5 * 64;
      uint32_t end = 0;

      s = shape_of(w, h, d, levels, faces, pitch, kind[0], kind[1], kind[2], swizzled, border);
      rsx_texture_place_first(&s, &p);
      for (face = 0; face < faces; face++)
      {
         if (face)
         {
            rsx_texture_place_face(&s, &p);
            if (swizzled)
               end = (end + 127) / 128 * 128;
         }
         for (level = 0; level < levels; level++)
         {
            const uint32_t lw = w >> level ? w >> level : 1, lh = h >> level ? h >> level : 1, ld = d >> level ? d >> level : 1;
            const uint32_t across = (lw + kind[1] - 1) / kind[1], down = (lh + kind[2] - 1) / kind[2];
            if (level)
               rsx_texture_place_level(&s, &p);
            TEST_CHECK(p.place_offset == end);
            TEST_CHECK(p.place_width == lw && p.place_height == lh && p.place_depth == ld);
            TEST_CHECK(p.place_blocks_across == across && p.place_blocks_down == down);
            TEST_CHECK(p.place_pitch >= across + p.place_border * 2);
            TEST_CHECK(p.place_size >= p.place_pitch * kind[0] * (down + p.place_border * 2) * ld);
            if (swizzled && !border)
               TEST_CHECK(p.place_size == across * kind[0] * down * ld);
            if (!swizzled)
               TEST_CHECK(p.place_size == pitch * (down + p.place_border * 2) * ld);
            end = p.place_offset + p.place_size;
         }
      }
      TEST_CHECK(rsx_texture_shape_size(&s) == end);
   }

   printf("test_texture_layout: 5000 textures: %s\n", test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
