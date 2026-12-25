/* Words in this processor's byte order (word_swap.h) */

#include "word_swap.h"

#if defined(_M_X64) || defined(__x86_64__)
#define WORDS_X86
#include <immintrin.h>
#if defined(_MSC_VER) && !defined(__clang__)
#define WORDS_SSE41_FUNC
#define WORDS_AVX2_FUNC
#define WORDS_AVX512_FUNC
#else
#define WORDS_SSE41_FUNC  __attribute__((__target__("sse4.1")))
#define WORDS_AVX2_FUNC   __attribute__((__target__("avx2")))
#define WORDS_AVX512_FUNC __attribute__((__target__("avx512f,avx512bw,avx512dq,avx512cd,avx512vl")))
#endif
#endif

#define WORDS_SWAP32(v) (((v) << 24) | (((v) & 0xFF00u) << 8) | (((v) >> 8) & 0xFF00u) | ((v) >> 24))

static void words_swap(uint32_t *to, const uint32_t *from, uint32_t count)
{
   uint32_t i;
   for (i = 0; i < count; i++)
   {
      const uint32_t v = from[i];
      to[i] = WORDS_SWAP32(v);
   }
}

static int words_swap_differ(uint32_t *to, const uint32_t *from, uint32_t count)
{
   uint32_t i, other = 0;
   for (i = 0; i < count; i++)
   {
      const uint32_t v = WORDS_SWAP32(from[i]);
      other |= v ^ to[i];
      to[i]  = v;
   }
   return other != 0;
}

#ifdef WORDS_X86

/* The last ones, less than a vector's or not, are read as a whole vector
 * that ends where they do. It is read before anything is written, so it is
 * right where to is from, and written last, over some that are there
 * already with the same. */

#define WORDS_ORDER_128 _mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3)
#define WORDS_128(at)   _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(at)), order)
#define WORDS_256(at)   _mm256_shuffle_epi8(_mm256_loadu_si256((const __m256i*)(at)), order)
#define WORDS_AT128(at) _mm_loadu_si128((const __m128i*)(at))
#define WORDS_AT256(at) _mm256_loadu_si256((const __m256i*)(at))

/* count: 4 or more */
WORDS_SSE41_FUNC static void words_swap_sse41(uint32_t *to, const uint32_t *from, uint32_t count)
{
   const __m128i order = WORDS_ORDER_128;
   const __m128i last  = WORDS_128(from + count - 4);
   uint32_t i;

   for (i = 0; count - i > 4; i += 4)
      _mm_storeu_si128((__m128i*)(to + i), WORDS_128(from + i));

   _mm_storeu_si128((__m128i*)(to + count - 4), last);
}

WORDS_SSE41_FUNC static int words_swap_differ_sse41(uint32_t *to, const uint32_t *from, uint32_t count)
{
   const __m128i order = WORDS_ORDER_128;
   const __m128i last  = WORDS_128(from + count - 4);
   __m128i other       = _mm_xor_si128(last, WORDS_AT128(to + count - 4));
   uint32_t i;

   for (i = 0; count - i > 4; i += 4)
   {
      const __m128i v = WORDS_128(from + i);
      other = _mm_or_si128(other, _mm_xor_si128(v, WORDS_AT128(to + i)));
      _mm_storeu_si128((__m128i*)(to + i), v);
   }

   _mm_storeu_si128((__m128i*)(to + count - 4), last);
   return !_mm_testz_si128(other, other);
}

/* count: 8 or more */
WORDS_AVX2_FUNC static void words_swap_avx2(uint32_t *to, const uint32_t *from, uint32_t count)
{
   const __m256i order = _mm256_broadcastsi128_si256(WORDS_ORDER_128);
   const __m256i last  = WORDS_256(from + count - 8);
   uint32_t i          = 0;

   for (; count - i > 32; i += 32)
   {
      const __m256i a = WORDS_256(from + i);
      const __m256i b = WORDS_256(from + i + 8);
      const __m256i c = WORDS_256(from + i + 16);
      const __m256i d = WORDS_256(from + i + 24);
      _mm256_storeu_si256((__m256i*)(to + i),      a);
      _mm256_storeu_si256((__m256i*)(to + i + 8),  b);
      _mm256_storeu_si256((__m256i*)(to + i + 16), c);
      _mm256_storeu_si256((__m256i*)(to + i + 24), d);
   }

   for (; count - i > 8; i += 8)
      _mm256_storeu_si256((__m256i*)(to + i), WORDS_256(from + i));

   _mm256_storeu_si256((__m256i*)(to + count - 8), last);
   _mm256_zeroupper();
}

