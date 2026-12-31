/* Emu/CPU/sse2neon.h on ARM64: what the SPU interpreter counts on being as
 * SSE2 has it - a shift by an expression, and what becomes of a float that no
 * 32-bit integer is near. Run by check-arm64, and natively on ARM64. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "../../Emu/CPU/sse2neon.h"

static int failures = 0;

static void check(const char *what, unsigned int count, __m128i got, int32_t want)
{
   int32_t lanes[4];
   memcpy(lanes, &got, sizeof(lanes));
   if (lanes[0] == want && lanes[1] == want && lanes[2] == want && lanes[3] == want)
      return;
   printf("%s %u: %08x, not %08x\n", what, count, (unsigned int)lanes[0], (unsigned int)want);
   failures++;
}

int main(void)
{
   static const int32_t from[6] = { 0, 1, -1, 0x7fffffff, INT32_MIN, 0x12345678 };
   static const struct { float real; int32_t whole; } reals[9] = {
      { 0.0f, 0 }, { 1.9f, 1 }, { -1.9f, -1 }, { 2147483520.0f, 2147483520 }, { -2147483648.0f, INT32_MIN },
      { 2147483648.0f, INT32_MIN }, { 1e30f, INT32_MIN }, { -1e30f, INT32_MIN }, { 0.0f, INT32_MIN } };
   unsigned int i, count;

   for (i = 0; i < 6; i++)
      for (count = 0; count < 128; count++)
      {
         const __m128i a = _mm_set1_epi32(from[i]);
         const unsigned int right = (0 - count) & 0x3f;
         check("srai", count, _mm_srai_epi32(a, (int)((0 - count) & 0x3f)), from[i] < 0 ? ~(int32_t)((uint32_t)~from[i] >> (right > 31 ? 31 : right)) : (int32_t)((uint32_t)from[i] >> (right > 31 ? 31 : right)));
         check("srai", count, _mm_srai_epi32(a, 0 - (int)count & 0x3f), from[i] < 0 ? ~(int32_t)((uint32_t)~from[i] >> (right > 31 ? 31 : right)) : (int32_t)((uint32_t)from[i] >> (right > 31 ? 31 : right)));
         check("srli", count, _mm_srli_epi32(a, 0 - (int)count & 0x3f), right > 31 ? 0 : (int32_t)((uint32_t)from[i] >> right));
         check("slli", count, _mm_slli_epi32(a, (int)(count & 0x3f)), (count & 0x3f) > 31 ? 0 : (int32_t)((uint32_t)from[i] << (count & 0x3f)));
      }

   for (i = 0; i < 9; i++)
   {
      __m128 a = _mm_set1_ps(reals[i].real);
      if (i == 8)
         a = _mm_castsi128_ps(_mm_set1_epi32(0x7fc00000)); /* no number */
      check("cvttps", i, _mm_cvttps_epi32(a), reals[i].whole);
   }

   if (failures)
      return 1;
   printf("sse2neon: shifts and conversions are SSE2's\n");
   return 0;
}
