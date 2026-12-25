/* Texels made into ones a GPU takes (Emu/RSX/Common/texture_texels.c),
 * against the plainest way to each: every kind of 16 bits in rows and
 * swizzled, with and without a border; pairs; the blocks of volumes apart
 * and together, with rows that have room between them; and compressed
 * blocks. Nothing is written beside what is to be. */

#include <stdio.h>
#include <string.h>

#include <formats/rdds.h>

#include "../../Emu/RSX/Common/texture_texels.h"
#include "test_common.h"

#define ROOM 0x100000

static uint8_t from[ROOM], to[ROOM], want[ROOM];
static unsigned seed = 1;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return seed >> 8; }

static uint32_t up5(uint32_t v) { return (v * 527 + 23) >> 6; }
static uint32_t up6(uint32_t v) { return (v * 259 + 33) >> 6; }
static uint32_t four(uint32_t b, uint32_t g, uint32_t r, uint32_t a) { return b | (g << 8) | (r << 16) | (a << 24); }

static uint32_t made(uint32_t v, unsigned kind)
{
   switch (kind)
   {
      case RSX_TEXELS_R6G5B5_R5G6B5: return (v & 0xF81F) | ((v & 0x3E0) << 1);
      case RSX_TEXELS_R5G6B5:        return four(up5(v & 31), up6((v >> 5) & 63), up5(v >> 11), 255);
      case RSX_TEXELS_R6G5B5:        return four(up5(v & 31), up5((v >> 5) & 31), up6(v >> 10), 255);
      case RSX_TEXELS_A4R4G4B4:      return four(((v >> 4) & 15) * 17, ((v >> 8) & 15) * 17, (v >> 12) * 17, (v & 15) * 17);
      case RSX_TEXELS_A1R5G5B5:      return four(up5(v & 31), up5((v >> 5) & 31), up5((v >> 10) & 31), v >> 15 ? 255 : 0);
      case RSX_TEXELS_D1R5G5B5:      return four(up5(v & 31), up5((v >> 5) & 31), up5((v >> 10) & 31), 255);
      default:                       return four(up5((v >> 1) & 31), up5((v >> 6) & 31), up5(v >> 11), v & 1 ? 255 : 0);
   }
}

static uint32_t up2(uint32_t v) { uint32_t p = 1; while (p < v) p *= 2; return p; }

/* A swizzled texel's place, bit by bit */
static uint32_t place(uint32_t x, uint32_t y, uint32_t z, uint32_t w, uint32_t h, uint32_t d)
{
   uint32_t at = 0, shift = 0, bit;
   for (bit = 1; bit < w || bit < h || bit < d; bit *= 2)
   {
      if (bit < w) at |= (uint32_t)!!(x & bit) << shift++;
      if (bit < h) at |= (uint32_t)!!(y & bit) << shift++;
      if (bit < d) at |= (uint32_t)!!(z & bit) << shift++;
   }
   return at;
}

static void begin(struct rsx_texture_texels *t, size_t to_pitch, size_t from_pitch, uint32_t w, uint32_t h, uint32_t d, uint32_t border)
{
   unsigned i;
   for (i = 0; i < ROOM; i++)
      from[i] = (uint8_t)rnd();
   memset(to, 0xCD, ROOM);
   memset(want, 0xCD, ROOM);
   t->texels_from       = from;
   t->texels_to         = to;
   t->texels_to_pitch   = to_pitch;
   t->texels_from_pitch = from_pitch;
   t->texels_width      = w;
   t->texels_height     = h;
   t->texels_depth      = d;
   t->texels_border     = border;
}

