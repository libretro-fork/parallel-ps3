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
 * frame that is no larger than one before. A block is written where it is
 * kept (rsx_draw_history_block), and one handed back is the frame before's
 * own: nothing is copied in or out. It stays until the frame after is begun.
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
   /* what the body of that block was made of: NULL, not to be used again */
   const void *history_last_body;
   uint64_t history_tag;        /* what rsx_draw_history_block named last */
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

/* The place of a draw's block in this frame's memory, for the draw that is
 * kept next: a head of head_size bytes, put there from head, and a body of
 * body_size after it, which is of body_of (what it is made from: a vertex
 * program) and is the caller's to write when *body_wanted says so. It does
 * not when the block kept last is of the same body_of, nothing was said to
 * have changed since (body_changed, rsx_draw_history_body_gone), and is as
 * large: the body is then there already, and with the same head it is that
 * block itself, which *tag tells. Never NULL while the history was made: in
 * want of memory it is over the frame's first block. */
uint8_t *rsx_draw_history_block(struct rsx_draw_history *history, const void *head, uint32_t head_size,
      uint32_t body_size, const void *body_of, bool body_changed, bool *body_wanted, uint64_t *tag);

/* What the last body was made from changed, and no draw was kept with it */
void rsx_draw_history_body_gone(struct rsx_draw_history *history);

/* A draw: keeps its block - size bytes at block - for the frame after,
 * and gives the block the matching draw of the frame before kept (its size
 * in *before_size), or NULL when no draw matches. tag names the block's
 * contents: a draw with the tag of the draw before it keeps nothing new
 * (0: always kept). A block from rsx_draw_history_block is kept where it
 * is, any other is copied. A draw that cannot be kept (no memory) is
 * matched all the same. */
const void *rsx_draw_history_draw(struct rsx_draw_history *history, uint64_t signature,
      const void *block, uint32_t size, uint64_t tag, uint32_t *before_size);

#ifdef __cplusplus
}
#endif

#endif
