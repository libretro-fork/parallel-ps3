/* The handles a library gives a game (hle_handles.h): threads that open, use
 * and close the same few at once. What a handle stands for is there as long
 * as anybody uses it, and is given back once. Run under ThreadSanitizer as
 * well. C89. */

#include <stdio.h>

#include <rthreads/rthreads.h>

#include "../../Emu/Cell/Modules/hle_handles.h"
#include "test_common.h"

#define HANDLES 4u
#define THREADS 4
#define ROUNDS  50000

static retro_atomic_int_t       s_slots[HANDLES];
static retro_atomic_int_t       s_next;
static const struct hle_handles s_handles = { s_slots, HANDLES, &s_next };

/* What they stand for: no atomic, so that one used after it was given back,
 * or by two that made it, is seen */
static int s_there[HANDLES];

static retro_atomic_int_t s_wrong;
static retro_atomic_int_t s_made;
static retro_atomic_int_t s_gone;

static void done_with(uint32_t handle)
{
   if (!hle_handles_leave(&s_handles, handle))
      return;
   if (s_there[handle - 1] != 1)
      retro_atomic_fetch_add_int(&s_wrong, 1);
   s_there[handle - 1] = 0;
   retro_atomic_fetch_add_int(&s_gone, 1);
   hle_handles_free(&s_handles, handle);
}

static void play(void *data)
{
   uint32_t seed = (uint32_t)(size_t)data;
   int i;

   for (i = 0; i < ROUNDS; i++)
   {
      uint32_t handle;
      seed   = seed * 1103515245u + 12345u;
      handle = 1 + (seed >> 16) % HANDLES;
      switch ((seed >> 24) % 4)
      {
         case 0:
            handle = hle_handles_take(&s_handles);
            if (!handle)
               break;
            if (s_there[handle - 1])
               retro_atomic_fetch_add_int(&s_wrong, 1);
            s_there[handle - 1] = 1;
            retro_atomic_fetch_add_int(&s_made, 1);
            hle_handles_name(&s_handles, handle);
            break;
         case 1:
            if (hle_handles_close(&s_handles, handle))
               done_with(handle);
            break;
         default:
            if (!hle_handles_enter(&s_handles, handle))
               break;
            if (s_there[handle - 1] != 1)
               retro_atomic_fetch_add_int(&s_wrong, 1);
            done_with(handle);
            break;
      }
   }
}

int main(void)
{
   sthread_t *threads[THREADS];
   uint32_t i;

   for (i = 1; i <= HANDLES; i++)
   {
      TEST_CHECK(hle_handles_take(&s_handles) == i);
      /* taken, and nobody's yet */
      TEST_CHECK(!hle_handles_enter(&s_handles, i) && !hle_handles_close(&s_handles, i));
      hle_handles_name(&s_handles, i);
   }
   TEST_CHECK(!hle_handles_take(&s_handles));
   TEST_CHECK(!hle_handles_enter(&s_handles, 0) && !hle_handles_enter(&s_handles, HANDLES + 1));

   /* closed while it is used: nobody's at once, and given back by the last */
   TEST_CHECK(hle_handles_enter(&s_handles, 2));
   TEST_CHECK(hle_handles_close(&s_handles, 2) && !hle_handles_close(&s_handles, 2) && !hle_handles_enter(&s_handles, 2));
   TEST_CHECK(!hle_handles_leave(&s_handles, 2) && !hle_handles_take(&s_handles));
   TEST_CHECK(hle_handles_leave(&s_handles, 2) && !hle_handles_take(&s_handles));
   hle_handles_free(&s_handles, 2);
   TEST_CHECK(hle_handles_take(&s_handles) == 2);
   hle_handles_name(&s_handles, 2);
   for (i = 1; i <= HANDLES; i++)
   {
      TEST_CHECK(hle_handles_close(&s_handles, i) && hle_handles_leave(&s_handles, i));
      hle_handles_free(&s_handles, i);
   }

   for (i = 0; i < THREADS; i++)
   {
      threads[i] = sthread_create(play, (void*)(size_t)(i + 1));
      TEST_CHECK(threads[i] != NULL);
   }
   for (i = 0; i < THREADS; i++)
      sthread_join(threads[i]);
   for (i = 1; i <= HANDLES; i++)
      if (hle_handles_close(&s_handles, i))
         done_with(i);

   TEST_CHECK(!retro_atomic_load_acquire_int(&s_wrong));
   TEST_CHECK(retro_atomic_load_acquire_int(&s_made) > 0 && retro_atomic_load_acquire_int(&s_made) == retro_atomic_load_acquire_int(&s_gone));
   for (i = 0; i < HANDLES; i++)
      TEST_CHECK(!s_there[i] && !retro_atomic_load_acquire_int(&s_slots[i]));

   printf("test_hle_handles: %s, %d opened and closed\n", test_failures ? "FAIL" : "ok", retro_atomic_load_acquire_int(&s_made));
   return test_failures ? 1 : 0;
}
