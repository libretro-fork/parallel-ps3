/* Which of a game's draws can be made as one: those that follow each other
 * with nothing changed between them, when together they draw what they draw
 * one after the other. For that the two are of the same kind (by index or
 * not), and each starts no earlier in its buffer than the one before it
 * ended: a draw's parts are put in the order of where they start, and one
 * that is there already is left out, which are not the same where pictures
 * are blended.
 *
 * The caller goes by what the game's commands say: a block begins, has any
 * number of draws, and ends; a chain is the blocks made as one so far.
 *
 * C89. */

#ifndef RSX_DRAW_MERGE_H
#define RSX_DRAW_MERGE_H

#include <stdint.h>
#include <boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

struct rsx_draw_merge
{
   uint32_t merge_kind;      /* the caller's number for how the chain's vertices are named */
   uint32_t merge_vertices;  /* so many since there was one left out; 0: no draw of the kind this goes by */
   uint32_t merge_end;       /* past the last of them */
   bool     merge_joined;    /* a block was put to the chain, and has no draw yet */
};

/* A chain begins, with nothing in it */
void rsx_draw_merge_start(struct rsx_draw_merge *merge);

/* A block begins that is to be put to the chain */
void rsx_draw_merge_block(struct rsx_draw_merge *merge);

/* A draw, of count vertices from first. chained: the chain has more than the
 * block the draw is in. False when it cannot be made with what the chain has:
 * the chain is to end before it, and it is the first of another. primitive
 * is the console's number (CELL_GCM_PRIMITIVE). */
bool rsx_draw_merge_draw(struct rsx_draw_merge *merge, uint32_t primitive, uint32_t kind,
      uint32_t first, uint32_t count, bool chained);

#ifdef __cplusplus
}
#endif

#endif
