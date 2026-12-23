/* A copy by the console's 2D unit, worked out: see image_copy.h. C89. */

#include "image_copy.h"

#include <string.h>

bool rsx_image_texel_at(uint32_t address, uint32_t base, uint32_t pitch,
      uint32_t texel, uint32_t width, uint32_t height, uint32_t *x, uint32_t *y)
{
   uint32_t offset, column;

   if (!pitch || !texel || address < base)
      return false;
   offset = address - base;
   column = offset % pitch;
   if (column % texel || column / texel >= width || offset / pitch >= height)
      return false;
   *x = column / texel;
   *y = offset / pitch;
   return true;
}

bool rsx_image_apart(uint32_t first, uint32_t first_width, uint32_t first_rows,
      uint32_t second, uint32_t second_width, uint32_t second_rows, uint32_t pitch)
{
   uint32_t row, column;

   if (!first_width || !first_rows || !second_width || !second_rows)
      return true;
   if (second < first)
      return rsx_image_apart(second, second_width, second_rows, first, first_width, first_rows, pitch);
   /* past all of it */
   if ((uint64_t)second >= (uint64_t)first + (uint64_t)pitch * (first_rows - 1) + first_width)
      return true;
   if (first_width > pitch || second_width > pitch)
      return false;

   row    = (second - first) / pitch;
   column = (second - first) % pitch;
   if (row >= first_rows)
      return true;
   /* beside it, and no longer than to the start of the next row; or that is
    * the first one's last, and there is no next */
   return column >= first_width && (column + second_width <= pitch || row + 1 >= first_rows);
}

bool rsx_image_region_of(const struct rsx_image_copy *copy, uint32_t x, uint32_t y,
      uint32_t width, uint32_t height, struct rsx_image_region *region)
{
   double across, down, left, top, right, bottom;

   memset(region, 0, sizeof(*region));
   if (!copy->copy_width || !copy->copy_height || !copy->copy_scaled_width || !copy->copy_scaled_height
         || copy->copy_clip_x >= copy->copy_scaled_width || copy->copy_clip_y >= copy->copy_scaled_height
         || x >= width || y >= height)
      return false;

   /* no more than there is of the image */
   region->region_width  = copy->copy_scaled_width  - copy->copy_clip_x;
   region->region_height = copy->copy_scaled_height - copy->copy_clip_y;
   if (region->region_width > copy->copy_clip_width)
      region->region_width = copy->copy_clip_width;
   if (region->region_height > copy->copy_clip_height)
      region->region_height = copy->copy_clip_height;

   region->region_exact = !copy->copy_mirror_x && !copy->copy_mirror_y
      && copy->copy_scaled_width == copy->copy_width && copy->copy_scaled_height == copy->copy_height;
   if (region->region_exact)
   {
      region->region_x = x + copy->copy_clip_x;
      region->region_y = y + copy->copy_clip_y;
      if (region->region_x >= width || region->region_y >= height)
         return false;
      if (region->region_width > width - region->region_x)
         region->region_width = width - region->region_x;
      if (region->region_height > height - region->region_y)
         region->region_height = height - region->region_y;
   }
   if (!region->region_width || !region->region_height)
      return false;

   /* the written part's edges as places in the image, unscaled */
   across = (double)copy->copy_width  / (double)copy->copy_scaled_width;
   down   = (double)copy->copy_height / (double)copy->copy_scaled_height;
   left   = across * copy->copy_clip_x;
   top    = down   * copy->copy_clip_y;
   right  = across * ((double)copy->copy_clip_x + region->region_width);
   bottom = down   * ((double)copy->copy_clip_y + region->region_height);

   /* and in the buffer: mirrored, the image's left edge is its last
    * column's right one; its top the first row's lower one, and it goes up
    * from there */
   if (copy->copy_mirror_x)
   {
      left  = copy->copy_width - left;
      right = copy->copy_width - right;
   }
   if (copy->copy_mirror_y)
   {
      top    = 1.0 - top;
      bottom = 1.0 - bottom;
   }
   region->region_left   = (float)(x + left);
   region->region_right  = (float)(x + right);
   region->region_top    = (float)(y + top);
   region->region_bottom = (float)(y + bottom);
   return true;
}

uint32_t rsx_image_scaled(uint32_t at, uint32_t percent)
{
   return percent == 100 ? at : (uint32_t)((uint64_t)at * percent / 100u);
}

uint32_t rsx_image_scaled_side(uint32_t size, uint32_t percent)
{
   uint32_t scaled = rsx_image_scaled(size, percent);
   return scaled ? scaled : 1;
}

uint32_t rsx_image_scale_of(uint32_t width, uint32_t height, uint32_t percent, uint32_t over)
{
   const uint32_t side = width > height ? width : height;
   if (!percent || side <= over || rsx_image_scaled(side, percent) > RSX_IMAGE_SIDE_MAX)
      return 100;
   return percent;
}
