/* The texels of a texture's level as rows (texture_rows.h) */

#include "texture_rows.h"

#include <string.h>

#if defined(_M_X64) || defined(__x86_64__)
#define ROWS_SSSE3
#include <tmmintrin.h>
#if defined(_MSC_VER) && !defined(__clang__)
#define ROWS_SSSE3_FUNC
#else
#define ROWS_SSSE3_FUNC __attribute__((__target__("ssse3")))
#endif
#endif

#define ROWS_SWAP16(v) ((uint16_t)(((v) << 8) | ((v) >> 8)))
#define ROWS_SWAP32(v) (((v) << 24) | (((v) & 0xFF00u) << 8) | (((v) >> 8) & 0xFF00u) | ((v) >> 24))
/* two words of 16 bits */
#define ROWS_SWAP16X2(v) ((((v) & 0x00FF00FFu) << 8) | (((v) >> 8) & 0x00FF00FFu))

/* A place's bits are spread over those of a mask: on by what is spread
 * already */
#define ROWS_ON(at, by, mask) ((((at) | ~(mask)) + (by)) & (mask))

static void rows_words(uint8_t *to, const uint8_t *from, size_t size, uint32_t word)
{
   size_t i;

   if (word == 2)
   {
      uint16_t *t       = (uint16_t*)to;
      const uint16_t *f = (const uint16_t*)from;
      for (i = 0; i < size / 2; i++)
         t[i] = ROWS_SWAP16(f[i]);
   }
   else if (word == 4)
   {
      uint32_t *t       = (uint32_t*)to;
      const uint32_t *f = (const uint32_t*)from;
      for (i = 0; i < size / 4; i++)
         t[i] = ROWS_SWAP32(f[i]);
   }
   else
      memcpy(to, from, size);
}

/* The bits of x, y and z in turn for as long as the side has any, x's
 * lowest first */
static void rows_masks(const uint32_t *sides, uint32_t *masks)
{
   uint32_t bits[3], i, bit, at = 0;

   for (i = 0; i < 3; i++)
   {
      bits[i]  = 0;
      masks[i] = 0;
      while (((uint32_t)1 << bits[i]) < sides[i])
         bits[i]++;
   }

   for (bit = 0; bit < 16; bit++)
      for (i = 0; i < 3; i++)
         if (bit < bits[i])
            masks[i] |= (uint32_t)1 << at++;
}

static uint32_t rows_spread(uint32_t value, uint32_t mask)
{
   uint32_t at = 0;
   while (mask && value)
   {
      const uint32_t lowest = mask & (0u - mask);
      if (value & 1)
         at |= lowest;
      value >>= 1;
      mask   ^= lowest;
   }
   return at;
}

/* Part of a row, a texel at a time */
static void rows_texels(uint8_t *to, const uint8_t *slice, uint32_t at, uint32_t mask,
      uint32_t count, uint32_t texel, uint32_t word)
{
   const uint32_t one = mask & (0u - mask);
   uint32_t i;

   if (texel == 1)
      for (i = 0; i < count; i++, at = ROWS_ON(at, one, mask))
         to[i] = slice[at];
   else if (texel == 2)
   {
      const uint16_t *f = (const uint16_t*)slice;
      uint16_t *t       = (uint16_t*)to;
      if (word == 2)
         for (i = 0; i < count; i++, at = ROWS_ON(at, one, mask))
            t[i] = ROWS_SWAP16(f[at]);
      else
         for (i = 0; i < count; i++, at = ROWS_ON(at, one, mask))
            t[i] = f[at];
   }
   else
   {
      const uint32_t *f = (const uint32_t*)slice;
      uint32_t *t       = (uint32_t*)to;
      if (word == 4)
         for (i = 0; i < count; i++, at = ROWS_ON(at, one, mask))
            t[i] = ROWS_SWAP32(f[at]);
      else if (word == 2)
         for (i = 0; i < count; i++, at = ROWS_ON(at, one, mask))
            t[i] = ROWS_SWAP16X2(f[at]);
      else
         for (i = 0; i < count; i++, at = ROWS_ON(at, one, mask))
            t[i] = f[at];
   }
}

#ifdef ROWS_SSSE3

