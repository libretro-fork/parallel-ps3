/* A part of a swizzled texture: the console keeps such a texture's texels in
 * the order of its two places' bits put between each other (x's first), as
 * many as the smaller side has, and then what the larger side has left. Its
 * sides are powers of two; a part of it can have any place and size.
 *
 * C89. */

#ifndef RSX_SWIZZLE_PART_H
#define RSX_SWIZZLE_PART_H

#include <stdint.h>
#include <boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The rows of a picture (pitch bytes apart) into the part of a texture of
 * width by height that is part_width by part_height from part_x, part_y.
 * texel is 1, 2 or 4 bytes; nothing is turned over. False, and nothing
 * done, when the part is not in the texture or that is none. */
bool rsx_swizzle_part_write(void *texture, uint32_t width, uint32_t height,
      uint32_t part_x, uint32_t part_y, uint32_t part_width, uint32_t part_height,
      const void *rows, uint32_t pitch, uint32_t texel);

/* The other way: the part's texels as rows */
bool rsx_swizzle_part_read(const void *texture, uint32_t width, uint32_t height,
      uint32_t part_x, uint32_t part_y, uint32_t part_width, uint32_t part_height,
      void *rows, uint32_t pitch, uint32_t texel);

#ifdef __cplusplus
}
#endif

#endif
