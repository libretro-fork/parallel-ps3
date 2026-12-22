/* What a draw was made with the frame before, for the motion a temporal
 * upscaler is given: a draw of this frame is matched with the draw of the
 * frame before that has the same signature (what it draws: its programs,
 * its vertices' place and count) and the same ordinal among the draws of
 * that signature, counted from the start of the frame - and is handed what
 * that draw kept: a block of bytes, here the constants its vertex program
 * ran with.
 *
 * A frame's blocks are kept one after another in memory that is grown to
 * what the largest frame needed and then stays; nothing is allocated in a
 * frame that is no larger than one before. A block handed back is the frame
 * before's own (nothing is copied out) and stays until the frame after is
 * begun.
 *
 * One thread. C89. */

#ifndef RSX_DRAW_HISTORY_H
#define RSX_DRAW_HISTORY_H

#include <stddef.h>
#include <stdint.h>
#include <boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

struct rsx_draw_history_entry
{
   uint64_t entry_signature;
   uint32_t entry_ordinal;
   uint32_t entry_block;      /* where its block is in the frame's memory, + 1; 0: an empty place */
   uint32_t entry_size;
   uint32_t entry_unused;
};

struct rsx_draw_history_frame
{
   uint8_t *frame_blocks;
   size_t   frame_used;
   size_t   frame_room;
   struct rsx_draw_history_entry *frame_entries;   /* by signature and ordinal */
   uint32_t frame_entries_room;                    /* a power of two */
   uint32_t frame_entries_used;
};

struct rsx_draw_history
{
   struct rsx_draw_history_frame history_frames[2];
   unsigned history_now;        /* which of the two is this frame's */
   /* the block kept last, for a draw that keeps the same again */
   uint64_t history_last_tag;
   uint32_t history_last_block;
   uint32_t history_last_size;
   /* draws of this frame, and how many found their draw of the frame before */
   uint32_t history_draws;
   uint32_t history_matched;
};

bool rsx_draw_history_make(struct rsx_draw_history *history);
void rsx_draw_history_free(struct rsx_draw_history *history);

/* A frame begins: this frame's draws become the frame before's, and the
 * frame before that is forgotten. */
void rsx_draw_history_next(struct rsx_draw_history *history);

/* Nothing of the frames before applies to the next (a cut, a state load) */
void rsx_draw_history_reset(struct rsx_draw_history *history);

/* A draw: keeps its block - size bytes at block - for the frame after,
 * and gives the block the matching draw of the frame before kept (its size
 * in *before_size), or NULL when no draw matches. tag names the block's
 * contents: a draw with the tag of the draw before it keeps nothing new
 * (0: always kept). A draw that cannot be kept (no memory) is matched all
 * the same. */
const void *rsx_draw_history_draw(struct rsx_draw_history *history, uint64_t signature,
      const void *block, uint32_t size, uint64_t tag, uint32_t *before_size);

#ifdef __cplusplus
}
#endif

#endif
