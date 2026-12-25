/* Blocks of one size that are let go of and wanted again soon, by any
 * number of threads with no lock: a few are kept, the rest are the heap's.
 *
 * A slot holds a block or nothing, and a thread takes or fills it with one
 * exchange of the whole pointer, so there is no list to get wrong. The
 * first slots are tried first: the block last given is most often the next
 * one taken, and still in the cache.
 *
 * C89. */

#ifndef LF_BLOCK_SLOTS_H
#define LF_BLOCK_SLOTS_H

#include <stddef.h>

#include <retro_atomic.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LF_BLOCK_SLOTS 32

/* Zeroed: ready, and empty. One size of block for each */
struct lf_block_slots
{
   retro_atomic_ptr_t blocks[LF_BLOCK_SLOTS];
};

/* A block, with whatever is in it. NULL when the memory is not to be had */
void *lf_block_take(struct lf_block_slots *slots, size_t size);

/* A block of lf_block_take's: kept, or freed when there are enough */
void lf_block_give(struct lf_block_slots *slots, void *block);

/* Frees those that are kept. Others may go on taking and giving */
void lf_block_drop(struct lf_block_slots *slots);

#ifdef __cplusplus
}
#endif

#endif
