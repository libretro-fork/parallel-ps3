/* What a draw was made with the frame before (Emu/RSX/Common/draw_history.c):
 * frames of several thousand draws, three of a signature in a row, each
 * keeping a block that says which frame and which draw it is of; every draw
 * is handed the block of the same draw of the frame before, a draw the
 * frame before did not have is handed none, and so is every draw of the
 * frame after a reset. A run of draws with one tag keeps one block. */

#include <stdio.h>
#include <string.h>

#include "../../Emu/RSX/Common/draw_history.h"
#include "test_common.h"

static unsigned draws_of(unsigned frame)
{
   /* frames of other sizes: memory that grows, and draws with no match */
   return 3000 + (frame % 7) * 4000;
}

int main(void)
{
   struct rsx_draw_history h;
   unsigned f, d, bad = 0, matched = 0;
   uint32_t size = 0;

   TEST_CHECK(rsx_draw_history_make(&h));
   if (test_failures)
      return 1;

   for (f = 0; f < 40; f++)
   {
      unsigned draws = draws_of(f);
      rsx_draw_history_next(&h);
      for (d = 0; d < draws; d++)
      {
         uint64_t signature = 0x1234 + d / 3;
         uint32_t block[64];
         const uint32_t *was;
         unsigned n = 4 + d % 60;

         memset(block, 0, sizeof(block));
         block[0]     = f;
         block[1]     = d;
         block[n - 1] = f ^ d;
         was = (const uint32_t*)rsx_draw_history_draw(&h, signature, block, n * 4, 0, &size);
         if (f == 0 || f == 21 || d >= draws_of(f - 1))
         {
            if (was)
               bad++;
         }
         else if (!was || size != n * 4 || was[0] != f - 1 || was[1] != d || was[n - 1] != ((f - 1) ^ d))
            bad++;
         else
            matched++;
      }
      TEST_CHECK(h.history_draws == draws);
      if (f == 20)
         rsx_draw_history_reset(&h);
   }
   TEST_CHECK(bad == 0);
   TEST_CHECK(matched > 100000);

   /* draws that keep what the draw before kept: one block for the run */
   rsx_draw_history_next(&h);
   {
      uint32_t block[4];
      size_t used;
      block[0] = 1; block[1] = 2; block[2] = 3; block[3] = 4;
      rsx_draw_history_draw(&h, 9, block, 16, 77, &size);
      used = h.history_frames[h.history_now].frame_used;
      rsx_draw_history_draw(&h, 10, block, 16, 77, &size);
      TEST_CHECK(h.history_frames[h.history_now].frame_used == used);
      rsx_draw_history_draw(&h, 11, block, 16, 78, &size);
      TEST_CHECK(h.history_frames[h.history_now].frame_used != used);
      rsx_draw_history_next(&h);
      size = 0;
      TEST_CHECK(rsx_draw_history_draw(&h, 10, block, 16, 0, &size) && size == 16);
      /* a draw that keeps nothing is matched all the same */
      TEST_CHECK(rsx_draw_history_draw(&h, 9, NULL, 0, 0, &size) != NULL);
   }

   printf("test_draw_history: 40 frames, %u draws matched with the frame before, %u wrong: %s\n",
         matched, bad, test_failures ? "FAIL" : "ok");
   rsx_draw_history_free(&h);
   return test_failures ? 1 : 0;
}
