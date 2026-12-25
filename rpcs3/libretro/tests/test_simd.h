/* The highest of word_swap.h's RSX_SIMD_ that this processor has */

#ifndef TEST_SIMD_H
#define TEST_SIMD_H

#include "../../Emu/RSX/Common/word_swap.h"

static int test_simd_level(void)
{
#if defined(__x86_64__)
   __builtin_cpu_init();
   if (!__builtin_cpu_supports("sse4.1"))
      return RSX_SIMD_NONE;
   if (!__builtin_cpu_supports("avx2"))
      return RSX_SIMD_SSE41;
   if (!__builtin_cpu_supports("avx512f") || !__builtin_cpu_supports("avx512bw") || !__builtin_cpu_supports("avx512dq")
         || !__builtin_cpu_supports("avx512cd") || !__builtin_cpu_supports("avx512vl"))
      return RSX_SIMD_AVX2;
   return __builtin_cpu_supports("avx512vbmi2") ? RSX_SIMD_VBMI2 : RSX_SIMD_AVX512;
#else
   return RSX_SIMD_NONE;
#endif
}

#endif
