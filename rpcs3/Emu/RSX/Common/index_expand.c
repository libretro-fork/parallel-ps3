/* A draw's indices written for the GPU (index_expand.h) */

#include "index_expand.h"
#include "word_swap.h"

#if defined(_M_X64) || defined(__x86_64__)
#define INDEX_X86
#include <immintrin.h>
#if defined(_MSC_VER) && !defined(__clang__)
#define INDEX_SSE41_FUNC
#define INDEX_AVX2_FUNC
#define INDEX_AVX512_FUNC
#define INDEX_VBMI2_FUNC
#else
#define INDEX_SSE41_FUNC  __attribute__((__target__("sse4.1")))
#define INDEX_AVX2_FUNC   __attribute__((__target__("avx2")))
#define INDEX_AVX512_FUNC __attribute__((__target__("avx512f,avx512bw,avx512dq,avx512cd,avx512vl")))
#define INDEX_VBMI2_FUNC  __attribute__((__target__("avx512f,avx512bw,avx512dq,avx512cd,avx512vl,avx512vbmi2")))
#endif
#endif

#define INDEX_SWAP16(v) ((((uint32_t)(v) & 0xFFu) << 8) | ((uint32_t)(v) >> 8))
#define INDEX_SWAP32(v) (((v) << 24) | (((v) & 0xFF00u) << 8) | (((v) >> 8) & 0xFF00u) | ((v) >> 24))

#define INDEX_SEEN(v) \
   do { \
      if ((v) < lowest)  lowest  = (v); \
      if ((v) > highest) highest = (v); \
   } while (0)

static void index_fan16(uint16_t *to, const uint16_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   uint32_t lowest = 0xFFFFFFFFu, highest = 0, first = 0, last = 0;
   uint32_t held = 0, i;
   uint16_t *at = to;

   for (i = 0; i < count; i++)
   {
      const uint32_t index = INDEX_SWAP16(from[i]);

      if (index == restart)
      {
         held = 0;
         continue;
      }

      INDEX_SEEN(index);

      if (held == 2)
      {
         at[0] = (uint16_t)first;
         at[1] = (uint16_t)last;
         at[2] = (uint16_t)index;
         at   += 3;
         last  = index;
      }
      else if (held++)
         last  = index;
      else
         first = index;
   }

   span->index_min     = lowest;
   span->index_max     = highest;
   span->index_written = (uint32_t)(at - to);
}

static void index_loop16(uint16_t *to, const uint16_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   uint32_t lowest = 0xFFFFFFFFu, highest = 0;
   uint32_t i      = 0;
   uint16_t *at    = to;

   while (i < count)
   {
      const uint32_t first = INDEX_SWAP16(from[i]);

      if (first == restart)
      {
         i++;
         continue;
      }

      if (at != to)
         *at++ = (uint16_t)0xFFFFFFFFu;

      for (; i < count; i++)
      {
         const uint32_t index = INDEX_SWAP16(from[i]);
         if (index == restart)
            break;
         INDEX_SEEN(index);
         *at++ = (uint16_t)index;
      }

      *at++ = (uint16_t)first;
   }

   span->index_min     = lowest;
   span->index_max     = highest;
   span->index_written = (uint32_t)(at - to);
}

/* On from where the vectors left off: whole quads were taken */
static void index_quads16(uint16_t *to, uint32_t written, const uint16_t *from, uint32_t i, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   uint32_t lowest = span->index_min, highest = span->index_max;
   uint32_t quad[4];
   uint32_t held   = 0;
   uint16_t *at    = to + written;

   for (; i < count; i++)
   {
      const uint32_t index = INDEX_SWAP16(from[i]);

      if (index == restart)
      {
         held = 0;
         continue;
      }

      INDEX_SEEN(index);
      quad[held++] = index;

      if (held == 4)
      {
         at[0] = (uint16_t)quad[0];
         at[1] = (uint16_t)quad[1];
         at[2] = (uint16_t)quad[2];
         at[3] = (uint16_t)quad[2];
         at[4] = (uint16_t)quad[3];
         at[5] = (uint16_t)quad[0];
         at   += 6;
         held  = 0;
      }
   }

   span->index_min     = lowest;
   span->index_max     = highest;
   span->index_written = (uint32_t)(at - to);
}

static void index_skip16(uint16_t *to, uint32_t written, const uint16_t *from, uint32_t i, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   uint32_t lowest = span->index_min, highest = span->index_max;

   for (; i < count; i++)
   {
      const uint32_t index = INDEX_SWAP16(from[i]);

      if (index != restart)
      {
         INDEX_SEEN(index);
         to[written++] = (uint16_t)index;
      }
   }

   span->index_min     = lowest;
   span->index_max     = highest;
   span->index_written = written;
}

static void index_fan32(uint32_t *to, const uint32_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   uint32_t lowest = 0xFFFFFFFFu, highest = 0, first = 0, last = 0;
   uint32_t held = 0, i;
   uint32_t *at = to;

   for (i = 0; i < count; i++)
   {
      const uint32_t index = INDEX_SWAP32(from[i]);

      if (index == restart)
      {
         held = 0;
         continue;
      }

      INDEX_SEEN(index);

      if (held == 2)
      {
         at[0] = (uint32_t)first;
         at[1] = (uint32_t)last;
         at[2] = (uint32_t)index;
         at   += 3;
         last  = index;
      }
      else if (held++)
         last  = index;
      else
         first = index;
   }

   span->index_min     = lowest;
   span->index_max     = highest;
   span->index_written = (uint32_t)(at - to);
}

