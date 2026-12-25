/* Where in the console's memory each level of a texture is, and how much of
 * it the texture takes.
 *
 *  - In rows, every level has the pitch of the first.
 *  - Swizzled, a level's rows have nothing between them.
 *  - A level begins where the one before it ends. A cube's faces come one
 *    after another, each with its levels, and begin at 128 bytes when they
 *    are swizzled.
 *  - With a border a level has a texel more on each side in rows, and four
 *    swizzled, where its sides are then taken up to powers of two.
 *
 * C89. */

#ifndef RSX_TEXTURE_LAYOUT_H
#define RSX_TEXTURE_LAYOUT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct rsx_texture_shape
{
   uint32_t shape_width;         /* texels */
   uint32_t shape_height;
   uint32_t shape_depth;
   uint32_t shape_levels;
   uint32_t shape_faces;         /* 6 of a cube, or 1 */
   uint32_t shape_pitch;         /* bytes; not looked at when swizzled */
   uint32_t shape_block_bytes;
   uint32_t shape_block_width;   /* texels: 1, 2 or 4 */
   uint32_t shape_block_height;  /* 1 or 4 */
   int      shape_swizzled;
   int      shape_border;
};

struct rsx_texture_place
{
   uint32_t place_offset;        /* bytes from the texture's first */
   uint32_t place_size;          /* bytes, with all slices */
   uint32_t place_pitch;         /* blocks from one row to the next */
   uint32_t place_width;         /* texels */
   uint32_t place_height;
   uint32_t place_depth;
   uint32_t place_blocks_across;
   uint32_t place_blocks_down;
   uint32_t place_border;        /* texels on each side */
};

/* The first level of the first face */
void rsx_texture_place_first(const struct rsx_texture_shape *shape, struct rsx_texture_place *place);

/* From one level to the next of the same face */
void rsx_texture_place_level(const struct rsx_texture_shape *shape, struct rsx_texture_place *place);

/* From a face's last level to the next face's first */
void rsx_texture_place_face(const struct rsx_texture_shape *shape, struct rsx_texture_place *place);

/* Bytes from the texture's first to the end of its last level; 0 of one with
 * no height or depth */
uint32_t rsx_texture_shape_size(const struct rsx_texture_shape *shape);

#ifdef __cplusplus
}
#endif

#endif
