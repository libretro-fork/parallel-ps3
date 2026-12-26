/* A renderer's frames in order (libretro_frame_queue.h). C89. */

#include "libretro_frame_queue.h"

/* The word: how many wait and which, the oldest first; how many are free and
 * which, the one free longest first */
#define QUEUE_WAITING(q) ((unsigned)(q) & 3u)
#define QUEUE_FIRST(q)   (((unsigned)(q) >> 2) & 15u)
#define QUEUE_SECOND(q)  (((unsigned)(q) >> 6) & 15u)
#define QUEUE_FREE(q)    (((unsigned)(q) >> 10) & 3u)
#define QUEUE_FREE1(q)   (((unsigned)(q) >> 12) & 15u)
#define QUEUE_FREE2(q)   (((unsigned)(q) >> 16) & 15u)

static int queue_word(unsigned waiting, unsigned first, unsigned second,
      unsigned count, unsigned free1, unsigned free2)
{
   return (int)(waiting | first << 2 | second << 6 | count << 10 | free1 << 12 | free2 << 16);
}

void lr_frame_queue_start(retro_atomic_int_t *queue, unsigned free_first, unsigned free_second)
{
   retro_atomic_store_release_int(queue, queue_word(0, 0, 0, 2, free_first, free_second));
}

unsigned lr_frame_queue_publish(retro_atomic_int_t *queue, unsigned slot)
{
   for (;;)
   {
      const int q = retro_atomic_load_acquire_int(queue);
      unsigned next;
      int to;

      if (QUEUE_WAITING(q) == LR_FRAME_QUEUE)
      {
         next = QUEUE_FIRST(q);
         to   = queue_word(LR_FRAME_QUEUE, QUEUE_SECOND(q), slot, QUEUE_FREE(q), QUEUE_FREE1(q), QUEUE_FREE2(q));
      }
      else
      {
         next = QUEUE_FREE1(q);
         to   = queue_word(QUEUE_WAITING(q) + 1, QUEUE_WAITING(q) ? QUEUE_FIRST(q) : slot,
               QUEUE_WAITING(q) ? slot : 0, QUEUE_FREE(q) - 1, QUEUE_FREE2(q), 0);
      }

      if (retro_atomic_cas_int(queue, q, to))
         return next;
   }
}

int lr_frame_queue_waiting(retro_atomic_int_t *queue)
{
   return (int)QUEUE_WAITING(retro_atomic_load_acquire_int(queue));
}

int lr_frame_queue_oldest(retro_atomic_int_t *queue)
{
   const int q = retro_atomic_load_acquire_int(queue);
   return QUEUE_WAITING(q) ? (int)QUEUE_FIRST(q) : -1;
}

unsigned lr_frame_queue_take(retro_atomic_int_t *queue, unsigned back)
{
   for (;;)
   {
      const int q = retro_atomic_load_acquire_int(queue);

      if (retro_atomic_cas_int(queue, q, queue_word(QUEUE_WAITING(q) - 1, QUEUE_SECOND(q), 0,
                  QUEUE_FREE(q) + 1, QUEUE_FREE(q) ? QUEUE_FREE1(q) : back, QUEUE_FREE(q) ? back : 0)))
         return QUEUE_FIRST(q);
   }
}