int main(void)
{
   struct rsx_texture_texels t;
   unsigned round, wrong = 0;
   uint32_t x, y, z, k;

   for (round = 0; round < 400; round++)
   {
      const unsigned kind     = round % 7;
      const int swizzled      = (round / 7) & 1;
      const uint32_t size     = kind == RSX_TEXELS_R6G5B5_R5G6B5 ? 2 : 4;
      const uint32_t border   = rnd() % 3 ? 0 : (swizzled ? 4 : 1);
      const uint32_t w        = round % 50 == 7 ? 600 : 1 + rnd() % 70;
      const uint32_t h        = 1 + rnd() % 40, d = 1 + (rnd() % 3 ? 0 : rnd() % 5);
      const size_t to_pitch   = ((size_t)w * size + 255) & ~(size_t)255;
      const size_t from_pitch = (size_t)(w + border * 2 + rnd() % 9) * 2;
      const uint32_t pw = up2(w + border * 2), ph = up2(h + border * 2), pd = up2(d);

      begin(&t, to_pitch, from_pitch, w, h, d, border);
      for (z = 0; z < d; z++)
         for (y = 0; y < h; y++)
            for (x = 0; x < w; x++)
            {
               const size_t at  = swizzled ? (size_t)place(x + border, y + border, z, pw, ph, pd) * 2
                  : (z * (size_t)(h + border * 2) + y + border) * from_pitch + (x + border) * 2;
               const uint32_t v = made(((uint32_t)from[at] << 8) | from[at + 1], kind);
               uint8_t *out     = want + (z * (size_t)h + y) * to_pitch + (size_t)x * size;
               for (k = 0; k < size; k++)
                  out[k] = (uint8_t)(v >> (k * 8));
            }
      rsx_texels_convert(&t, (enum rsx_texels_kind)kind, swizzled);
      wrong += memcmp(to, want, ROOM) != 0;
   }
   TEST_CHECK(!wrong);

   for (round = 0; round < 40; round++)
   {
      const uint32_t w = 1 + rnd() % 60, h = 1 + rnd() % 40;
      const int blue   = round & 1;
      begin(&t, 512, 256, w, h, 1, 0);
      for (y = 0; y < h; y++)
         for (x = 0; x < w; x++)
         {
            const uint8_t *f = from + y * 256 + x * 4;
            uint8_t *o       = want + y * 512 + x * 8;
            o[0] = o[4] = f[blue ? 0 : 1];
            o[1] = o[5] = f[blue ? 2 : 3];
            o[2]        = f[blue ? 1 : 0];
            o[6]        = f[blue ? 3 : 2];
            o[3] = o[7] = 255;
         }
      rsx_texels_pairs(&t, blue);
      TEST_CHECK(!memcmp(to, want, ROOM));
   }

   for (round = 0; round < 80; round++)
   {
      const uint32_t w = 1 + rnd() % 20, h = 1 + rnd() % 20, d = 2 + rnd() % 14, bytes = round & 1 ? 8 : 16;
      const size_t pitch = round & 2 ? ((size_t)w * bytes + 255) & ~(size_t)255 : (size_t)w * bytes;

      begin(&t, pitch, 0, w, h, d, 0);
      for (z = 0; z < d; z++)
      {
         const uint32_t first = z / 4 * 4, group = d - first < 4 ? d - first : 4;
         for (y = 0; y < h; y++)
            for (x = 0; x < w; x++)
               memcpy(want + (z * h + y) * pitch + x * bytes,
                     from + ((size_t)first * w * h + ((size_t)y * w + x) * group + (z - first)) * bytes, bytes);
      }
      rsx_texels_volume_apart(&t, bytes);
      TEST_CHECK(!memcmp(to, want, ROOM));

      /* and back it is what it was */
      memcpy(want, from, (size_t)w * h * d * bytes);
      memset(want + (size_t)w * h * d * bytes, 0xCD, ROOM - (size_t)w * h * d * bytes);
      memcpy(from, to, ROOM);
      memset(to, 0xCD, ROOM);
      t.texels_from_pitch = pitch;
      rsx_texels_volume_together(&t, bytes);
      TEST_CHECK(!memcmp(to, want, ROOM));
   }

   for (round = 1; round <= 3; round++)
   {
      const uint32_t w = 5, h = 7, bytes = round == 1 ? 8 : 16;
      uint8_t block[64];
      begin(&t, 256, 128, w, h, 1, 0);
      for (y = 0; y < h; y++)
         for (x = 0; x < w; x++)
         {
            const uint8_t *f = from + y * 128 + x * bytes;
            if (round == 1)      rdds_decode_block_bc1_bgra(f, block, 16);
            else if (round == 2) rdds_decode_block_bc2_bgra(f, block, 16);
            else                 rdds_decode_block_bc3_bgra(f, block, 16);
            for (k = 0; k < 4; k++)
               memcpy(want + (y * 4 + k) * 256 + x * 16, block + k * 16, 16);
         }
      rsx_texels_blocks(&t, round);
      TEST_CHECK(!memcmp(to, want, ROOM));
   }

   {
      /* 1.0 and 0.5 the console's way, nothing, and the stencil */
      static const uint32_t depth24[3] = { 0x7F000012u, 0x7E0000FFu, 0x00000080u };
      static const uint16_t depth16[4] = { 0x7000, 0x6000, 0, 0x6800 };
      union { uint32_t words[6]; float numbers[6]; } made;
      rsx_texels_depth24f(made.words, depth24, 3);
      TEST_CHECK(made.numbers[0] == 1.0f && made.words[1] == 0x12 && made.numbers[2] == 0.5f && made.words[3] == 0xFF &&
            made.numbers[4] == 0.0f && made.words[5] == 0x80);
      rsx_texels_depth16f(made.words, depth16, 4);
      TEST_CHECK(made.numbers[0] == 1.0f && made.numbers[1] == 0.5f && made.numbers[2] == 0.0f && made.numbers[3] == 0.75f);
   }

   printf("test_texture_texels: 400 levels of seven kinds, %u wrong; pairs, volumes both ways and blocks: %s\n",
         wrong, test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
