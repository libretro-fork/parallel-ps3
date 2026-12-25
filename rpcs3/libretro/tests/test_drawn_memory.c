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
            else if (texel == RSX_DRAWN_Z16F)
            {
               /* 1.0 is 0x7000, each half of it 0x1000 less */
               const double number = (double)((float)z / 16777215.0f);
               double top = 1.0;
               int e = 7;
               unsigned c = 0;
               while (e >= 0 && number < top) { top /= 2; e--; }
               if (e >= 0)
                  c = (unsigned)e << 12 | (unsigned)((number / top - 1) * 4096);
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

/* There and back: what memory has is what it had */
static void back(int texel, uint32_t width, uint32_t across)
{
   static uint32_t memory[4096], host[4096], again[4096];
   const uint32_t size = rsx_drawn_texel_size(texel);
   struct rsx_drawn_picture p;
   uint32_t x, k;

   for (x = 0; x < width * across * size; x++)
      ((uint8_t*)memory)[x] = (uint8_t)rnd();
   if (texel == RSX_DRAWN_Z24FS8)
      for (x = 0; x < width * across; x++)
      {
         /* of numbers from 0.5 to 1.0, whose steps are not finer than 24 bits have */
         ((uint8_t*)memory)[x * 4]     = 0x7E;
         ((uint8_t*)memory)[x * 4 + 1] = (uint8_t)rnd();
      }

   if (texel == RSX_DRAWN_Z16F)
      for (x = 0; x < width * across; x++)
         /* below 1.0, and more than what is taken for nothing */
         ((uint8_t*)memory)[x * 2] = (uint8_t)(0x10 + ((uint8_t*)memory)[x * 2] % 0x60);

   memset(host, 0xA5, sizeof(host));
   rsx_drawn_from_memory(host, memory, size * across, width, texel);
   for (k = width * rsx_drawn_texel_host(texel); k < sizeof(host); k++)
      TEST_CHECK(((uint8_t*)host)[k] == 0xA5);

   if (texel == RSX_DRAWN_Z16F && across == 1)
   {
      uint16_t *words = (uint16_t*)again;
      for (x = 0; x < width; x++)
      {
         const uint8_t *m = (const uint8_t*)memory + x * 2;
         words[x] = (uint16_t)(m[0] << 8 | m[1]);
      }
      rsx_drawn_z16f_words(words, words, width);
      for (x = 0; x < width; x++)
      {
         const double off = words[x] / 65535.0 - (host[x] >> 8) / 16777215.0;
         TEST_CHECK(off < 0.00001 && off > -0.00001);
      }
      words[0] = 0; words[1] = 0x7000; words[2] = 0xFFFF; words[3] = 0x6000;
      rsx_drawn_z16f_words(words, words, 4);
      TEST_CHECK(words[0] == 0 && words[1] == 0xFFFF && words[2] == 0xFFFF && words[3] == 0x8000);
   }

   /* (a texture's words of it, which are in the host's order already, are
    * made the same, with the stencil where a depth buffer has it) */
   if (texel == RSX_DRAWN_Z24FS8 && across == 1)
   {
      for (x = 0; x < width; x++)
      {
         const uint8_t *m = (const uint8_t*)&memory[x];
         again[x] = (uint32_t)m[0] << 24 | (uint32_t)m[1] << 16 | (uint32_t)m[2] << 8 | m[3];
      }
      rsx_drawn_z24f_words(again, again, width);
      for (x = 0; x < width; x++)
         TEST_CHECK(again[x] == (host[x] >> 8 | host[x] << 24));
      again[0] = 0xFFFFFF12u; /* no number */
      again[1] = 0x00000034u;
      again[2] = 0x7F000056u; /* 2.0 */
      rsx_drawn_z24f_words(again, again, 3);
      TEST_CHECK(again[0] == 0x12FFFFFFu && again[1] == 0x34000000u && again[2] == 0x56FFFFFFu);
   }

   /* (depth as a colour has it: as a word of colour) */
   memset(&p, 0, sizeof(p));
   if (texel >= RSX_DRAWN_Z24S8)
      for (x = 0; x < width; x++)
         host[x] = host[x] >> 8 | host[x] << 24;
   p.picture_texels       = host;
   p.picture_row_pitch    = sizeof(host);
   p.picture_scaled_width = p.picture_width = width;
   p.picture_scaled_height = p.picture_height = p.picture_across = p.picture_down = 1;
   p.picture_texel        = texel;
   rsx_drawn_to_memory(again, sizeof(again), &p);
   for (x = 0; x < width; x++)
      TEST_CHECK(!memcmp((uint8_t*)again + x * size, (uint8_t*)memory + x * across * size, size));
}

static int same(float value, uint32_t bits)
{
   uint32_t got;
   memcpy(&got, &value, sizeof(got));
   return got == bits;
}

static void cleared(void)
{
   float c[4];
   uint32_t half;

   TEST_CHECK(rsx_drawn_cleared(c, 0x3F800000u, RSX_DRAWN_WORD1) && same(c[0], 0x3F800000u));
   TEST_CHECK(rsx_drawn_cleared(c, 0x80402010u, RSX_DRAWN_WORD4) && same(c[0], 0x80402010u) && same(c[3], 0x80402010u));
   TEST_CHECK(rsx_drawn_cleared(c, 0x3C00B800u, RSX_DRAWN_HALF4) && c[0] == 1.0f && c[1] == -0.5f && c[2] == 1.0f && c[3] == -0.5f);
   TEST_CHECK(rsx_drawn_cleared(c, 0xFF00FF00u, RSX_DRAWN_HALF1) && c[0] == 0.0f && c[1] == 1.0f);
   TEST_CHECK(!rsx_drawn_cleared(c, 0xFF000000u, RSX_DRAWN_HALF1));
   TEST_CHECK(rsx_drawn_cleared(c, 0xFFFFFFFFu, RSX_DRAWN_BYTES1) && c[0] == 1.0f);
   TEST_CHECK(!rsx_drawn_cleared(c, 0xFF000000u, RSX_DRAWN_BYTES1));
   TEST_CHECK(!rsx_drawn_cleared(c, 0, RSX_DRAWN_Z24S8));

   /* every half that is a number, in order, each a step over the last */
   for (half = 1; half < 0x7C00u; half++)
   {
      float last[4];
      const uint32_t up = half >> 10 ? (half >> 10) - 1 : 0;
      rsx_drawn_cleared(last, (half - 1) << 16 | (half | 0x8000u), RSX_DRAWN_HALF4);
      rsx_drawn_cleared(c, half << 16, RSX_DRAWN_HALF4);
      TEST_CHECK(last[1] == -c[0]);
      TEST_CHECK(half % 1024 == 0 || c[0] - last[0] == (float)((uint32_t)1 << up) / 16777216.0f);
      TEST_CHECK(c[0] > last[0]);
   }

   rsx_drawn_cleared(c, 0x7C00FC00u, RSX_DRAWN_HALF4);
   TEST_CHECK(same(c[0], 0x7F800000u) && same(c[1], 0xFF800000u));
}

int main(void)
{
   static const uint32_t scales[] = { 100, 150, 200, 300, 50 };
   struct rsx_drawn_reads reads;
   int texel, ahead, at;
   unsigned s, i;

   for (texel = 0; texel <= RSX_DRAWN_Z16F; texel++)
      for (s = 0; s < 5; s++)
         for (i = 0; i < 20; i++)
            one(texel, 2 + rnd() % 40, 2 + rnd() % 30, scales[s], 1 + rnd() % 2, 1 + rnd() % 2);

   for (texel = 0; texel <= RSX_DRAWN_Z16F; texel++)
      for (i = 0; i < 40; i++)
         back(texel, 1 + rnd() % 200, 1 + i % 2);

   cleared();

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
