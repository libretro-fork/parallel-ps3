/* Frames that are for one of the frontend's frames (libretro_frame_due.c),
 * through the Direct3D renderers' hand-over: a game that flips every second
 * blank, its picture handed over at any time before or after retro_run
 * comes, is shown every second frame. */

#include "../libretro_d3d11_frames.h"
#include "../libretro_frame_due.h"
#include "test_common.h"

static unsigned seed = 1;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return seed >> 16; }

static bool make(void *ud, unsigned slot, int w, int h) { (void)ud; (void)slot; (void)w; (void)h; return true; }
static void tell(void *ud, uint64_t value) { (void)ud; (void)value; }
static bool open_slot(void *ud, unsigned slot) { (void)ud; (void)slot; return true; }

static void draw(int number)
{
   TEST_CHECK(lr_d3d11_frames_draw_slot(number, 1) >= 0);
   lr_d3d11_frames_publish();
}

static bool past(void *ud, uint64_t value)
{
   (void)ud;
   (void)value;
   return true;
}

int main(void)
{
   struct lr_d3d11_frames_ops ops;
   int start, i;

   ops.draw_make   = make;
   ops.draw_signal = tell;
   ops.draw_wait   = tell;
   ops.draw_past   = past;
   ops.show_open   = open_slot;
   ops.show_wait   = tell;
   ops.show_signal = tell;

   /* the count begins anywhere, and wraps */
   for (start = -8; start < 8; start += 5)
   {
      const int first = start < 0 ? 0x7FFFFFF8 : start;
      int number = 1, w = 0, h = 0, shown = 0;

      lr_d3d11_frames_reset();
      lr_d3d11_frames_set_ops(&ops, NULL);
      lr_frame_due_any();
      lr_frame_due_now(first);

      /* no word of when: as they come */
      draw(number);
      TEST_CHECK(lr_d3d11_frames_take(&w, &h) >= 0 && w == number);
      number++;

      for (i = 1; i < 60; i++)
      {
         const int blank = (int)((unsigned)first + (unsigned)i);

         /* the picture for blank i is finished somewhere in the two frames
          * before it: here, once retro_run has been, ... */
         if ((i & 1) && (rnd() & 1))
         {
            lr_frame_due_at((int)((unsigned)blank + 1u));
            draw(number++);
            lr_frame_due_any();
            /* not to be had before that */
            lr_frame_due_now(blank);
            TEST_CHECK(lr_d3d11_frames_take(&w, &h) == -1);
         }
         else if (i & 1)
         {
            lr_frame_due_now(blank);
            TEST_CHECK(lr_d3d11_frames_take(&w, &h) == -1);
            lr_frame_due_at((int)((unsigned)blank + 1u));
            draw(number++);
            lr_frame_due_any();
         }
         else
         {
            /* and the next can be there as early as the blank is given */
            lr_frame_due_now(blank);
            if (rnd() & 1)
            {
               TEST_CHECK(lr_d3d11_frames_take(&w, &h) >= 0 && w == number - 1);
            }
            else
            {
               lr_frame_due_at((int)((unsigned)blank + 1u));
               draw(number++);
               lr_frame_due_any();
               TEST_CHECK(lr_d3d11_frames_take(&w, &h) >= 0 && w == number - 2);
               TEST_CHECK(lr_d3d11_frames_take(&w, &h) == -1);
               i++;
               lr_frame_due_now((int)((unsigned)first + (unsigned)i));
               TEST_CHECK(lr_d3d11_frames_take(&w, &h) >= 0 && w == number - 1);
               lr_frame_due_at((int)((unsigned)first + (unsigned)i + 1u));
               draw(number++);
               lr_frame_due_any();
               i++;
               lr_frame_due_now((int)((unsigned)first + (unsigned)i));
               TEST_CHECK(lr_d3d11_frames_take(&w, &h) >= 0 && w == number - 1);
            }
            shown++;
         }
      }
      TEST_CHECK(shown > 10);

      /* what is left */
      lr_frame_due_now((int)((unsigned)first + (unsigned)i + 2u));
      while (lr_d3d11_frames_take(&w, &h) >= 0)
         ;

      /* one that is for a blank of another count is not kept back for good */
      lr_frame_due_at((int)((unsigned)first + 100000u));
      draw(number);
      lr_frame_due_any();
      TEST_CHECK(lr_d3d11_frames_take(&w, &h) >= 0 && w == number);
   }

   printf("test_frame_due: %s\n", test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
