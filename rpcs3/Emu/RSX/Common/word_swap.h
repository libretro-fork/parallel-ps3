/* Words of 32 bits taken from the console's byte order to this one's: what
 * the game's command list sets a run of registers to. */

#ifndef RSX_WORD_SWAP_H
#define RSX_WORD_SWAP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What the processor has (nothing else than x86 looks at it). Here and in
 * index_expand.h */
#define RSX_SIMD_NONE   0
#define RSX_SIMD_SSE41  1
#define RSX_SIMD_AVX2   2
#define RSX_SIMD_AVX512 3   /* F, BW, DQ, CD, VL */
#define RSX_SIMD_VBMI2  4   /* and VBMI2 */

/* to may be from; else they do not meet. to is not read. */
void rsx_words_swap(uint32_t *to, const uint32_t *from, uint32_t count, int simd);

/* The same, and whether what was at to was anything else (1) or not (0) */
int rsx_words_swap_differ(uint32_t *to, const uint32_t *from, uint32_t count, int simd);

#ifdef __cplusplus
}
#endif

#endif