static void index_loop32(uint32_t *to, const uint32_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   uint32_t lowest = 0xFFFFFFFFu, highest = 0;
   uint32_t i      = 0;
   uint32_t *at    = to;

   while (i < count)
   {
      const uint32_t first = INDEX_SWAP32(from[i]);

      if (first == restart)
      {
         i++;
         continue;
      }

      if (at != to)
         *at++ = (uint32_t)0xFFFFFFFFu;

      for (; i < count; i++)
      {
         const uint32_t index = INDEX_SWAP32(from[i]);
         if (index == restart)
            break;
         INDEX_SEEN(index);
         *at++ = (uint32_t)index;
      }

      *at++ = (uint32_t)first;
   }

   span->index_min     = lowest;
   span->index_max     = highest;
   span->index_written = (uint32_t)(at - to);
}

/* On from where the vectors left off: whole quads were taken */
static void index_quads32(uint32_t *to, uint32_t written, const uint32_t *from, uint32_t i, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   uint32_t lowest = span->index_min, highest = span->index_max;
   uint32_t quad[4];
   uint32_t held   = 0;
   uint32_t *at    = to + written;

   for (; i < count; i++)
   {
      const uint32_t index = INDEX_SWAP32(from[i]);

      if (index == restart)
      {
         held = 0;
         continue;
      }

      INDEX_SEEN(index);
      quad[held++] = index;

      if (held == 4)
      {
         at[0] = (uint32_t)quad[0];
         at[1] = (uint32_t)quad[1];
         at[2] = (uint32_t)quad[2];
         at[3] = (uint32_t)quad[2];
         at[4] = (uint32_t)quad[3];
         at[5] = (uint32_t)quad[0];
         at   += 6;
         held  = 0;
      }
   }

   span->index_min     = lowest;
   span->index_max     = highest;
   span->index_written = (uint32_t)(at - to);
}

static void index_skip32(uint32_t *to, uint32_t written, const uint32_t *from, uint32_t i, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   uint32_t lowest = span->index_min, highest = span->index_max;

   for (; i < count; i++)
   {
      const uint32_t index = INDEX_SWAP32(from[i]);

      if (index != restart)
      {
         INDEX_SEEN(index);
         to[written++] = (uint32_t)index;
      }
   }

   span->index_min     = lowest;
   span->index_max     = highest;
   span->index_written = written;
}

/* All of them, the restart index as all ones */
static void index_copy16(uint16_t *to, const uint16_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   uint32_t lowest = 0xFFFFFFFFu, highest = 0, i;

   for (i = 0; i < count; i++)
   {
      const uint32_t index = INDEX_SWAP16(from[i]);

      if (index == restart)
         to[i] = (uint16_t)0xFFFFFFFFu;
      else
      {
         INDEX_SEEN(index);
         to[i] = (uint16_t)index;
      }
   }

   span->index_min = lowest;
   span->index_max = highest;
}

/* All of them, the restart index as all ones */
static void index_copy32(uint32_t *to, const uint32_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   uint32_t lowest = 0xFFFFFFFFu, highest = 0, i;

   for (i = 0; i < count; i++)
   {
      const uint32_t index = INDEX_SWAP32(from[i]);

      if (index == restart)
         to[i] = (uint32_t)0xFFFFFFFFu;
      else
      {
         INDEX_SEEN(index);
         to[i] = (uint32_t)index;
      }
   }

   span->index_min = lowest;
   span->index_max = highest;
}

#ifdef INDEX_X86

/* Turns each index round */
#define INDEX_ORDER16 _mm_set_epi8(14, 15, 12, 13, 10, 11, 8, 9, 6, 7, 4, 5, 2, 3, 0, 1)
#define INDEX_ORDER32 _mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3)

