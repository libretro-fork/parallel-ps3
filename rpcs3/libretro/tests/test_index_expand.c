/* A draw's indices written for the GPU (Emu/RSX/Common/index_expand.c)
 * against a plain way to do it, with all that the processor has and with less, and nothing
 * written past the room there is said to be. With an argument: how fast. */

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "../../Emu/RSX/Common/index_expand.h"
#include "test_common.h"
#include "test_simd.h"

#define MOST 300

static unsigned seed = 1;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return seed >> 8; }

static uint32_t get(const uint8_t *at, unsigned size)
{
   return size == 2 ? (uint32_t)at[0] << 8 | at[1]
      : (uint32_t)at[0] << 24 | (uint32_t)at[1] << 16 | (uint32_t)at[2] << 8 | at[3];
}

enum { FAN, QUADS, LOOP, SKIP, COPY, KINDS };

static void one(int kind, unsigned size, uint32_t count, int restarts, uint64_t restart, int simd)
{
   static uint32_t from_words[MOST + 1], to_words[MOST * 3 + 8];
   uint32_t want[MOST * 3], part[MOST];
   uint8_t *from   = (uint8_t*)from_words + (rnd() % 2 ? size : 0);
   uint8_t *to     = (uint8_t*)to_words;
   const uint32_t room = kind == FAN ? rsx_index_fan_count(count) : kind == QUADS ? rsx_index_quads_count(count)
      : kind == LOOP ? rsx_index_loop_count(count, restarts) : count;
   uint32_t i, k, held = 0, wanted = 0, lowest = 0xFFFFFFFFu, highest = 0;
   struct rsx_index_span span;

   for (i = 0; i < count; i++)
   {
      uint32_t v = size == 2 ? rnd() & 0xFFFF : rnd() * 77777u;
      if (restarts && !(rnd() % (1 + count % 9)))
         v = (uint32_t)restart;
      for (k = 0; k < size; k++)
         from[i * size + k] = (uint8_t)(v >> (8 * (size - 1 - k)));
   }

   for (i = 0; i < count && kind == COPY; i++)
   {
      const uint32_t v = get(from + i * size, size);
      want[wanted++]   = v == restart ? (size == 2 ? 0xFFFFu : 0xFFFFFFFFu) : v;
   }

   for (i = 0; i <= count; i++)
   {
      const uint32_t v = i < count ? get(from + i * size, size) : 0;
      if (i < count && v != restart)
      {
         part[held++] = v;
         if (v < lowest)  lowest = v;
         if (v > highest) highest = v;
         continue;
      }

      if (kind == FAN)
         for (k = 2; k < held; k++)
         {
            want[wanted++] = part[0];
            want[wanted++] = part[k - 1];
            want[wanted++] = part[k];
         }
      else if (kind == QUADS)
         for (k = 0; k + 4 <= held; k += 4)
         {
            static const int order[6] = { 0, 1, 2, 2, 3, 0 };
            int n;
            for (n = 0; n < 6; n++)
               want[wanted++] = part[k + order[n]];
         }
      else if (kind == LOOP && held)
      {
         if (wanted)
            want[wanted++] = size == 2 ? 0xFFFFu : 0xFFFFFFFFu;
         for (k = 0; k < held; k++)
            want[wanted++] = part[k];
         want[wanted++] = part[0];
      }
      else if (kind == SKIP)
         for (k = 0; k < held; k++)
            want[wanted++] = part[k];
      held = 0;
   }

   memset(to_words, 0xA5, sizeof(to_words));
   if (kind == FAN)
      rsx_index_fan(to, from, count, size, restart, &span);
   else if (kind == QUADS)
      rsx_index_quads(to, from, count, size, restart, simd, &span);
   else if (kind == LOOP)
      rsx_index_loop(to, from, count, size, restart, &span);
   else if (kind == COPY)
      rsx_index_copy(to, from, count, size, restart, simd, &span);
   else
      rsx_index_skip(to, from, count, size, restart, simd, &span);

   TEST_CHECK(wanted <= room);
   TEST_CHECK(span.index_written == wanted);
   TEST_CHECK(lowest > highest ? span.index_min > span.index_max : span.index_min == lowest && span.index_max == highest);
   for (i = 0; i < wanted; i++)
      TEST_CHECK((size == 2 ? ((uint16_t*)to)[i] : ((uint32_t*)to)[i]) == want[i]);
   for (i = room * size; i < sizeof(to_words); i++)
      TEST_CHECK(to[i] == 0xA5);
}

