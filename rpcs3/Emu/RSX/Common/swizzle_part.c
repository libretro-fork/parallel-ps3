#include "swizzle_part.h"

/* Which bits of a texel's number are x's and which are y's */
static bool rsx_swizzle_masks(uint32_t width, uint32_t height, uint32_t *x_mask, uint32_t *y_mask)
{
   uint32_t bit = 1;
   uint32_t side;

   if (!width || !height || (width & (width - 1)) || (height & (height - 1)) || width > 4096 || height > 4096)
      return false;

   *x_mask = 0;
   *y_mask = 0;
   for (side = 1; side < width || side < height; side <<= 1)
   {
      if (side < width)
      {
         *x_mask |= bit;
         bit    <<= 1;
      }
      if (side < height)
      {
         *y_mask |= bit;
         bit    <<= 1;
      }
   }
   return true;
}

/* A number's bits put where a mask has its own */
static uint32_t rsx_swizzle_place(uint32_t value, uint32_t mask)
{
   uint32_t placed = 0;
   while (mask && value)
   {
      const uint32_t lowest = mask & (0u - mask);
      if (value & 1)
         placed |= lowest;
      value >>= 1;
      mask   &= mask - 1;
   }
   return placed;
}

static bool rsx_swizzle_inside(uint32_t side, uint32_t at, uint32_t size)
{
   return at <= side && size <= side - at;
}

/* The next of x's or y's places: counted up in the mask's bits alone */
#define RSX_SWIZZLE_NEXT(at, mask) (((at) - (mask)) & (mask))

#define RSX_SWIZZLE_ROWS(type, to, from) \
   for (y = 0; y < part_height; y++) \
   { \
      const uint32_t row = y * (pitch / (uint32_t)sizeof(type)); \
      uint32_t at_x      = first_x; \
      for (x = 0; x < part_width; x++) \
      { \
         to = from; \
         at_x = RSX_SWIZZLE_NEXT(at_x, x_mask); \
      } \
      at_y = RSX_SWIZZLE_NEXT(at_y, y_mask); \
   }

bool rsx_swizzle_part_write(void *texture, uint32_t width, uint32_t height,
      uint32_t part_x, uint32_t part_y, uint32_t part_width, uint32_t part_height,
      const void *rows, uint32_t pitch, uint32_t texel)
{
   uint32_t x_mask, y_mask, first_x, at_y, x, y;

   if (     !rsx_swizzle_masks(width, height, &x_mask, &y_mask)
         || !rsx_swizzle_inside(width, part_x, part_width) || !rsx_swizzle_inside(height, part_y, part_height))
      return false;

   first_x = rsx_swizzle_place(part_x, x_mask);
   at_y    = rsx_swizzle_place(part_y, y_mask);

   switch (texel)
   {
      case 1:
         RSX_SWIZZLE_ROWS(uint8_t, ((uint8_t*)texture)[at_x | at_y], ((const uint8_t*)rows)[row + x])
         return true;
      case 2:
         RSX_SWIZZLE_ROWS(uint16_t, ((uint16_t*)texture)[at_x | at_y], ((const uint16_t*)rows)[row + x])
         return true;
      case 4:
         RSX_SWIZZLE_ROWS(uint32_t, ((uint32_t*)texture)[at_x | at_y], ((const uint32_t*)rows)[row + x])
         return true;
      default:
         break;
   }
   return false;
}

bool rsx_swizzle_part_read(const void *texture, uint32_t width, uint32_t height,
      uint32_t part_x, uint32_t part_y, uint32_t part_width, uint32_t part_height,
      void *rows, uint32_t pitch, uint32_t texel)
{
   uint32_t x_mask, y_mask, first_x, at_y, x, y;

   if (     !rsx_swizzle_masks(width, height, &x_mask, &y_mask)
         || !rsx_swizzle_inside(width, part_x, part_width) || !rsx_swizzle_inside(height, part_y, part_height))
      return false;

   first_x = rsx_swizzle_place(part_x, x_mask);
   at_y    = rsx_swizzle_place(part_y, y_mask);

   switch (texel)
   {
      case 1:
         RSX_SWIZZLE_ROWS(uint8_t, ((uint8_t*)rows)[row + x], ((const uint8_t*)texture)[at_x | at_y])
         return true;
      case 2:
         RSX_SWIZZLE_ROWS(uint16_t, ((uint16_t*)rows)[row + x], ((const uint16_t*)texture)[at_x | at_y])
         return true;
      case 4:
         RSX_SWIZZLE_ROWS(uint32_t, ((uint32_t*)rows)[row + x], ((const uint32_t*)texture)[at_x | at_y])
         return true;
      default:
         break;
   }
   return false;
}
