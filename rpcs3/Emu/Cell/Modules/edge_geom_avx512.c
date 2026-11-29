/* The native EDGE geometry job's transform for culling (edge_geom.c's
 * edge_geom_cull_transform) 16 vertexes at a time, for hosts with
 * AVX-512 (F, VL, DQ, BW): the same operations, lane by lane, as the
 * scalar code - the same bits out. C89. */

#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)

#if defined(__clang__)
#pragma clang attribute push (__attribute__((target("avx512f,avx512vl,avx512dq,avx512bw,fma,popcnt"))), apply_to = function)
#elif defined(__GNUC__)
#pragma GCC target("avx512f,avx512vl,avx512dq,avx512bw,fma,popcnt")
#endif

#include "edge_geom.h"

#include <immintrin.h>

/* The reciprocal estimate's fractions, as the core has them
 * (spu_frest_fraction_lut, Emu/Cell/SPUThread.cpp) */
static const uint32_t frest_fraction[32] =
{
   0x7FFBE0, 0x7F87A6, 0x70EF72, 0x708B40, 0x638B12, 0x633AEA, 0x5792C4, 0x574AA0,
   0x4CCA7E, 0x4C9262, 0x430A44, 0x42D62A, 0x3A2E12, 0x39FDFA, 0x3215E4, 0x31F1D2,
   0x2AA9BE, 0x2A85AC, 0x23D59A, 0x23BD8E, 0x1D8576, 0x1D8576, 0x17AD5A, 0x17AD5A,
   0x124543, 0x124543, 0x0D392D, 0x0D392D, 0x08851A, 0x08851A, 0x041D07, 0x041D07
};

/* job_fma: a lane with a zero to multiply keeps the addend */
static __m512 job_fma16(__m512 a, __m512 b, __m512 c)
{
   const __m512 zero = _mm512_setzero_ps();
   const __mmask16 both = _mm512_cmp_ps_mask(a, zero, _CMP_NEQ_UQ) & _mm512_cmp_ps_mask(b, zero, _CMP_NEQ_UQ);
   return _mm512_mask3_fmadd_ps(a, b, c, both);
}

/* job_fm: a lane with a zero to multiply is +0 */
static __m512 job_fm16(__m512 a, __m512 b)
{
   const __m512 zero = _mm512_setzero_ps();
   const __mmask16 both = _mm512_cmp_ps_mask(a, zero, _CMP_NEQ_UQ) & _mm512_cmp_ps_mask(b, zero, _CMP_NEQ_UQ);
   return _mm512_maskz_mul_ps(both, a, b);
}

/* Infinity and not-a-number to the largest float of their sign */
static __m512 held16(__m512 f)
{
   const __m512i u = _mm512_castps_si512(f);
   const __mmask16 big = _mm512_cmpgt_epu32_mask(_mm512_and_si512(u, _mm512_set1_epi32(0x7fffffff)), _mm512_set1_epi32(0x7f7fffff));
   return _mm512_castsi512_ps(_mm512_mask_or_epi32(u, big, _mm512_and_si512(u, _mm512_set1_epi32((int)0x80000000u)), _mm512_set1_epi32(0x7f7fffff)));
}

/* job_reciprocal: the estimate and its interpolation in whole numbers,
 * then a step of Newton's */
