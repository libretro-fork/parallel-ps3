/* A copy by the console's 2D unit, worked out for a GPU that has the
 * source as a buffer it drew: which of the source's texels land on which
 * of the destination's.
 *
 * The unit takes an image (a width and a height of texels, from one of
 * them on), makes it larger or smaller, and writes a clipped part of the
 * result. An image can be taken mirrored: to the left within its width, or
 * upwards from its first row.
 *
 * Nothing but arithmetic: any thread. C89. */

#ifndef RSX_IMAGE_COPY_H
#define RSX_IMAGE_COPY_H

#include <stdint.h>

#include <boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

struct rsx_image_copy
{
   uint32_t copy_width;          /* the image as it is read */
   uint32_t copy_height;
   uint32_t copy_scaled_width;   /* and as large as it is made */
   uint32_t copy_scaled_height;
   uint32_t copy_clip_x;         /* the part of that which is written, */
   uint32_t copy_clip_y;         /* to the destination's first texel on */
   uint32_t copy_clip_width;
   uint32_t copy_clip_height;
   bool     copy_mirror_x;
   bool     copy_mirror_y;
};

struct rsx_image_region
{
   /* What is written, in texels */
   uint32_t region_width;
   uint32_t region_height;
   /* Texel for texel and not mirrored: from this one of the source's on */
   bool     region_exact;
   uint32_t region_x;
   uint32_t region_y;
   /* In any case: the source's edges, in its texels, that the written
    * part's left, top, right and bottom edges are at. Mirrored, left is
    * more than right or top more than bottom. */
   float    region_left;
   float    region_top;
   float    region_right;
   float    region_bottom;
};

/* Which texel of a buffer (its first texel at base in memory, its rows
 * pitch bytes apart, texel bytes to each of them) is at address. False when none
 * of its width by height texels is. */
bool rsx_image_texel_at(uint32_t address, uint32_t base, uint32_t pitch,
      uint32_t texel, uint32_t width, uint32_t height, uint32_t *x, uint32_t *y);

/* Whether two pictures in memory with rows as far apart, width bytes wide
 * each and rows high, have no byte in common, though they may be in the same
 * rows. False too when that cannot be told: one starts in the other, and its
 * rows are longer than they are apart. */
bool rsx_image_apart(uint32_t first, uint32_t first_width, uint32_t first_rows,
      uint32_t second, uint32_t second_width, uint32_t second_rows, uint32_t pitch);

/* The copy from a buffer of width by height whose texel x, y is where the
 * image is read from. False when nothing of it is in the buffer. A part of
 * an exact copy that would read past the buffer is left out. */
bool rsx_image_region_of(const struct rsx_image_copy *copy, uint32_t x, uint32_t y,
      uint32_t width, uint32_t height, struct rsx_image_region *region);

/* The largest side of a buffer the GPU takes */
#define RSX_IMAGE_SIDE_MAX 16384u

/* What a buffer of width by height is drawn at, in percent of that: percent
 * (0: 100) where one of its sides is larger than over, and 100 for smaller
 * ones and for one that would be larger than a GPU takes */
uint32_t rsx_image_scale_of(uint32_t width, uint32_t height, uint32_t percent, uint32_t over);

/* Where texel at of a buffer is in it at that scale */
uint32_t rsx_image_scaled(uint32_t at, uint32_t percent);

/* And how long a side of size is: no less than 1 */
uint32_t rsx_image_scaled_side(uint32_t size, uint32_t percent);

#ifdef __cplusplus
}
#endif

#endif
