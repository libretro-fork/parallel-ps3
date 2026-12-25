/* Words turned to this processor's byte order (Emu/RSX/Common/word_swap.c):
 * each count, in place too, with all that the processor has and with less,
 * nothing written past them, and one bit's difference seen wherever it is.
 * With an argument: how fast. */

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "../../Emu/RSX/Common/word_swap.h"
#include "test_common.h"
#include "test_simd.h"

#define MOST 200

static uint32_t turned(uint32_t v)
{
   return v << 24 | (v & 0xFF00u) << 8 | (v >> 8 & 0xFF00u) | v >> 24;
}

static void speed(int most)
{
   static const uint32_t counts[5] = { 4, 12, 16, 32, 100000 };
   static uint32_t from[100000], to[100000];
   int simd, c, k, differs = 0;
   for (c = 0; c < 5; c++)
      for (simd = 0; simd <= most && simd <= RSX_SIMD_AVX512; simd++)
      {
         const int times     = (int)(200000000u / counts[c]);
         const clock_t start = clock();
         clock_t middle;
         for (k = 0; k < times; k++)
            rsx_words_swap(to, from, counts[c], simd);
         middle = clock();
         for (k = 0; k < times; k++)
            differs += rsx_words_swap_differ(to, from, counts[c], simd);
         printf("%u words, simd %d: %.2f ns, compared %.2f ns\n", (unsigned)counts[c], simd,
               (double)(middle - start) / CLOCKS_PER_SEC * 1e9 / times,
               (double)(clock() - middle) / CLOCKS_PER_SEC * 1e9 / times);
      }
   TEST_CHECK(!differs);
}

int main(int argc, char **argv)
{
   static uint32_t from[MOST + 2], to[MOST + 2];
   const int most = test_simd_level();
   uint32_t count, i;
   int simd;

   (void)argv;
   if (argc > 1)
   {
      speed(most);
      return 0;
   }

   for (i = 0; i < MOST + 2; i++)
      from[i] = i * 0x9E3779B1u + 0x1234567u;

   for (simd = 0; simd <= most; simd++)
      for (count = 0; count < MOST; count++)
      {
         memset(to, 0xA5, sizeof(to));
         rsx_words_swap(to + 1, from + 1, count, simd);
         TEST_CHECK(to[0] == 0xA5A5A5A5u && to[count + 1] == 0xA5A5A5A5u);
         for (i = 1; i <= count; i++)
            TEST_CHECK(to[i] == turned(from[i]));

         TEST_CHECK(!rsx_words_swap_differ(to + 1, from + 1, count, simd));
         for (i = 1; i <= count; i++)
         {
            to[i] ^= (uint32_t)1 << (i + count) % 32;
            TEST_CHECK(rsx_words_swap_differ(to + 1, from + 1, count, simd) == 1);
            TEST_CHECK(to[i] == turned(from[i]));
         }
         TEST_CHECK(!rsx_words_swap_differ(to + 1, from + 1, count, simd));
         TEST_CHECK(to[0] == 0xA5A5A5A5u && to[count + 1] == 0xA5A5A5A5u);

         /* In place */
         rsx_words_swap(to + 1, to + 1, count, simd);
         TEST_CHECK(!memcmp(to + 1, from + 1, count * sizeof(uint32_t)));
         TEST_CHECK(to[0] == 0xA5A5A5A5u && to[count + 1] == 0xA5A5A5A5u);
      }

   if (!test_failures)
      printf("test_word_swap: ok\n");
   return test_failures ? 1 : 0;
}
