/* When a finished frame may be shown (libretro_frame_due.h). C89. */

#include <retro_atomic.h>

#include "libretro_frame_due.h"

static retro_atomic_int_t s_blanks;

/* The renderer's thread's */
static int s_due;
static int s_due_set;

void lr_frame_due_now(int blanks)
{
   retro_atomic_store_release_int(&s_blanks, blanks);
}

void lr_frame_due_at(int blank)
{
   s_due     = blank;
   s_due_set = 1;
}

void lr_frame_due_any(void)
{
   s_due_set = 0;
}

int lr_frame_due_of(void)
{
   return s_due_set ? s_due : retro_atomic_load_acquire_int(&s_blanks);
}

int lr_frame_is_due(int due)
{
   const unsigned left = (unsigned)due - (unsigned)retro_atomic_load_acquire_int(&s_blanks);
   /* one that is far off is of another count: it is shown */
   return !left || left > 4;
}