static __m512 reciprocal16(__m512 w, __m512i lo, __m512i hi)
{
   const __m512i a        = _mm512_castps_si512(w);
   const __m512i exponent = _mm512_and_si512(_mm512_srli_epi32(a, 23), _mm512_set1_epi32(0xff));
   const __m512i fraction = _mm512_permutex2var_epi32(lo, _mm512_and_si512(_mm512_srli_epi32(a, 18), _mm512_set1_epi32(31)), hi);
   const __mmask16 zero_e = _mm512_cmpeq_epi32_mask(exponent, _mm512_setzero_si512());
   const __mmask16 small  = _mm512_cmple_epu32_mask(exponent, _mm512_set1_epi32(253));
   __m512i e = _mm512_maskz_mov_epi32(small, _mm512_slli_epi32(_mm512_sub_epi32(_mm512_set1_epi32(253), exponent), 23));
   __m512i estimate, base, ymul, expo, r;
   __mmask16 under, big;
   __m512 rf, one = _mm512_set1_ps(1.0f);

   e = _mm512_mask_mov_epi32(e, zero_e, _mm512_set1_epi32(0x7f800000));
   estimate = _mm512_or_si512(_mm512_or_si512(fraction, _mm512_and_si512(a, _mm512_set1_epi32((int)0x80000000u))), e);
   base  = _mm512_slli_epi32(_mm512_and_si512(estimate, _mm512_set1_epi32(0x007ffc00)), 9);
   ymul  = _mm512_mullo_epi32(_mm512_and_si512(estimate, _mm512_set1_epi32(0x3ff)), _mm512_and_si512(a, _mm512_set1_epi32(0x7ffff)));
   under = _mm512_cmpgt_epu32_mask(ymul, base);
   expo  = _mm512_mask_sub_epi32(_mm512_and_si512(estimate, _mm512_set1_epi32((int)0xff800000u)), under,
                                 _mm512_and_si512(estimate, _mm512_set1_epi32((int)0xff800000u)), _mm512_set1_epi32(0x00800000));
   big   = _mm512_cmpgt_epu32_mask(_mm512_and_si512(expo, _mm512_set1_epi32(0x7fffffff)), _mm512_set1_epi32(0x7f7fffff));
   expo  = _mm512_mask_or_epi32(expo, big, _mm512_and_si512(expo, _mm512_set1_epi32((int)0x80000000u)), _mm512_set1_epi32(0x7f7fffff));
   r     = _mm512_srlv_epi32(_mm512_sub_epi32(base, ymul), _mm512_mask_mov_epi32(_mm512_set1_epi32(9), under, _mm512_set1_epi32(8)));
   rf    = _mm512_castsi512_ps(_mm512_or_si512(expo, _mm512_and_si512(r, _mm512_set1_epi32(0x007fffff))));

   /* job_fma(job_fnms(r, w, 1), r, r) */
   return job_fma16(_mm512_fnmadd_ps(held16(rf), held16(w), one), rf, rf);
}

