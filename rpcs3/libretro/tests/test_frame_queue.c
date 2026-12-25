/* A renderer's finished frames in order (libretro/libretro_frame_queue.c):
 * the oldest first, each once, no more than two waiting, no slot in two
 * places; and what it is for: frames that take a little longer or shorter
 * than the frontend's own are each shown once, where with the newest alone
 * kept many are not. */

#include <stdio.h>
#include <string.h>

#include "../libretro_frame_queue.h"
#include "test_common.h"

static unsigned seed = 1;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return seed >> 8; }

static void order(void)
{
   retro_atomic_int_t queue;
   int frame_in[4], waits[2];
   int waiting = 0, frame = 0, last = 0, step;
   unsigned draw = 0, show = 3;

   memset(frame_in, 0, sizeof(frame_in));
   lr_frame_queue_start(&queue, 1, 2);

   for (step = 0; step < 200000; step++)
   {
      TEST_CHECK(lr_frame_queue_waiting(&queue) == waiting);

      if (rnd() % 2)
      {
         unsigned next;
         frame_in[draw] = ++frame;
         next           = lr_frame_queue_publish(&queue, draw);
         if (waiting == LR_FRAME_QUEUE)
         {
            TEST_CHECK(frame_in[next] == waits[0]);
            waits[0] = waits[1];
            waiting--;
         }
         waits[waiting++] = frame;
         TEST_CHECK(next < 4 && next != draw && next != show);
         TEST_CHECK(frame_in[next] != waits[0] && (waiting < 2 || frame_in[next] != waits[1]));
         draw = next;
      }
      else if (waiting)
      {
         show = lr_frame_queue_take(&queue, show);
         TEST_CHECK(show < 4 && show != draw);
         TEST_CHECK(frame_in[show] == waits[0] && frame_in[show] > last);
         last     = frame_in[show];
         waits[0] = waits[1];
         waiting--;
      }
   }
}

/* Of 10000 frames at the frontend's own rate, each late or early by up to
 * late of 100: how many were never shown */
static int unseen(int late, int newest_only)
{
   retro_atomic_int_t queue;
   unsigned draw = 0, show = 3;
   int run, frame = 0, shown = 0;

   lr_frame_queue_start(&queue, 1, 2);
   for (run = 0; run < 10000; run++)
   {
      /* all that have finished by now: frame n at n * 100 and what it is
       * late, in the middle between two of the frontend's where it is not */
      static int due = 0;
      if (!run)
         due = 0;
      while (due <= run * 100)
      {
         draw = lr_frame_queue_publish(&queue, draw);
         frame++;
         due  = frame * 100 + (int)(rnd() % (unsigned)(2 * late + 1)) - late;
      }
      while (newest_only && lr_frame_queue_waiting(&queue) > 1)
         show = lr_frame_queue_take(&queue, show);
      if (lr_frame_queue_waiting(&queue))
      {
         show = lr_frame_queue_take(&queue, show);
         shown++;
      }
   }
   return frame - shown - lr_frame_queue_waiting(&queue);
}

int main(void)
{
   int in_order, newest;

   order();
   in_order = unseen(30, 0);
   newest   = unseen(30, 1);
   TEST_CHECK(in_order <= 2);
   TEST_CHECK(newest > 1000);
   printf("test_frame_queue: of 10000 frames up to 30%% early or late %d were never shown, %d with the newest alone kept: %s\n",
         in_order, newest, test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