static void speed(int most)
{
   enum { N = 60000 };
   static uint16_t from[N], to[N * 2];
   static const uint32_t counts[3] = { 24, 300, N };
   static const char *const names[4] = { "quads", "copy", "copy, restarts", "skip" };
   struct rsx_index_span span;
   int kind, simd, c, k;
   uint32_t i;
   for (i = 0; i < N; i++)
      from[i] = (uint16_t)(i % 31 == 30 ? 0xFFFF : i & 0x7FFF);
   for (kind = 0; kind < 4; kind++)
      for (c = 0; c < 3; c++)
         for (simd = 0; simd <= most; simd++)
         {
            const uint32_t n    = counts[c];
            const int     times = (int)(100000000u / n);
            const clock_t start = clock();
            for (k = 0; k < times; k++)
               if (kind == 3)
                  rsx_index_skip(to, from, n, 2, 0xFFFF, simd, &span);
               else if (kind)
                  rsx_index_copy(to, from, n, 2, kind == 1 ? RSX_INDEX_NO_RESTART : 0xFFFF, simd, &span);
               else
                  rsx_index_quads(to, from, n, 2, RSX_INDEX_NO_RESTART, simd, &span);
            printf("%s of %u, simd %d: %.3f ns an index\n", names[kind], (unsigned)n, simd,
                  (double)(clock() - start) / CLOCKS_PER_SEC * 1e9 / times / n);
         }
}

int main(int argc, char **argv)
{
   uint32_t count, generated[600];
   int kind, most, simd, pass;
   unsigned size;

   (void)argv;
   most = test_simd_level();

   if (argc > 1)
   {
      speed(most);
      return 0;
   }

   for (kind = 0; kind < KINDS; kind++)
      for (size = 2; size <= 4; size += 2)
         for (count = 0; count < 200; count++)
            for (simd = 0; simd <= most; simd++)
               for (pass = 0; pass < 4; pass++)
               {
                  one(kind, size, count, 0, RSX_INDEX_NO_RESTART, simd);
                  one(kind, size, count, 1, pass < 2 ? (size == 2 ? 0xFFFFu : 0xFFFFFFFFu) : 7, simd);
               }

   for (count = 0; count < 100; count++)
   {
      uint32_t i;
      memset(generated, 0xA5, sizeof(generated));
      rsx_index_make_fan(generated, count);
      for (i = 0; i < rsx_index_fan_count(count); i++)
         TEST_CHECK(generated[i] == (i % 3 ? i / 3 + i % 3 : 0));
      TEST_CHECK(generated[i] == 0xA5A5A5A5u);
      memset(generated, 0xA5, sizeof(generated));
      rsx_index_make_quads(generated, count);
      for (i = 0; i < rsx_index_quads_count(count); i++)
         TEST_CHECK(generated[i] == i / 6 * 4 + (i % 6 == 5 ? 0 : i % 6 > 2 ? i % 6 - 1 : i % 6));
      TEST_CHECK(generated[i] == 0xA5A5A5A5u);
      memset(generated, 0xA5, sizeof(generated));
      rsx_index_make_loop(generated, count);
      for (i = 0; i <= count; i++)
         TEST_CHECK(generated[i] == (i < count ? i : 0));
      TEST_CHECK(generated[i] == 0xA5A5A5A5u);
   }

   if (!test_failures)
      printf("test_index_expand: ok\n");
   return test_failures ? 1 : 0;
}
