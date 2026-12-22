/* Vertex data a frame has already put on the renderer's heap, found again
 * by where it is in the console's memory: a game draws the same mesh for
 * its shadow, its depth and its picture, and it is copied once.
 *
 * A range is found while its frame lasts, while the heap is still where it
 * was written (the heap's epoch), and while the words looked at - its
 * first, its middle and its last - are what they were. A table of a fixed
 * size made with the renderer: nothing is allocated when a range is kept,
 * and a frame's end costs one addition. When it is three quarters full,
 * the frame's further ranges are not kept.
 *
 * One thread. C89. */

#ifndef RSX_VERTEX_RANGES_H
#define RSX_VERTEX_RANGES_H

#include <stdint.h>

#include <boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RSX_VERTEX_RANGES_SLOTS 8192u /* a power of two */

struct rsx_vertex_range
{
   uint64_t range_words[3];
   uint32_t range_address;
   uint32_t range_size;
   uint32_t range_offset;  /* on the heap */
   uint32_t range_epoch;   /* the heap's */
   uint32_t range_frame;   /* ranges_frame when it was kept: another is an empty slot */
};

struct rsx_vertex_ranges
{
   struct rsx_vertex_range *ranges_slots;
   uint32_t ranges_frame;
   uint32_t ranges_used;
};

/* False when there is no memory for it: nothing is then ever found */
bool rsx_vertex_ranges_make(struct rsx_vertex_ranges *ranges);
void rsx_vertex_ranges_free(struct rsx_vertex_ranges *ranges);

/* A frame is over: its ranges are forgotten */
void rsx_vertex_ranges_next(struct rsx_vertex_ranges *ranges);

/* Whether the size bytes that are at address in the console's memory (data:
 * where that is here) are on the heap already, and *offset where */
bool rsx_vertex_ranges_find(const struct rsx_vertex_ranges *ranges, uint32_t address, uint32_t size,
      const void *data, uint32_t epoch, uint32_t *offset);

/* They are, at offset: to be told before they are copied, so that a write
 * the game makes meanwhile is seen */
void rsx_vertex_ranges_keep(struct rsx_vertex_ranges *ranges, uint32_t address, uint32_t size,
      const void *data, uint32_t epoch, uint32_t offset);

#ifdef __cplusplus
}
#endif

#endif
