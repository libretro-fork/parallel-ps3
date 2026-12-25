/* What was drawn put into the console's memory, and which pictures are kept
 * in mind (Emu/RSX/Common/drawn_memory.c), against the plain way to do it. */

#include <stdlib.h>
#include <string.h>

#include "../../Emu/RSX/Common/drawn_memory.h"
#include "test_common.h"

static unsigned seed = 1;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return seed >> 8; }

static void one(int texel, uint32_t width, uint32_t height, uint32_t scale, uint32_t across, uint32_t down)
{
   static uint8_t from[1 << 20];
   static uint32_t to_words[1 << 18];
   static uint8_t want[1 << 20];
   uint8_t *to = (uint8_t*)to_words;
   const uint32_t size  = rsx_drawn_texel_size(texel);
   const uint32_t unit  = texel >= RSX_DRAWN_R5G6B5 ? 4 : size;
   const uint32_t part  = texel == RSX_DRAWN_BYTES1 ? 1 : (texel == RSX_DRAWN_WORD1 || texel == RSX_DRAWN_WORD4) ? 4 : 2;
   const uint32_t pitch = width * across * size + 16;
   static uint8_t stencil[1 << 20];
   struct rsx_drawn_picture p;
   const int apart = texel >= RSX_DRAWN_Z24S8 && rnd() % 2;
   uint32_t x, y, k;

   p.picture_scaled_width  = width * scale / 100;
   p.picture_scaled_height = height * scale / 100;
   p.picture_row_pitch     = (p.picture_scaled_width * unit + 255) & ~(size_t)255;
   p.picture_width  = width;
   p.picture_height = height;
   p.picture_across = across;
   p.picture_down   = down;
   p.picture_texel  = texel;
   p.picture_texels = from;
   p.picture_stencil       = apart ? stencil : NULL;
   p.picture_stencil_pitch = p.picture_row_pitch / 4 + 3;
   for (x = 0; apart && x < p.picture_stencil_pitch * p.picture_scaled_height; x++)
      stencil[x] = (uint8_t)rnd();
   for (x = 0; x < p.picture_row_pitch * p.picture_scaled_height; x++)
      from[x] = (uint8_t)rnd();
   memset(to, 0xA5, pitch * height * down);
   memset(want, 0xA5, pitch * height * down);

   for (y = 0; y < height * down; y++)
      for (x = 0; x < width * across; x++)
      {
         const uint32_t sx = ((x / across) * 2 + 1) * p.picture_scaled_width / (width * 2);
         const uint32_t sy = ((y / down) * 2 + 1) * p.picture_scaled_height / (height * 2);
         const uint8_t *f = from + sy * p.picture_row_pitch + sx * unit;
         uint8_t *t = want + y * pitch + x * size;
         if (texel < RSX_DRAWN_R5G6B5)
            for (k = 0; k < size; k++)
               t[k] = f[k / part * part + part - 1 - k % part];
         else if (texel >= RSX_DRAWN_Z24S8)
         {
            const uint32_t z = f[0] | (uint32_t)f[1] << 8 | (uint32_t)f[2] << 16;
            const uint8_t s = apart ? stencil[sy * p.picture_stencil_pitch + sx] : f[3];
            if (texel == RSX_DRAWN_Z16)
            {
               const unsigned c = (unsigned)(z / 16777215.0 * 65535.0 + 0.5);
               t[0] = (uint8_t)(c >> 8);
               t[1] = (uint8_t)c;
            }
            else
            {
               uint32_t v = z;
               if (texel == RSX_DRAWN_Z24FS8)
               {
                  const float number = (float)z / 16777215.0f;
                  memcpy(&v, &number, 4);
                  v >>= 7;
               }
               t[0] = (uint8_t)(v >> 16);
               t[1] = (uint8_t)(v >> 8);
               t[2] = (uint8_t)v;
               t[3] = s;
            }
         }
         else
         {
            const int wide = texel == RSX_DRAWN_R5G6B5;
            const unsigned r = (unsigned)(f[2] / 255.0 * 31 + 0.5), g = (unsigned)(f[1] / 255.0 * (wide ? 63 : 31) + 0.5),
                  b = (unsigned)(f[0] / 255.0 * 31 + 0.5);
            const unsigned c = wide ? (r << 11 | g << 5 | b) : ((unsigned)(f[3] >> 7) << 15 | r << 10 | g << 5 | b);
            t[0] = (uint8_t)(c >> 8);
            t[1] = (uint8_t)c;
         }
      }
   rsx_drawn_to_memory(to, pitch, &p);
   TEST_CHECK(!memcmp(to, want, pitch * height * down));
}

int main(void)
{
   static const uint32_t scales[] = { 100, 150, 200, 300, 50 };
   struct rsx_drawn_reads reads;
   int texel, ahead, at;
   unsigned s, i;

   for (texel = 0; texel <= RSX_DRAWN_Z16; texel++)
      for (s = 0; s < 5; s++)
         for (i = 0; i < 20; i++)
            one(texel, 2 + rnd() % 40, 2 + rnd() % 30, scales[s], 1 + rnd() % 2, 1 + rnd() % 2);

   memset(&reads, 0, sizeof(reads));
   TEST_CHECK(rsx_drawn_reads_drawn(&reads, 0x1000, &ahead) == -1);
   at = (int)rsx_drawn_reads_asked(&reads, 0x1000);
   for (i = 1; i < RSX_DRAWN_READS_ASK; i++)
      TEST_CHECK(rsx_drawn_reads_drawn(&reads, 0x1000, &ahead) == at && ahead);
   /* left to be asked for, which it is */
   TEST_CHECK(rsx_drawn_reads_drawn(&reads, 0x1000, &ahead) == at && !ahead);
   TEST_CHECK((int)rsx_drawn_reads_asked(&reads, 0x1000) == at);
   for (i = 1; i < RSX_DRAWN_READS_ASK; i++)
      TEST_CHECK(rsx_drawn_reads_drawn(&reads, 0x1000, &ahead) == at && ahead);
   /* and once is not */
   TEST_CHECK(rsx_drawn_reads_drawn(&reads, 0x1000, &ahead) == at && !ahead);
   TEST_CHECK(rsx_drawn_reads_drawn(&reads, 0x1000, &ahead) == -1);
   TEST_CHECK(!reads.reads_count);
   /* more than there is room for: the one unused longest goes */
   for (i = 0; i < RSX_DRAWN_READS; i++)
      rsx_drawn_reads_asked(&reads, 0x2000 + i * 0x100);
   rsx_drawn_reads_asked(&reads, 0x2000);
   rsx_drawn_reads_asked(&reads, 0x9000);
   TEST_CHECK(reads.reads_count == RSX_DRAWN_READS);
   TEST_CHECK(rsx_drawn_reads_drawn(&reads, 0x2000, &ahead) >= 0);
   TEST_CHECK(rsx_drawn_reads_drawn(&reads, 0x2100, &ahead) == -1);
   printf("test_drawn_memory: %s\n", test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
