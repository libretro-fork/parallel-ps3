/* Which parts of one large block of memory are free: taken and given back
 * in any order, where the memory itself is not touched (it is the GPU's).
 * Counted in units, which are the caller's: RSX_BLOCK_RANGES_UNITS at most.
 *
 * The free ranges are in one array in the order they lie in, none next to
 * another. The smallest that is large enough is taken from. No memory is
 * allocated. One thread's at a time. C89. */

#ifndef RSX_BLOCK_RANGES_H
#define RSX_BLOCK_RANGES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RSX_BLOCK_RANGES_UNITS 32768u
#define RSX_BLOCK_RANGES_MOST  2048u
#define RSX_BLOCK_RANGES_NONE  0xFFFFFFFFu

struct rsx_block_ranges
{
   uint16_t ranges_at[RSX_BLOCK_RANGES_MOST];
   uint16_t ranges_size[RSX_BLOCK_RANGES_MOST];
   uint32_t ranges_count;
   uint32_t ranges_free;     /* units free in all */
   uint32_t ranges_units;    /* units there are */
};

/* All of units free */
void rsx_block_ranges_reset(struct rsx_block_ranges *ranges, uint32_t units);

/* Where size units begin that nobody has, at a multiple of align (a power
 * of two); RSX_BLOCK_RANGES_NONE when there is no such place */
uint32_t rsx_block_ranges_take(struct rsx_block_ranges *ranges, uint32_t size, uint32_t align);

/* Given back, as it was taken. (Were there ever more free ranges than the
 * array holds, the smallest would be forgotten.) */
void rsx_block_ranges_give(struct rsx_block_ranges *ranges, uint32_t at, uint32_t size);

#ifdef __cplusplus
}
#endif

#endif
