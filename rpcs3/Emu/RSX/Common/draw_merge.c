#include <string.h>

#include "draw_merge.h"

/* How many vertices each of a kind of shapes has that share none with each
 * other; 0 for strips, fans, loops and polygons */
static uint32_t rsx_draw_merge_shape(uint32_t primitive)
{
   switch (primitive)
   {
      case 1: return 1; /* points */
      case 2: return 2; /* lines */
      case 5: return 3; /* triangles */
      case 8: return 4; /* quads */
      default: break;
   }
   return 0;
}

void rsx_draw_merge_start(struct rsx_draw_merge *merge)
{
   memset(merge, 0, sizeof(*merge));
}

void rsx_draw_merge_block(struct rsx_draw_merge *merge)
{
   merge->merge_joined = true;
}

bool rsx_draw_merge_draw(struct rsx_draw_merge *merge, uint32_t primitive, uint32_t kind,
      uint32_t first, uint32_t count, bool chained)
{
   const uint32_t shape = rsx_draw_merge_shape(primitive);
   bool fits            = true;

   if (chained)
   {
      if (merge->merge_joined)
         /* what the block before left over of a shape is dropped where it
          * ends, and is not to be the start of this one's first, which it
          * would be where the one goes on from the other. A chain with no
          * draw in it has vertices this knows nothing of */
         fits = merge->merge_vertices && merge->merge_kind == kind && first >= merge->merge_end
            && (first > merge->merge_end || !shape || !(merge->merge_vertices % shape));
      else if (shape && !(merge->merge_vertices % shape))
         /* in the middle of a block, where it can be parted */
         fits = !merge->merge_vertices || (merge->merge_kind == kind && first >= merge->merge_end);
   }

   if (!fits)
      rsx_draw_merge_start(merge);

   merge->merge_joined    = false;
   merge->merge_kind      = kind;
   merge->merge_vertices  = first == merge->merge_end ? merge->merge_vertices + count : count;
   if (first + count > merge->merge_end)
      merge->merge_end = first + count;
   return fits;
}