void edge_geom_transform_avx512(const float *setup, const edge_geom_cell_t *positions, unsigned vertexes, edge_geom_cell_t *out)
{
   /* x, y and z of 16 vertexes from their four-word cells, and back */
   const __m512i pick_lo = _mm512_set_epi32(0, 0, 0, 0, 0, 0, 0, 0, 28, 24, 20, 16, 12, 8, 4, 0);
   const __m512i lo = _mm512_loadu_si512(frest_fraction), hi = _mm512_loadu_si512(frest_fraction + 16);
   const __m512 zero = _mm512_setzero_ps();
   __m512 row[16], scale[3], offset[3], bound[6];
   unsigned v, k;

   for (k = 0; k < 16; k++)
      row[k] = _mm512_set1_ps(setup[k]);
   for (k = 0; k < 3; k++)
   {
      scale[k]  = _mm512_set1_ps(setup[16 + k]);
      offset[k] = _mm512_set1_ps(setup[19 + k]);
   }
   for (k = 0; k < 6; k++)
      bound[k] = _mm512_set1_ps(setup[22 + k]);

   for (v = 0; v < vertexes; v += 16)
   {
      const unsigned n = vertexes - v < 16 ? vertexes - v : 16;
      /* Cells of up to 16 vertexes, four registers of four */
      const __mmask16 m0 = (__mmask16)(n >= 4 ? 0xffff : (1u << (n * 4)) - 1);
      const __mmask16 m1 = (__mmask16)(n >= 8 ? 0xffff : n <= 4 ? 0 : (1u << ((n - 4) * 4)) - 1);
      const __mmask16 m2 = (__mmask16)(n >= 12 ? 0xffff : n <= 8 ? 0 : (1u << ((n - 8) * 4)) - 1);
      const __mmask16 m3 = (__mmask16)(n >= 16 ? 0xffff : n <= 12 ? 0 : (1u << ((n - 12) * 4)) - 1);
      const float *p = &positions[v * 4].f;
      const __m512 c0 = _mm512_maskz_loadu_ps(m0, p), c1 = _mm512_maskz_loadu_ps(m1, p + 16);
      const __m512 c2 = _mm512_maskz_loadu_ps(m2, p + 32), c3 = _mm512_maskz_loadu_ps(m3, p + 48);
      __m512 xyz[3], clip[4], rec, sign, s[3], flags;
      __mmask16 k80, k40, k20, k10, k08, k04, k02;

      for (k = 0; k < 3; k++)
      {
         const __m512i pick = _mm512_add_epi32(pick_lo, _mm512_set1_epi32((int)k));
         const __m512 a = _mm512_permutex2var_ps(c0, pick, c1);
         const __m512 b = _mm512_permutex2var_ps(c2, pick, c3);
         xyz[k] = _mm512_shuffle_f32x4(a, b, _MM_SHUFFLE(1, 0, 1, 0));
      }

      for (k = 0; k < 4; k++)
         clip[k] = job_fma16(xyz[2], row[k * 4 + 2], job_fma16(xyz[1], row[k * 4 + 1], job_fma16(xyz[0], row[k * 4 + 0], row[k * 4 + 3])));

      rec  = reciprocal16(clip[3], lo, hi);
      sign = _mm512_castsi512_ps(_mm512_and_si512(_mm512_castps_si512(clip[3]), _mm512_set1_epi32((int)0x80000000u)));
      for (k = 0; k < 3; k++)
         s[k] = job_fma16(_mm512_xor_ps(job_fm16(clip[k], rec), sign), scale[k], offset[k]);

      k80 = _mm512_cmp_ps_mask(s[0], bound[1], _CMP_GT_OQ);
      k40 = _mm512_cmp_ps_mask(bound[0], s[0], _CMP_GT_OQ);
      k20 = _mm512_cmp_ps_mask(s[1], bound[3], _CMP_GT_OQ);
      k10 = _mm512_cmp_ps_mask(bound[2], s[1], _CMP_GT_OQ);
      k08 = _mm512_cmp_ps_mask(s[2], bound[5], _CMP_GT_OQ);
      k04 = _mm512_cmp_ps_mask(bound[4], s[2], _CMP_GT_OQ);
      k02 = _mm512_cmp_ps_mask(clip[3], zero, _CMP_GT_OQ);
      {
         __m512i f = _mm512_maskz_mov_epi32(k80, _mm512_set1_epi32(0x80));
         f = _mm512_mask_or_epi32(f, k40, f, _mm512_set1_epi32(0x40));
         f = _mm512_mask_or_epi32(f, k20, f, _mm512_set1_epi32(0x20));
         f = _mm512_mask_or_epi32(f, k10, f, _mm512_set1_epi32(0x10));
         f = _mm512_mask_or_epi32(f, k08, f, _mm512_set1_epi32(0x08));
         f = _mm512_mask_or_epi32(f, k04, f, _mm512_set1_epi32(0x04));
         f = _mm512_mask_or_epi32(f, k02, f, _mm512_set1_epi32(0x02));
         flags = _mm512_castsi512_ps(f);
      }

      /* Back to cells: x, y, flags, 0 */
      {
         /* (sx, sy) pairs and (flags, 0) pairs for vertexes 0-7 and 8-15 */
         const __m512 xy_lo = _mm512_unpacklo_ps(s[0], s[1]), xy_hi = _mm512_unpackhi_ps(s[0], s[1]);
         const __m512 fz_lo = _mm512_unpacklo_ps(flags, zero), fz_hi = _mm512_unpackhi_ps(flags, zero);
         /* In each 128-bit lane j: vertexes 4j, 4j+1 (lo) and 4j+2, 4j+3 (hi) */
         const __m512 a = _mm512_castpd_ps(_mm512_unpacklo_pd(_mm512_castps_pd(xy_lo), _mm512_castps_pd(fz_lo)));
         const __m512 b = _mm512_castpd_ps(_mm512_unpackhi_pd(_mm512_castps_pd(xy_lo), _mm512_castps_pd(fz_lo)));
         const __m512 c = _mm512_castpd_ps(_mm512_unpacklo_pd(_mm512_castps_pd(xy_hi), _mm512_castps_pd(fz_hi)));
         const __m512 d = _mm512_castpd_ps(_mm512_unpackhi_pd(_mm512_castps_pd(xy_hi), _mm512_castps_pd(fz_hi)));
         /* a: vertex 4j, b: 4j+1, c: 4j+2, d: 4j+3, in lane j: to registers of
          * vertexes 0-3, 4-7, 8-11, 12-15 */
         const __m512i first  = _mm512_set_epi32(23, 22, 21, 20, 7, 6, 5, 4, 19, 18, 17, 16, 3, 2, 1, 0);
         const __m512 ab_lo = _mm512_permutex2var_ps(a, first, b);   /* v0, v1, v4, v5 */
         const __m512 cd_lo = _mm512_permutex2var_ps(c, first, d);   /* v2, v3, v6, v7 */
         const __m512i second = _mm512_set_epi32(31, 30, 29, 28, 15, 14, 13, 12, 27, 26, 25, 24, 11, 10, 9, 8);
         const __m512 ab_hi = _mm512_permutex2var_ps(a, second, b);  /* v8, v9, v12, v13 */
         const __m512 cd_hi = _mm512_permutex2var_ps(c, second, d);  /* v10, v11, v14, v15 */
         float *o = &out[v * 4].f;
         _mm512_mask_storeu_ps(o,      m0, _mm512_shuffle_f32x4(ab_lo, cd_lo, _MM_SHUFFLE(1, 0, 1, 0)));
         _mm512_mask_storeu_ps(o + 16, m1, _mm512_shuffle_f32x4(ab_lo, cd_lo, _MM_SHUFFLE(3, 2, 3, 2)));
         _mm512_mask_storeu_ps(o + 32, m2, _mm512_shuffle_f32x4(ab_hi, cd_hi, _MM_SHUFFLE(1, 0, 1, 0)));
         _mm512_mask_storeu_ps(o + 48, m3, _mm512_shuffle_f32x4(ab_hi, cd_hi, _MM_SHUFFLE(3, 2, 3, 2)));
      }
   }
}