WORDS_AVX2_FUNC static int words_swap_differ_avx2(uint32_t *to, const uint32_t *from, uint32_t count)
{
   const __m256i order = _mm256_broadcastsi128_si256(WORDS_ORDER_128);
   const __m256i last  = WORDS_256(from + count - 8);
   __m256i other       = _mm256_xor_si256(last, WORDS_AT256(to + count - 8));
   uint32_t i;
   int differ;

   for (i = 0; count - i > 8; i += 8)
   {
      const __m256i v = WORDS_256(from + i);
      other = _mm256_or_si256(other, _mm256_xor_si256(v, WORDS_AT256(to + i)));
      _mm256_storeu_si256((__m256i*)(to + i), v);
   }

   _mm256_storeu_si256((__m256i*)(to + count - 8), last);
   differ = !_mm256_testz_si256(other, other);
   _mm256_zeroupper();
   return differ;
}

/* Any count: the last ones by a mask */
WORDS_AVX512_FUNC static void words_swap_avx512(uint32_t *to, const uint32_t *from, uint32_t count)
{
   const __m512i order = _mm512_broadcast_i32x4(WORDS_ORDER_128);
   uint32_t i;

   for (i = 0; count - i >= 16; i += 16)
      _mm512_storeu_si512((void*)(to + i),
            _mm512_shuffle_epi8(_mm512_loadu_si512((const void*)(from + i)), order));

   if (i < count)
   {
      const __mmask16 there = (__mmask16)((1u << (count - i)) - 1u);
      _mm512_mask_storeu_epi32(to + i, there,
            _mm512_shuffle_epi8(_mm512_maskz_loadu_epi32(there, from + i), order));
   }

   _mm256_zeroupper();
}

WORDS_AVX512_FUNC static int words_swap_differ_avx512(uint32_t *to, const uint32_t *from, uint32_t count)
{
   const __m512i order = _mm512_broadcast_i32x4(WORDS_ORDER_128);
   __m512i other       = _mm512_setzero_si512();
   uint32_t i;
   int differ;

   for (i = 0; count - i >= 16; i += 16)
   {
      const __m512i v = _mm512_shuffle_epi8(_mm512_loadu_si512((const void*)(from + i)), order);
      /* other | (v ^ what is there) */
      other = _mm512_ternarylogic_epi32(other, v, _mm512_loadu_si512((const void*)(to + i)), 0xF6);
      _mm512_storeu_si512((void*)(to + i), v);
   }

   if (i < count)
   {
      const __mmask16 there = (__mmask16)((1u << (count - i)) - 1u);
      const __m512i v       = _mm512_shuffle_epi8(_mm512_maskz_loadu_epi32(there, from + i), order);
      other = _mm512_ternarylogic_epi32(other, v, _mm512_maskz_loadu_epi32(there, to + i), 0xF6);
      _mm512_mask_storeu_epi32(to + i, there, v);
   }

   differ = _mm512_test_epi32_mask(other, other) != 0;
   _mm256_zeroupper();
   return differ;
}

#endif

void rsx_words_swap(uint32_t *to, const uint32_t *from, uint32_t count, int simd)
{
#ifdef WORDS_X86
   if (simd >= RSX_SIMD_AVX512)
   {
      words_swap_avx512(to, from, count);
      return;
   }

   if (simd >= RSX_SIMD_AVX2 && count >= 8)
   {
      words_swap_avx2(to, from, count);
      return;
   }

   if (simd >= RSX_SIMD_SSE41 && count >= 4)
   {
      words_swap_sse41(to, from, count);
      return;
   }
#else
   (void)simd;
#endif

   words_swap(to, from, count);
}

int rsx_words_swap_differ(uint32_t *to, const uint32_t *from, uint32_t count, int simd)
{
#ifdef WORDS_X86
   if (simd >= RSX_SIMD_AVX512)
      return words_swap_differ_avx512(to, from, count);

   if (simd >= RSX_SIMD_AVX2 && count >= 8)
      return words_swap_differ_avx2(to, from, count);

   if (simd >= RSX_SIMD_SSE41 && count >= 4)
      return words_swap_differ_sse41(to, from, count);
#else
   (void)simd;
#endif

   return words_swap_differ(to, from, count);
}