ROWS_SSSE3_FUNC static void rows_words_ssse3(uint8_t *to, const uint8_t *from, size_t size, uint32_t word)
{
   const __m128i turn = word == 2
      ? _mm_set_epi8(14, 15, 12, 13, 10, 11, 8, 9, 6, 7, 4, 5, 2, 3, 0, 1)
      : _mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3);
   size_t i;

   for (i = 0; size - i >= 32; i += 32)
   {
      const __m128i a = _mm_loadu_si128((const __m128i*)(from + i));
      const __m128i b = _mm_loadu_si128((const __m128i*)(from + i + 16));
      _mm_storeu_si128((__m128i*)(to + i), _mm_shuffle_epi8(a, turn));
      _mm_storeu_si128((__m128i*)(to + i + 16), _mm_shuffle_epi8(b, turn));
   }

   rows_words(to + i, from + i, size - i, word);
}

/* Four rows of a slice at once, from squares of four by four texels, which
 * lie together: what is left at the end of the rows is not done, and how
 * much was is returned. The squares' texels are two by two:
 * 0 1 4 5
 * 2 3 6 7
 * 8 9 C D
 * A B E F */
ROWS_SSSE3_FUNC static uint32_t rows_squares_ssse3(uint8_t *to, size_t pitch, const uint8_t *slice,
      uint32_t at, uint32_t mask, uint32_t count, uint32_t texel, uint32_t word)
{
   const uint32_t four = rows_spread(4, mask);
   uint8_t *const to1  = to  + pitch;
   uint8_t *const to2  = to1 + pitch;
   uint8_t *const to3  = to2 + pitch;
   uint32_t x          = 0;

   if (texel == 4)
   {
      const __m128i turn = word == 4 ? _mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3)
         : word == 2 ? _mm_set_epi8(14, 15, 12, 13, 10, 11, 8, 9, 6, 7, 4, 5, 2, 3, 0, 1)
         : _mm_set_epi8(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);

      for (; count - x >= 4; x += 4, at = ROWS_ON(at, four, mask))
      {
         const __m128i *f = (const __m128i*)(slice + (size_t)at * 4);
         const __m128i a  = _mm_shuffle_epi8(_mm_loadu_si128(f), turn);
         const __m128i b  = _mm_shuffle_epi8(_mm_loadu_si128(f + 1), turn);
         const __m128i c  = _mm_shuffle_epi8(_mm_loadu_si128(f + 2), turn);
         const __m128i d  = _mm_shuffle_epi8(_mm_loadu_si128(f + 3), turn);
         _mm_storeu_si128((__m128i*)(to  + x * 4), _mm_unpacklo_epi64(a, b));
         _mm_storeu_si128((__m128i*)(to1 + x * 4), _mm_unpackhi_epi64(a, b));
         _mm_storeu_si128((__m128i*)(to2 + x * 4), _mm_unpacklo_epi64(c, d));
         _mm_storeu_si128((__m128i*)(to3 + x * 4), _mm_unpackhi_epi64(c, d));
      }
   }
   else if (texel == 2)
   {
      /* 0 1 4 5 | 2 3 6 7 */
      const __m128i turn = word == 2 ? _mm_set_epi8(14, 15, 12, 13, 6, 7, 4, 5, 10, 11, 8, 9, 2, 3, 0, 1)
         : _mm_set_epi8(15, 14, 13, 12, 7, 6, 5, 4, 11, 10, 9, 8, 3, 2, 1, 0);

      for (; count - x >= 8; x += 8)
      {
         const uint32_t next = ROWS_ON(at, four, mask);
         const __m128i *f    = (const __m128i*)(slice + (size_t)at * 2);
         const __m128i *g    = (const __m128i*)(slice + (size_t)next * 2);
         const __m128i a     = _mm_shuffle_epi8(_mm_loadu_si128(f), turn);
         const __m128i b     = _mm_shuffle_epi8(_mm_loadu_si128(g), turn);
         const __m128i c     = _mm_shuffle_epi8(_mm_loadu_si128(f + 1), turn);
         const __m128i d     = _mm_shuffle_epi8(_mm_loadu_si128(g + 1), turn);
         _mm_storeu_si128((__m128i*)(to  + x * 2), _mm_unpacklo_epi64(a, b));
         _mm_storeu_si128((__m128i*)(to1 + x * 2), _mm_unpackhi_epi64(a, b));
         _mm_storeu_si128((__m128i*)(to2 + x * 2), _mm_unpacklo_epi64(c, d));
         _mm_storeu_si128((__m128i*)(to3 + x * 2), _mm_unpackhi_epi64(c, d));
         at = ROWS_ON(next, four, mask);
      }
   }
   else
   {
      /* a row of the square in each four bytes */
      const __m128i turn = _mm_set_epi8(15, 14, 11, 10, 13, 12, 9, 8, 7, 6, 3, 2, 5, 4, 1, 0);

      for (; count - x >= 16; x += 16)
      {
         __m128i s[4], ab, cd, ef, gh;
         int i;
         for (i = 0; i < 4; i++, at = ROWS_ON(at, four, mask))
            s[i] = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(slice + at)), turn);
         ab = _mm_unpacklo_epi32(s[0], s[1]);
         cd = _mm_unpacklo_epi32(s[2], s[3]);
         ef = _mm_unpackhi_epi32(s[0], s[1]);
         gh = _mm_unpackhi_epi32(s[2], s[3]);
         _mm_storeu_si128((__m128i*)(to  + x), _mm_unpacklo_epi64(ab, cd));
         _mm_storeu_si128((__m128i*)(to1 + x), _mm_unpackhi_epi64(ab, cd));
         _mm_storeu_si128((__m128i*)(to2 + x), _mm_unpacklo_epi64(ef, gh));
         _mm_storeu_si128((__m128i*)(to3 + x), _mm_unpackhi_epi64(ef, gh));
      }
   }

   return x;
}

