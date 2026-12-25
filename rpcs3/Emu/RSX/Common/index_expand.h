/* A draw's indices written for the GPU: from the console's byte order to
 * this one's, and, for a primitive the GPU has none of, as those of the
 * triangles or lines that make it.
 *
 * What is written to is memory the GPU reads (write-combined, uncached): it
 * is written in order, and never read. */

#ifndef RSX_INDEX_EXPAND_H
#define RSX_INDEX_EXPAND_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct rsx_index_span
{
   uint32_t index_min;       /* the lowest and highest used; min > max: none */
   uint32_t index_max;
   uint32_t index_written;   /* how many were written */
};

/* The index that ends a part of the draw: none does */
#define RSX_INDEX_NO_RESTART 0x100000000ull

/* index_size: 2 or 4 bytes, on both sides. restart: the game's restart
 * index, or RSX_INDEX_NO_RESTART. simd: what the processor has, one of
 * word_swap.h's RSX_SIMD_. */

/* A fan or a polygon as triangles: at most rsx_index_fan_count(count) */
void rsx_index_fan(void *to, const void *from, uint32_t count,
      unsigned index_size, uint64_t restart, struct rsx_index_span *span);

/* Quads as two triangles each: at most rsx_index_quads_count(count) */
void rsx_index_quads(void *to, const void *from, uint32_t count,
      unsigned index_size, uint64_t restart, int simd, struct rsx_index_span *span);

/* A line loop as a strip that comes back to where it started, each part of
 * it, with all ones between parts: at most rsx_index_loop_count(count, restarts) */
void rsx_index_loop(void *to, const void *from, uint32_t count,
      unsigned index_size, uint64_t restart, struct rsx_index_span *span);

/* As they are, with the restart index left out: points, lines, triangles */
void rsx_index_skip(void *to, const void *from, uint32_t count,
      unsigned index_size, uint64_t restart, int simd, struct rsx_index_span *span);

/* All of them, with the restart index as all ones: strips */
void rsx_index_copy(void *to, const void *from, uint32_t count,
      unsigned index_size, uint64_t restart, int simd, struct rsx_index_span *span);

/* The same for a draw with no indices of its own, which counts from 0: 4
 * bytes each, all of what the _count has */
void rsx_index_make_fan(uint32_t *to, uint32_t count);
void rsx_index_make_quads(uint32_t *to, uint32_t count);

/* count + 1 */
void rsx_index_make_loop(uint32_t *to, uint32_t count);

uint32_t rsx_index_fan_count(uint32_t count);
uint32_t rsx_index_quads_count(uint32_t count);
uint32_t rsx_index_loop_count(uint32_t count, int restarts);

#ifdef __cplusplus
}
#endif

#endif
