/* A draw's indices written for the GPU (index_expand.h) */

#include "index_expand.h"

#if defined(_M_X64) || defined(__x86_64__)
#define INDEX_SSE41
#include <smmintrin.h>
#if defined(_MSC_VER) && !defined(__clang__)
#define INDEX_SSE41_FUNC
#else
#define INDEX_SSE41_FUNC __attribute__((__target__("sse4.1")))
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

#ifdef INDEX_SSE41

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
   const __m128i swap  = _mm_set_epi8(14, 15, 12, 13, 10, 11, 8, 9, 6, 7, 4, 5, 2, 3, 0, 1);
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
   const __m128i swap  = _mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3);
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
   const __m128i swap = _mm_set_epi8(14, 15, 12, 13, 10, 11, 8, 9, 6, 7, 4, 5, 2, 3, 0, 1);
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
   const __m128i swap = _mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3);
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
      unsigned index_size, uint64_t restart, int sse41, struct rsx_index_span *span)
{
   uint32_t i          = 0;
   span->index_min     = 0xFFFFFFFFu;
   span->index_max     = 0;
   span->index_written = 0;

#ifdef INDEX_SSE41
   if (sse41)
      i = index_size == 2
         ? index_quads16_sse41((uint16_t*)to, (const uint16_t*)from, count, restart, span)
         : index_quads32_sse41((uint32_t*)to, (const uint32_t*)from, count, restart, span);
#else
   (void)sse41;
#endif

   if (index_size == 2)
      index_quads16((uint16_t*)to, i / 4 * 6, (const uint16_t*)from, i, count, restart, span);
   else
      index_quads32((uint32_t*)to, i / 4 * 6, (const uint32_t*)from, i, count, restart, span);
}

void rsx_index_skip(void *to, const void *from, uint32_t count,
      unsigned index_size, uint64_t restart, int sse41, struct rsx_index_span *span)
{
   uint32_t i          = 0;
   span->index_min     = 0xFFFFFFFFu;
   span->index_max     = 0;
   span->index_written = 0;

#ifdef INDEX_SSE41
   if (sse41 && restart <= (index_size == 2 ? 0xFFFFu : 0xFFFFFFFFu))
      i = index_size == 2
         ? index_skip16_sse41((uint16_t*)to, (const uint16_t*)from, count, restart, span)
         : index_skip32_sse41((uint32_t*)to, (const uint32_t*)from, count, restart, span);
#else
   (void)sse41;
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