#endif

void rsx_texture_rows_linear(const struct rsx_texture_rows *rows)
{
   const uint8_t *from = (const uint8_t*)rows->rows_from;
   uint8_t *to         = (uint8_t*)rows->rows_to;
   uint32_t count      = rows->rows_height * rows->rows_depth;
   size_t size         = (size_t)rows->rows_width * rows->rows_texel;

   /* One long row */
   if (size == rows->rows_from_pitch && size == rows->rows_to_pitch)
   {
      size *= count;
      count = count ? 1 : 0;
   }

   for (; count; count--, from += rows->rows_from_pitch, to += rows->rows_to_pitch)
   {
#ifdef ROWS_SSSE3
      if (rows->rows_ssse3 && rows->rows_word > 1)
      {
         rows_words_ssse3(to, from, size, rows->rows_word);
         continue;
      }
#endif
      rows_words(to, from, size, rows->rows_word);
   }
}

void rsx_texture_rows_swizzled(const struct rsx_texture_rows *rows,
      uint32_t width, uint32_t height, uint32_t left, uint32_t top)
{
   const uint32_t texel = rows->rows_texel;
   const uint32_t word  = rows->rows_word;
   uint8_t *to          = (uint8_t*)rows->rows_to;
   uint32_t sides[3], masks[3];
   uint32_t first_x, first_y, one_y, z, at_z = 0;

   sides[0] = width;
   sides[1] = height;
   sides[2] = rows->rows_depth;
   rows_masks(sides, masks);

   first_x  = rows_spread(left, masks[0]);
   first_y  = rows_spread(top, masks[1]);
   one_y    = masks[1] & (0u - masks[1]);

   for (z = 0; z < rows->rows_depth; z++)
   {
      uint32_t at_y = first_y, y = 0;

#ifdef ROWS_SSSE3
      /* Squares of four that begin where the rows do */
      if (rows->rows_ssse3 && (masks[0] & 15u) == 5u && (masks[1] & 15u) == 10u && !((left | top) & 3u))
      {
         for (; rows->rows_height - y >= 4; y += 4)
         {
            const uint8_t *slice = (const uint8_t*)rows->rows_from + (size_t)(at_z | at_y) * texel;
            const uint32_t done  = rows_squares_ssse3(to, rows->rows_to_pitch, slice,
                  first_x, masks[0], rows->rows_width, texel, word);
            uint32_t i;

            for (i = 0; i < 4; i++, to += rows->rows_to_pitch, at_y = ROWS_ON(at_y, one_y, masks[1]))
               if (done < rows->rows_width)
                  rows_texels(to + (size_t)done * texel,
                        (const uint8_t*)rows->rows_from + (size_t)(at_z | at_y) * texel,
                        rows_spread(left + done, masks[0]), masks[0], rows->rows_width - done, texel, word);
         }
      }
#endif

      for (; y < rows->rows_height; y++, to += rows->rows_to_pitch, at_y = ROWS_ON(at_y, one_y, masks[1]))
         rows_texels(to, (const uint8_t*)rows->rows_from + (size_t)(at_z | at_y) * texel,
               first_x, masks[0], rows->rows_width, texel, word);

      at_z = ROWS_ON(at_z, masks[2] & (0u - masks[2]), masks[2]);
   }
}
