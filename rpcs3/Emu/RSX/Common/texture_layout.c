/* Where the levels of a texture are (texture_layout.h). C89. */

#include "texture_layout.h"

static uint32_t layout_side(uint32_t side)
{
   uint32_t up = 1;
   while (up < side)
      up <<= 1;
   return up;
}

/* The rest of a level, by its sides */
static void layout_blocks(const struct rsx_texture_shape *shape, struct rsx_texture_place *place)
{
   uint32_t down;

   place->place_blocks_across = (place->place_width + shape->shape_block_width - 1) / shape->shape_block_width;
   place->place_blocks_down   = (place->place_height + shape->shape_block_height - 1) / shape->shape_block_height;
   down                       = place->place_blocks_down + place->place_border * 2;

   if (!shape->shape_swizzled)
   {
      place->place_pitch = shape->shape_pitch / shape->shape_block_bytes;
      place->place_size  = shape->shape_pitch * down * place->place_depth;
      return;
   }

   place->place_pitch = place->place_blocks_across + place->place_border * 2;
   if (place->place_border)
   {
      place->place_pitch = layout_side(place->place_pitch);
      down               = layout_side(down);
   }
   place->place_size = place->place_pitch * shape->shape_block_bytes * down * place->place_depth;
}

static void layout_first(const struct rsx_texture_shape *shape, struct rsx_texture_place *place, uint32_t offset)
{
   place->place_offset = offset;
   place->place_width  = shape->shape_width;
   place->place_height = shape->shape_height;
   place->place_depth  = shape->shape_depth;
   place->place_border = shape->shape_border ? (shape->shape_swizzled ? 4 : 1) : 0;
   layout_blocks(shape, place);
}

void rsx_texture_place_first(const struct rsx_texture_shape *shape, struct rsx_texture_place *place)
{
   layout_first(shape, place, 0);
}

void rsx_texture_place_level(const struct rsx_texture_shape *shape, struct rsx_texture_place *place)
{
   place->place_offset += place->place_size;
   place->place_width   = place->place_width > 1 ? place->place_width / 2 : 1;
   place->place_height  = place->place_height > 1 ? place->place_height / 2 : 1;
   place->place_depth   = place->place_depth > 1 ? place->place_depth / 2 : 1;
   layout_blocks(shape, place);
}

void rsx_texture_place_face(const struct rsx_texture_shape *shape, struct rsx_texture_place *place)
{
   uint32_t offset = place->place_offset + place->place_size;
   if (shape->shape_swizzled)
      offset = (offset + 127) & ~(uint32_t)127;
   layout_first(shape, place, offset);
}

uint32_t rsx_texture_shape_size(const struct rsx_texture_shape *shape)
{
   struct rsx_texture_place place;
   uint32_t level, face, next;

   if (!shape->shape_height || !shape->shape_depth || !shape->shape_levels || !shape->shape_faces)
      return 0;

   rsx_texture_place_first(shape, &place);
   for (level = 1; level < shape->shape_levels; level++)
      rsx_texture_place_level(shape, &place);

   /* the faces are alike */
   face = place.place_offset + place.place_size;
   next = shape->shape_swizzled ? (face + 127) & ~(uint32_t)127 : face;
   return next * (shape->shape_faces - 1) + face;
}