/* Truncation to a whole number, held at the ends of 32 bits (the SPU's
 * conversion; not-a-number to the bottom) */
static __m512i whole16(__m512 s)
{
   const __mmask16 top = _mm512_cmp_ps_mask(s, _mm512_set1_ps(2147483648.0f), _CMP_GE_OQ);
   return _mm512_mask_mov_epi32(_mm512_cvttps_epi32(s), top, _mm512_set1_epi32(0x7fffffff));
}

/* job_fs: a less b held to the largest float */
static __m512 fs16(__m512 a, __m512 b)
{
   return _mm512_sub_ps(a, held16(b));
}

static __m512 min16(__m512 a, __m512 b)
{
   /* a > b ? b : a */
   return _mm512_mask_mov_ps(a, _mm512_cmp_ps_mask(a, b, _CMP_GT_OQ), b);
}

static __m512 max16(__m512 a, __m512 b)
{
   /* a > b ? a : b */
   return _mm512_mask_mov_ps(b, _mm512_cmp_ps_mask(a, b, _CMP_GT_OQ), a);
}

unsigned edge_geom_cull_triangles_avx512(const edge_geom_cell_t *screen, uint16_t *indexes, unsigned count,
      unsigned mode, unsigned samples, uint32_t facing_sign)
{
   static const uint32_t reach_x[16] = { 1, 0, 3, 2, 3, 1, 1, 0, 0, 3, 2, 1, 1, 1, 0, 2 };
   static const uint32_t reach_y[16] = { 2, 0, 1, 1, 1, 3, 2, 0, 0, 1, 1, 3, 3, 1, 0, 2 };
   const unsigned triangles = count / 3;
   const __m512i rx = _mm512_loadu_si512(reach_x), ry = _mm512_loadu_si512(reach_y);
   const __m512 grid = _mm512_set1_ps(samples == 3 || samples == 4 ? 2.0f : 1.0f), half = _mm512_set1_ps(0.5f);
   const __m512 four = _mm512_set1_ps(4.0f), zero = _mm512_setzero_ps();
   const __m512i sign = _mm512_set1_epi32((int)facing_sign);
   const float *cells = &screen[0].f;
   /* The next triangle of each four: lane k + 1, none for the last of the four */
   const __m512i next_lane = _mm512_set_epi32(0, 15, 14, 13, 0, 11, 10, 9, 0, 7, 6, 5, 0, 3, 2, 1);
   const __mmask16 has_next = 0x7777;
   unsigned t, kept = 0, k;

   if (!mode)
      return count;
   if (mode > 3)
      return 0;

   for (t = 0; t < triangles; t += 16)
   {
      const unsigned n = triangles - t < 16 ? triangles - t : 16;
      const __mmask16 live = (__mmask16)(n == 16 ? 0xffff : (1u << n) - 1);
      const __mmask32 words_lo = (__mmask32)(n * 3 >= 32 ? 0xffffffffu : (1u << (n * 3)) - 1);
      const __mmask32 words_hi = (__mmask32)(n * 3 <= 32 ? 0 : (1u << (n * 3 - 32)) - 1);
      const __m512i lo = _mm512_maskz_loadu_epi16(words_lo, indexes + t * 3);
      const __m512i hi = _mm512_maskz_loadu_epi16(words_hi, indexes + t * 3 + 32);
      __m512i corner[3], fa, fb, fc, all, any;
      __m512 ax, ay, bx, by, cx, cy, area;
      __mmask16 reject, front, facing, small;

      for (k = 0; k < 3; k++)
      {
         const __m512i pick = _mm512_add_epi16(_mm512_set_epi16(
            93, 90, 87, 84, 81, 78, 75, 72, 69, 66, 63, 60, 57, 54, 51, 48,
            45, 42, 39, 36, 33, 30, 27, 24, 21, 18, 15, 12, 9, 6, 3, 0), _mm512_set1_epi16((short)k));
         const __m512i words = _mm512_permutex2var_epi16(lo, pick, hi);
         corner[k] = _mm512_slli_epi32(_mm512_cvtepu16_epi32(_mm512_castsi512_si256(words)), 2);
      }

      ax = _mm512_mask_i32gather_ps(zero, live, corner[0], cells, 4);
      ay = _mm512_mask_i32gather_ps(zero, live, _mm512_add_epi32(corner[0], _mm512_set1_epi32(1)), cells, 4);
      fa = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), live, _mm512_add_epi32(corner[0], _mm512_set1_epi32(2)), cells, 4);
      bx = _mm512_mask_i32gather_ps(zero, live, corner[1], cells, 4);
      by = _mm512_mask_i32gather_ps(zero, live, _mm512_add_epi32(corner[1], _mm512_set1_epi32(1)), cells, 4);
      fb = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), live, _mm512_add_epi32(corner[1], _mm512_set1_epi32(2)), cells, 4);
      cx = _mm512_mask_i32gather_ps(zero, live, corner[2], cells, 4);
      cy = _mm512_mask_i32gather_ps(zero, live, _mm512_add_epi32(corner[2], _mm512_set1_epi32(1)), cells, 4);
      fc = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), live, _mm512_add_epi32(corner[2], _mm512_set1_epi32(2)), cells, 4);

      all = _mm512_and_si512(_mm512_and_si512(fa, fb), fc);
      any = _mm512_or_si512(_mm512_or_si512(fa, fb), fc);

      /* Outside one side of the view, all three; or past the last */
      reject = (__mmask16)(_mm512_test_epi32_mask(all, _mm512_set1_epi32(0xfc)) | (__mmask16)~live);
      /* Wholly in front of the eye and of the near end of the depth range */
      front = (__mmask16)(_mm512_testn_epi32_mask(any, _mm512_set1_epi32(4)) & _mm512_test_epi32_mask(all, _mm512_set1_epi32(2)) & ~reject);

      if (samples == 5)
         area = fs16(job_fm16(fs16(bx, ax), fs16(cy, ay)), job_fm16(fs16(by, ay), fs16(cx, ax)));
      else
         area = _mm512_fmadd_ps(held16(fs16(bx, ax)), held16(fs16(cy, ay)), _mm512_xor_ps(job_fm16(fs16(by, ay), fs16(cx, ax)), _mm512_set1_ps(-0.0f)));
      facing = mode != 1 ? _mm512_cmp_ps_mask(_mm512_castsi512_ps(_mm512_xor_si512(_mm512_castps_si512(area), sign)), zero, _CMP_GT_OQ) : 0;
      reject |= front & facing;
      front &= (__mmask16)~facing;

      if (samples != 5)
      {
         const __m512i ax_ = whole16(job_fma16(ax, grid, half)), bx_ = whole16(job_fma16(bx, grid, half)), cx_ = whole16(job_fma16(cx, grid, half));
         const __m512i ay_ = whole16(job_fma16(ay, grid, half)), by_ = whole16(job_fma16(by, grid, half)), cy_ = whole16(job_fma16(cy, grid, half));
         small = (__mmask16)((_mm512_cmpeq_epi32_mask(ax_, bx_) & _mm512_cmpeq_epi32_mask(bx_, cx_))
                           | (_mm512_cmpeq_epi32_mask(ay_, by_) & _mm512_cmpeq_epi32_mask(by_, cy_)));
      }
      else
      {
         const __m512i low_x = whole16(_mm512_mul_ps(min16(min16(ax, bx), cx), four));
         const __m512i low_y = _mm512_maskz_mov_epi32(live, whole16(_mm512_mul_ps(min16(min16(ay, by), cy), four)));
         const __m512i wide  = _mm512_sub_epi32(whole16(_mm512_mul_ps(max16(max16(ax, bx), cx), four)), low_x);
         const __m512i high  = _mm512_sub_epi32(whole16(_mm512_mul_ps(max16(max16(ay, by), cy), four)), low_y);
         /* The quarter pixel in y from the next triangle's y, sixteen bits up */
         const __m512i next_y = _mm512_maskz_permutexvar_epi32(has_next, next_lane, low_y);
         const __m512i at = _mm512_or_si512(_mm512_and_si512(low_x, _mm512_set1_epi32(3)),
                                            _mm512_and_si512(_mm512_srli_epi32(next_y, 16), _mm512_set1_epi32(0xc)));
         small = (__mmask16)(_mm512_cmpgt_epi32_mask(_mm512_permutexvar_epi32(at, ry), high)
                           & _mm512_cmpgt_epi32_mask(_mm512_permutexvar_epi32(at, rx), wide));
      }
      reject |= front & small;

      /* The kept ones moved up, in their order */
      {
         const __mmask16 keep = (__mmask16)~reject;
         const unsigned got = (unsigned)_mm_popcnt_u32(keep);
         uint32_t i0[16], i1[16], i2[16];
         unsigned j;
         _mm512_storeu_si512(i0, _mm512_maskz_compress_epi32(keep, _mm512_srli_epi32(corner[0], 2)));
         _mm512_storeu_si512(i1, _mm512_maskz_compress_epi32(keep, _mm512_srli_epi32(corner[1], 2)));
         _mm512_storeu_si512(i2, _mm512_maskz_compress_epi32(keep, _mm512_srli_epi32(corner[2], 2)));
         for (j = 0; j < got; j++)
         {
            indexes[(kept + j) * 3]     = (uint16_t)i0[j];
            indexes[(kept + j) * 3 + 1] = (uint16_t)i1[j];
            indexes[(kept + j) * 3 + 2] = (uint16_t)i2[j];
         }
         kept += got;
      }
   }

   return kept * 3;
}

#if defined(__clang__)
#pragma clang attribute pop
#endif

#else

typedef int edge_geom_avx512_unused;

#endif