/* By which of four are kept: those moved together */
static const uint8_t index_kept16[16][8] =
{
   { 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
   { 0x00, 0x01, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
   { 0x02, 0x03, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
   { 0x00, 0x01, 0x02, 0x03, 0x80, 0x80, 0x80, 0x80 },
   { 0x04, 0x05, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
   { 0x00, 0x01, 0x04, 0x05, 0x80, 0x80, 0x80, 0x80 },
   { 0x02, 0x03, 0x04, 0x05, 0x80, 0x80, 0x80, 0x80 },
   { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x80, 0x80 },
   { 0x06, 0x07, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
   { 0x00, 0x01, 0x06, 0x07, 0x80, 0x80, 0x80, 0x80 },
   { 0x02, 0x03, 0x06, 0x07, 0x80, 0x80, 0x80, 0x80 },
   { 0x00, 0x01, 0x02, 0x03, 0x06, 0x07, 0x80, 0x80 },
   { 0x04, 0x05, 0x06, 0x07, 0x80, 0x80, 0x80, 0x80 },
   { 0x00, 0x01, 0x04, 0x05, 0x06, 0x07, 0x80, 0x80 },
   { 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x80, 0x80 },
   { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07 }
};

static const uint8_t index_kept32[16][16] =
{
   { 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
   { 0x00, 0x01, 0x02, 0x03, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
   { 0x04, 0x05, 0x06, 0x07, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
   { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
   { 0x08, 0x09, 0x0a, 0x0b, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
   { 0x00, 0x01, 0x02, 0x03, 0x08, 0x09, 0x0a, 0x0b, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
   { 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
   { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x80, 0x80, 0x80, 0x80 },
   { 0x0c, 0x0d, 0x0e, 0x0f, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
   { 0x00, 0x01, 0x02, 0x03, 0x0c, 0x0d, 0x0e, 0x0f, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
   { 0x04, 0x05, 0x06, 0x07, 0x0c, 0x0d, 0x0e, 0x0f, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
   { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x0c, 0x0d, 0x0e, 0x0f, 0x80, 0x80, 0x80, 0x80 },
   { 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
   { 0x00, 0x01, 0x02, 0x03, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x80, 0x80, 0x80, 0x80 },
   { 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x80, 0x80, 0x80, 0x80 },
   { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f }
};

INDEX_SSE41_FUNC static void index_span_of16(__m128i lowest, __m128i highest, struct rsx_index_span *span)
{
   /* (minpos finds the lowest of eight; the highest is the lowest of the
    * complements) */
   span->index_min = (uint32_t)_mm_cvtsi128_si32(_mm_minpos_epu16(lowest)) & 0xFFFFu;
   span->index_max = ~(uint32_t)_mm_cvtsi128_si32(_mm_minpos_epu16(
            _mm_xor_si128(highest, _mm_set1_epi32(-1)))) & 0xFFFFu;
   if (span->index_min > span->index_max)
      span->index_min = 0xFFFFFFFFu;
}

INDEX_SSE41_FUNC static void index_span_of32(__m128i lowest, __m128i highest, struct rsx_index_span *span)
{
   lowest  = _mm_min_epu32(lowest,  _mm_shuffle_epi32(lowest,  0x4E));
   lowest  = _mm_min_epu32(lowest,  _mm_shuffle_epi32(lowest,  0xB1));
   highest = _mm_max_epu32(highest, _mm_shuffle_epi32(highest, 0x4E));
   highest = _mm_max_epu32(highest, _mm_shuffle_epi32(highest, 0xB1));
   span->index_min = (uint32_t)_mm_cvtsi128_si32(lowest);
   span->index_max = (uint32_t)_mm_cvtsi128_si32(highest);
}

/* Two quads at a time, until there are fewer or one has the restart index */
INDEX_SSE41_FUNC static uint32_t index_quads16_sse41(uint16_t *to, const uint16_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   const __m128i swap  = INDEX_ORDER16;
   const __m128i begin = _mm_set_epi8(11, 10, 9, 8, 1, 0, 7, 6, 5, 4, 5, 4, 3, 2, 1, 0);
   const __m128i end   = _mm_set_epi8(-1, -1, -1, -1, -1, -1, -1, -1, 9, 8, 15, 14, 13, 12, 13, 12);
   const __m128i stop  = _mm_set1_epi16((short)(uint16_t)restart);
   const int     stops = restart <= 0xFFFFu;
   __m128i lowest      = _mm_set1_epi32(-1);
   __m128i highest     = _mm_setzero_si128();
   uint32_t i;

   for (i = 0; count - i >= 8; i += 8, to += 12)
   {
      const __m128i v = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(from + i)), swap);

      if (stops && _mm_movemask_epi8(_mm_cmpeq_epi16(v, stop)))
         break;

      lowest  = _mm_min_epu16(lowest, v);
      highest = _mm_max_epu16(highest, v);
      /* 0 1 2 2 3 0 4 5, 6 6 7 4 */
      _mm_storeu_si128((__m128i*)to, _mm_shuffle_epi8(v, begin));
      _mm_storel_epi64((__m128i*)(to + 8), _mm_shuffle_epi8(v, end));
   }

   index_span_of16(lowest, highest, span);
   return i;
}

INDEX_SSE41_FUNC static uint32_t index_quads32_sse41(uint32_t *to, const uint32_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   const __m128i swap  = INDEX_ORDER32;
   const __m128i stop  = _mm_set1_epi32((int)(uint32_t)restart);
   const int     stops = restart <= 0xFFFFFFFFu;
   __m128i lowest      = _mm_set1_epi32(-1);
   __m128i highest     = _mm_setzero_si128();
   uint32_t i;

   for (i = 0; count - i >= 4; i += 4, to += 6)
   {
      const __m128i v = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(from + i)), swap);

      if (stops && _mm_movemask_epi8(_mm_cmpeq_epi32(v, stop)))
         break;

      lowest  = _mm_min_epu32(lowest, v);
      highest = _mm_max_epu32(highest, v);
      _mm_storeu_si128((__m128i*)to, _mm_shuffle_epi32(v, 0xA4));       /* 0 1 2 2 */
      _mm_storel_epi64((__m128i*)(to + 4), _mm_shuffle_epi32(v, 0x33)); /* 3 0 */
   }

   index_span_of32(lowest, highest, span);
   return i;
}

/* Eight at a time. Never past what was read so far, so inside what there is
 * room for */
INDEX_SSE41_FUNC static uint32_t index_skip16_sse41(uint16_t *to, const uint16_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   const __m128i swap = INDEX_ORDER16;
   const __m128i stop = _mm_set1_epi16((short)(uint16_t)restart);
   __m128i lowest     = _mm_set1_epi32(-1);
   __m128i highest    = _mm_setzero_si128();
   uint16_t *at       = to;
   uint32_t i;

   for (i = 0; count - i >= 8; i += 8)
   {
      const __m128i v    = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(from + i)), swap);
      const __m128i left = _mm_cmpeq_epi16(v, stop);
      const unsigned out = (unsigned)_mm_movemask_epi8(_mm_packs_epi16(left, left)) & 0xFFu;

      lowest  = _mm_min_epu16(lowest, _mm_or_si128(v, left));
      highest = _mm_max_epu16(highest, _mm_andnot_si128(left, v));

      if (!out)
      {
         _mm_storeu_si128((__m128i*)at, v);
         at += 8;
      }
      else
      {
         const unsigned a = ~out & 15u;
         const unsigned b = ~(out >> 4) & 15u;
         _mm_storel_epi64((__m128i*)at, _mm_shuffle_epi8(v, _mm_loadl_epi64((const __m128i*)index_kept16[a])));
         at += (a & 1u) + ((a >> 1) & 1u) + ((a >> 2) & 1u) + (a >> 3);
         _mm_storel_epi64((__m128i*)at, _mm_shuffle_epi8(_mm_srli_si128(v, 8), _mm_loadl_epi64((const __m128i*)index_kept16[b])));
         at += (b & 1u) + ((b >> 1) & 1u) + ((b >> 2) & 1u) + (b >> 3);
      }
   }

   index_span_of16(lowest, highest, span);
   span->index_written = (uint32_t)(at - to);
   return i;
}

INDEX_SSE41_FUNC static uint32_t index_skip32_sse41(uint32_t *to, const uint32_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   const __m128i swap = INDEX_ORDER32;
   const __m128i stop = _mm_set1_epi32((int)(uint32_t)restart);
   __m128i lowest     = _mm_set1_epi32(-1);
   __m128i highest    = _mm_setzero_si128();
   uint32_t *at       = to;
   uint32_t i;

   for (i = 0; count - i >= 4; i += 4)
   {
      const __m128i v    = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(from + i)), swap);
      const __m128i left = _mm_cmpeq_epi32(v, stop);
      const unsigned a   = ~(unsigned)_mm_movemask_ps(_mm_castsi128_ps(left)) & 15u;

      lowest  = _mm_min_epu32(lowest, _mm_or_si128(v, left));
      highest = _mm_max_epu32(highest, _mm_andnot_si128(left, v));
      _mm_storeu_si128((__m128i*)at, a == 15u ? v
            : _mm_shuffle_epi8(v, _mm_loadu_si128((const __m128i*)index_kept32[a])));
      at += (a & 1u) + ((a >> 1) & 1u) + ((a >> 2) & 1u) + (a >> 3);
   }

   index_span_of32(lowest, highest, span);
   span->index_written = (uint32_t)(at - to);
   return i;
}

/* As words_swap's (word_swap.c): the last ones are a whole vector that ends
 * where they do, written over some that are there already with the same. The
 * lowest and highest take no harm from those that are looked at twice. */

#define INDEX_COPY128(bits, at) \
   do { \
      const __m128i v = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(from + (at))), order); \
      lowest  = _mm_min_epu##bits(lowest, v); \
      highest = _mm_max_epu##bits(highest, v); \
      _mm_storeu_si128((__m128i*)(to + (at)), v); \
   } while (0)

#define INDEX_MARK128(bits, at) \
   do { \
      const __m128i v    = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(from + (at))), order); \
      const __m128i left = _mm_cmpeq_epi##bits(v, stop); \
      const __m128i ones = _mm_or_si128(v, left); \
      lowest  = _mm_min_epu##bits(lowest, ones); \
      highest = _mm_max_epu##bits(highest, _mm_andnot_si128(left, v)); \
      _mm_storeu_si128((__m128i*)(to + (at)), ones); \
   } while (0)

#define INDEX_COPY256(bits, at) \
   do { \
      const __m256i v = _mm256_shuffle_epi8(_mm256_loadu_si256((const __m256i*)(from + (at))), order); \
      lowest  = _mm256_min_epu##bits(lowest, v); \
      highest = _mm256_max_epu##bits(highest, v); \
      _mm256_storeu_si256((__m256i*)(to + (at)), v); \
   } while (0)

#define INDEX_MARK256(bits, at) \
   do { \
      const __m256i v    = _mm256_shuffle_epi8(_mm256_loadu_si256((const __m256i*)(from + (at))), order); \
      const __m256i left = _mm256_cmpeq_epi##bits(v, stop); \
      const __m256i ones = _mm256_or_si256(v, left); \
      lowest  = _mm256_min_epu##bits(lowest, ones); \
      highest = _mm256_max_epu##bits(highest, _mm256_andnot_si256(left, v)); \
      _mm256_storeu_si256((__m256i*)(to + (at)), ones); \
   } while (0)

/* count: 8 or more */
INDEX_SSE41_FUNC static void index_copy16_sse41(uint16_t *to, const uint16_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   const __m128i order = INDEX_ORDER16;
   __m128i lowest      = _mm_set1_epi32(-1);
   __m128i highest     = _mm_setzero_si128();
   uint32_t i;

   if (restart > (uint16_t)0xFFFFFFFFu)
   {
      for (i = 0; count - i > 8; i += 8)
         INDEX_COPY128(16, i);
      INDEX_COPY128(16, count - 8);
   }
   else
   {
      const __m128i stop = _mm_set1_epi16((short)(uint16_t)restart);
      for (i = 0; count - i > 8; i += 8)
         INDEX_MARK128(16, i);
      INDEX_MARK128(16, count - 8);
   }

   index_span_of16(lowest, highest, span);
}

/* count: 16 or more */
INDEX_AVX2_FUNC static void index_copy16_avx2(uint16_t *to, const uint16_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   const __m256i order = _mm256_broadcastsi128_si256(INDEX_ORDER16);
   __m256i lowest      = _mm256_set1_epi32(-1);
   __m256i highest     = _mm256_setzero_si256();
   __m128i low, high;
   uint32_t i;

   if (restart > (uint16_t)0xFFFFFFFFu)
   {
      for (i = 0; count - i > 16; i += 16)
         INDEX_COPY256(16, i);
      INDEX_COPY256(16, count - 16);
   }
   else
   {
      const __m256i stop = _mm256_set1_epi16((short)(uint16_t)restart);
      for (i = 0; count - i > 16; i += 16)
         INDEX_MARK256(16, i);
      INDEX_MARK256(16, count - 16);
   }

   low  = _mm_min_epu16(_mm256_castsi256_si128(lowest),  _mm256_extracti128_si256(lowest,  1));
   high = _mm_max_epu16(_mm256_castsi256_si128(highest), _mm256_extracti128_si256(highest, 1));
   _mm256_zeroupper();
   index_span_of16(low, high, span);
}

/* count: 4 or more */
INDEX_SSE41_FUNC static void index_copy32_sse41(uint32_t *to, const uint32_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   const __m128i order = INDEX_ORDER32;
   __m128i lowest      = _mm_set1_epi32(-1);
   __m128i highest     = _mm_setzero_si128();
   uint32_t i;

   if (restart > (uint32_t)0xFFFFFFFFu)
   {
      for (i = 0; count - i > 4; i += 4)
         INDEX_COPY128(32, i);
      INDEX_COPY128(32, count - 4);
   }
   else
   {
      const __m128i stop = _mm_set1_epi32((int)(uint32_t)restart);
      for (i = 0; count - i > 4; i += 4)
         INDEX_MARK128(32, i);
      INDEX_MARK128(32, count - 4);
   }

   index_span_of32(lowest, highest, span);
}

/* count: 8 or more */
INDEX_AVX2_FUNC static void index_copy32_avx2(uint32_t *to, const uint32_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   const __m256i order = _mm256_broadcastsi128_si256(INDEX_ORDER32);
   __m256i lowest      = _mm256_set1_epi32(-1);
   __m256i highest     = _mm256_setzero_si256();
   __m128i low, high;
   uint32_t i;

   if (restart > (uint32_t)0xFFFFFFFFu)
   {
      for (i = 0; count - i > 8; i += 8)
         INDEX_COPY256(32, i);
      INDEX_COPY256(32, count - 8);
   }
   else
   {
      const __m256i stop = _mm256_set1_epi32((int)(uint32_t)restart);
      for (i = 0; count - i > 8; i += 8)
         INDEX_MARK256(32, i);
      INDEX_MARK256(32, count - 8);
   }

   low  = _mm_min_epu32(_mm256_castsi256_si128(lowest),  _mm256_extracti128_si256(lowest,  1));
   high = _mm_max_epu32(_mm256_castsi256_si128(highest), _mm256_extracti128_si256(highest, 1));
   _mm256_zeroupper();
   index_span_of32(low, high, span);
}

INDEX_AVX512_FUNC static void index_span_of512_16(__m512i lowest, __m512i highest, struct rsx_index_span *span)
{
   const __m256i l = _mm256_min_epu16(_mm512_castsi512_si256(lowest),  _mm512_extracti64x4_epi64(lowest,  1));
   const __m256i h = _mm256_max_epu16(_mm512_castsi512_si256(highest), _mm512_extracti64x4_epi64(highest, 1));
   const __m128i low  = _mm_min_epu16(_mm256_castsi256_si128(l), _mm256_extracti128_si256(l, 1));
   const __m128i high = _mm_max_epu16(_mm256_castsi256_si128(h), _mm256_extracti128_si256(h, 1));
   _mm256_zeroupper();
   index_span_of16(low, high, span);
}

INDEX_AVX512_FUNC static void index_span_of512_32(__m512i lowest, __m512i highest, struct rsx_index_span *span)
{
   const __m256i l = _mm256_min_epu32(_mm512_castsi512_si256(lowest),  _mm512_extracti64x4_epi64(lowest,  1));
   const __m256i h = _mm256_max_epu32(_mm512_castsi512_si256(highest), _mm512_extracti64x4_epi64(highest, 1));
   const __m128i low  = _mm_min_epu32(_mm256_castsi256_si128(l), _mm256_extracti128_si256(l, 1));
   const __m128i high = _mm_max_epu32(_mm256_castsi256_si128(h), _mm256_extracti128_si256(h, 1));
   _mm256_zeroupper();
   index_span_of32(low, high, span);
}

/* Those that are the restart index are left out of the lowest and highest,
 * and written as all ones. Any count: the last ones by a mask. */
INDEX_AVX512_FUNC static void index_copy16_avx512(uint16_t *to, const uint16_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   const __m512i order = _mm512_broadcast_i32x4(INDEX_ORDER16);
   const __m512i stop  = _mm512_set1_epi16((short)(uint16_t)restart);
   const __m512i ones  = _mm512_set1_epi32(-1);
   /* (with no restart index stop may be any index: it is not looked at) */
   const int     stops = restart <= (uint16_t)0xFFFFFFFFu;
   __m512i lowest      = ones;
   __m512i highest     = _mm512_setzero_si512();
   uint32_t i          = 0;

   if (!stops)
      for (; count - i >= 32; i += 32)
      {
         const __m512i v = _mm512_shuffle_epi8(_mm512_loadu_si512((const void*)(from + i)), order);
         lowest  = _mm512_min_epu16(lowest, v);
         highest = _mm512_max_epu16(highest, v);
         _mm512_storeu_si512((void*)(to + i), v);
      }
   else
      for (; count - i >= 32; i += 32)
      {
         const __m512i v      = _mm512_shuffle_epi8(_mm512_loadu_si512((const void*)(from + i)), order);
         const __mmask32 kept = _mm512_cmpneq_epi16_mask(stop, v);
         lowest  = _mm512_mask_min_epu16(lowest, kept, lowest, v);
         highest = _mm512_mask_max_epu16(highest, kept, highest, v);
         _mm512_storeu_si512((void*)(to + i), _mm512_mask_mov_epi16(ones, kept, v));
      }

   if (i < count)
   {
      const __mmask32 there = (__mmask32)(((uint32_t)1 << (count - i)) - 1);
      const __m512i v       = _mm512_shuffle_epi8(_mm512_maskz_loadu_epi16(there, from + i), order);
      const __mmask32 kept  = stops ? _mm512_mask_cmpneq_epi16_mask(there, stop, v) : there;
      lowest  = _mm512_mask_min_epu16(lowest, kept, lowest, v);
      highest = _mm512_mask_max_epu16(highest, kept, highest, v);
      _mm512_mask_storeu_epi16(to + i, there, _mm512_mask_mov_epi16(ones, kept, v));
   }

   index_span_of512_16(lowest, highest, span);
}

/* Those that are the restart index are left out of the lowest and highest,
 * and written as all ones. Any count: the last ones by a mask. */
INDEX_AVX512_FUNC static void index_copy32_avx512(uint32_t *to, const uint32_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   const __m512i order = _mm512_broadcast_i32x4(INDEX_ORDER32);
   const __m512i stop  = _mm512_set1_epi32((int)(uint32_t)restart);
   const __m512i ones  = _mm512_set1_epi32(-1);
   /* (with no restart index stop may be any index: it is not looked at) */
   const int     stops = restart <= (uint32_t)0xFFFFFFFFu;
   __m512i lowest      = ones;
   __m512i highest     = _mm512_setzero_si512();
   uint32_t i          = 0;

   if (!stops)
      for (; count - i >= 16; i += 16)
      {
         const __m512i v = _mm512_shuffle_epi8(_mm512_loadu_si512((const void*)(from + i)), order);
         lowest  = _mm512_min_epu32(lowest, v);
         highest = _mm512_max_epu32(highest, v);
         _mm512_storeu_si512((void*)(to + i), v);
      }
   else
      for (; count - i >= 16; i += 16)
      {
         const __m512i v      = _mm512_shuffle_epi8(_mm512_loadu_si512((const void*)(from + i)), order);
         const __mmask16 kept = _mm512_cmpneq_epi32_mask(stop, v);
         lowest  = _mm512_mask_min_epu32(lowest, kept, lowest, v);
         highest = _mm512_mask_max_epu32(highest, kept, highest, v);
         _mm512_storeu_si512((void*)(to + i), _mm512_mask_mov_epi32(ones, kept, v));
      }

   if (i < count)
   {
      const __mmask16 there = (__mmask16)(((uint32_t)1 << (count - i)) - 1);
      const __m512i v       = _mm512_shuffle_epi8(_mm512_maskz_loadu_epi32(there, from + i), order);
      const __mmask16 kept  = stops ? _mm512_mask_cmpneq_epi32_mask(there, stop, v) : there;
      lowest  = _mm512_mask_min_epu32(lowest, kept, lowest, v);
      highest = _mm512_mask_max_epu32(highest, kept, highest, v);
      _mm512_mask_storeu_epi32(to + i, there, _mm512_mask_mov_epi32(ones, kept, v));
   }

   index_span_of512_32(lowest, highest, span);
}

/* 32 at a time and the rest by a mask: all of them. Moved together in a
 * register and then written, as Zen 4 is very slow at both at once. A whole
 * vector is written, never past what was read so far. */
INDEX_VBMI2_FUNC static uint32_t index_skip16_vbmi2(uint16_t *to, const uint16_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   const __m512i order = _mm512_broadcast_i32x4(INDEX_ORDER16);
   const __m512i stop  = _mm512_set1_epi16((short)(uint16_t)restart);
   __m512i lowest      = _mm512_set1_epi32(-1);
   __m512i highest     = _mm512_setzero_si512();
   uint16_t *at        = to;
   uint32_t i;

   for (i = 0; count - i >= 32; i += 32)
   {
      const __m512i v      = _mm512_shuffle_epi8(_mm512_loadu_si512((const void*)(from + i)), order);
      const __mmask32 kept = _mm512_cmpneq_epi16_mask(stop, v);
      lowest  = _mm512_mask_min_epu16(lowest, kept, lowest, v);
      highest = _mm512_mask_max_epu16(highest, kept, highest, v);
      _mm512_storeu_si512((void*)at, _mm512_maskz_compress_epi16(kept, v));
      at += _mm_popcnt_u32((uint32_t)kept);
   }

   if (i < count)
   {
      const __mmask32 there = (__mmask32)(((uint32_t)1 << (count - i)) - 1);
      const __m512i v       = _mm512_shuffle_epi8(_mm512_maskz_loadu_epi16(there, from + i), order);
      const __mmask32 kept  = _mm512_mask_cmpneq_epi16_mask(there, stop, v);
      const uint32_t left   = (uint32_t)_mm_popcnt_u32((uint32_t)kept);
      lowest  = _mm512_mask_min_epu16(lowest, kept, lowest, v);
      highest = _mm512_mask_max_epu16(highest, kept, highest, v);
      _mm512_mask_storeu_epi16(at, (__mmask32)(((uint32_t)1 << left) - 1), _mm512_maskz_compress_epi16(kept, v));
      at += left;
   }

   index_span_of512_16(lowest, highest, span);
   span->index_written = (uint32_t)(at - to);
   return count;
}

/* 16 at a time and the rest by a mask: all of them. Moved together in a
 * register and then written, as Zen 4 is very slow at both at once. A whole
 * vector is written, never past what was read so far. */
INDEX_AVX512_FUNC static uint32_t index_skip32_avx512(uint32_t *to, const uint32_t *from, uint32_t count,
      uint64_t restart, struct rsx_index_span *span)
{
   const __m512i order = _mm512_broadcast_i32x4(INDEX_ORDER32);
   const __m512i stop  = _mm512_set1_epi32((int)(uint32_t)restart);
   __m512i lowest      = _mm512_set1_epi32(-1);
   __m512i highest     = _mm512_setzero_si512();
   uint32_t *at        = to;
   uint32_t i;

   for (i = 0; count - i >= 16; i += 16)
   {
      const __m512i v      = _mm512_shuffle_epi8(_mm512_loadu_si512((const void*)(from + i)), order);
      const __mmask16 kept = _mm512_cmpneq_epi32_mask(stop, v);
      lowest  = _mm512_mask_min_epu32(lowest, kept, lowest, v);
      highest = _mm512_mask_max_epu32(highest, kept, highest, v);
      _mm512_storeu_si512((void*)at, _mm512_maskz_compress_epi32(kept, v));
      at += _mm_popcnt_u32((uint32_t)kept);
   }

   if (i < count)
   {
      const __mmask16 there = (__mmask16)(((uint32_t)1 << (count - i)) - 1);
      const __m512i v       = _mm512_shuffle_epi8(_mm512_maskz_loadu_epi32(there, from + i), order);
      const __mmask16 kept  = _mm512_mask_cmpneq_epi32_mask(there, stop, v);
      const uint32_t left   = (uint32_t)_mm_popcnt_u32((uint32_t)kept);
      lowest  = _mm512_mask_min_epu32(lowest, kept, lowest, v);
      highest = _mm512_mask_max_epu32(highest, kept, highest, v);
      _mm512_mask_storeu_epi32(at, (__mmask16)(((uint32_t)1 << left) - 1), _mm512_maskz_compress_epi32(kept, v));
      at += left;
   }

   index_span_of512_32(lowest, highest, span);
   span->index_written = (uint32_t)(at - to);
   return count;
}

#endif

void rsx_index_fan(void *to, const void *from, uint32_t count,
      unsigned index_size, uint64_t restart, struct rsx_index_span *span)
{
   if (index_size == 2)
      index_fan16((uint16_t*)to, (const uint16_t*)from, count, restart, span);
   else
      index_fan32((uint32_t*)to, (const uint32_t*)from, count, restart, span);
}

void rsx_index_loop(void *to, const void *from, uint32_t count,
      unsigned index_size, uint64_t restart, struct rsx_index_span *span)
{
   if (index_size == 2)
      index_loop16((uint16_t*)to, (const uint16_t*)from, count, restart, span);
   else
      index_loop32((uint32_t*)to, (const uint32_t*)from, count, restart, span);
}

void rsx_index_quads(void *to, const void *from, uint32_t count,
      unsigned index_size, uint64_t restart, int simd, struct rsx_index_span *span)
{
   uint32_t i          = 0;
   span->index_min     = 0xFFFFFFFFu;
   span->index_max     = 0;
   span->index_written = 0;

#ifdef INDEX_X86
   if (simd >= RSX_SIMD_SSE41)
      i = index_size == 2
         ? index_quads16_sse41((uint16_t*)to, (const uint16_t*)from, count, restart, span)
         : index_quads32_sse41((uint32_t*)to, (const uint32_t*)from, count, restart, span);
#else
   (void)simd;
#endif

   if (index_size == 2)
      index_quads16((uint16_t*)to, i / 4 * 6, (const uint16_t*)from, i, count, restart, span);
   else
      index_quads32((uint32_t*)to, i / 4 * 6, (const uint32_t*)from, i, count, restart, span);
}

void rsx_index_copy(void *to, const void *from, uint32_t count,
      unsigned index_size, uint64_t restart, int simd, struct rsx_index_span *span)
{
   span->index_written = count;

#ifdef INDEX_X86
   if (simd >= RSX_SIMD_AVX512)
   {
      if (index_size == 2)
         index_copy16_avx512((uint16_t*)to, (const uint16_t*)from, count, restart, span);
      else
         index_copy32_avx512((uint32_t*)to, (const uint32_t*)from, count, restart, span);
      return;
   }

   if (simd >= RSX_SIMD_AVX2 && count >= 32 / index_size)
   {
      if (index_size == 2)
         index_copy16_avx2((uint16_t*)to, (const uint16_t*)from, count, restart, span);
      else
         index_copy32_avx2((uint32_t*)to, (const uint32_t*)from, count, restart, span);
      return;
   }

   if (simd >= RSX_SIMD_SSE41 && count >= 16 / index_size)
   {
      if (index_size == 2)
         index_copy16_sse41((uint16_t*)to, (const uint16_t*)from, count, restart, span);
      else
         index_copy32_sse41((uint32_t*)to, (const uint32_t*)from, count, restart, span);
      return;
   }
#else
   (void)simd;
#endif

   if (index_size == 2)
      index_copy16((uint16_t*)to, (const uint16_t*)from, count, restart, span);
   else
      index_copy32((uint32_t*)to, (const uint32_t*)from, count, restart, span);
}

void rsx_index_skip(void *to, const void *from, uint32_t count,
      unsigned index_size, uint64_t restart, int simd, struct rsx_index_span *span)
{
   uint32_t i          = 0;
   span->index_min     = 0xFFFFFFFFu;
   span->index_max     = 0;
   span->index_written = 0;

#ifdef INDEX_X86
   if (restart > (index_size == 2 ? 0xFFFFu : 0xFFFFFFFFu))
   {
      /* None is left out */
      rsx_index_copy(to, from, count, index_size, restart, simd, span);
      return;
   }

   if (index_size == 2 && simd >= RSX_SIMD_VBMI2)
      i = index_skip16_vbmi2((uint16_t*)to, (const uint16_t*)from, count, restart, span);
   else if (index_size == 4 && simd >= RSX_SIMD_AVX512)
      i = index_skip32_avx512((uint32_t*)to, (const uint32_t*)from, count, restart, span);
   else if (simd >= RSX_SIMD_SSE41)
      i = index_size == 2
         ? index_skip16_sse41((uint16_t*)to, (const uint16_t*)from, count, restart, span)
         : index_skip32_sse41((uint32_t*)to, (const uint32_t*)from, count, restart, span);
#else
   (void)simd;
#endif

   if (index_size == 2)
      index_skip16((uint16_t*)to, span->index_written, (const uint16_t*)from, i, count, restart, span);
   else
      index_skip32((uint32_t*)to, span->index_written, (const uint32_t*)from, i, count, restart, span);
}

void rsx_index_make_fan(uint32_t *to, uint32_t count)
{
   uint32_t i;
   for (i = 2; i < count; i++, to += 3)
   {
      to[0] = 0;
      to[1] = i - 1;
      to[2] = i;
   }
}

void rsx_index_make_loop(uint32_t *to, uint32_t count)
{
   uint32_t i;
   for (i = 0; i < count; i++)
      to[i] = i;
   to[count] = 0;
}

void rsx_index_make_quads(uint32_t *to, uint32_t count)
{
   uint32_t i;
   for (i = 0; i < count / 4; i++, to += 6)
   {
      to[0] = 4 * i;
      to[1] = 4 * i + 1;
      to[2] = 4 * i + 2;
      to[3] = 4 * i + 2;
      to[4] = 4 * i + 3;
      to[5] = 4 * i;
   }
}

uint32_t rsx_index_fan_count(uint32_t count)
{
   return count > 2 ? (count - 2) * 3 : 0;
}

uint32_t rsx_index_quads_count(uint32_t count)
{
   return count / 4 * 6;
}

/* Each part has one more than it had, its first again, and all but the last
 * the one that ends it: a part of one index and its end is three */
uint32_t rsx_index_loop_count(uint32_t count, int restarts)
{
   return !count ? 0 : restarts ? count + (count + 1) / 2 : count + 1;
}
