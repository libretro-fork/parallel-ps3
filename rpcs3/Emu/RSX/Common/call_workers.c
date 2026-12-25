/* Threads that do what they are given (call_workers.h). C89. */

#include <string.h>

#include <rthreads/rthreads.h>

#include "call_workers.h"

static bool workers_next(struct rsx_call_workers *workers)
{
   for (;;)
   {
      void *thing;
      const int claimed = retro_atomic_load_acquire_int(&workers->workers_claimed);

      if (claimed == retro_atomic_load_acquire_int(&workers->workers_given))
         return false;
      /* Read before it is claimed: its place is the giver's again after */
      thing = retro_atomic_load_acquire_ptr(&workers->workers_things[(uint32_t)claimed & (RSX_CALL_WORKERS_THINGS - 1)]);
      if (!retro_atomic_cas_int(&workers->workers_claimed, claimed, (int)((uint32_t)claimed + 1)))
         /* another was first: the one after it */
         continue;
      workers->workers_call(thing);
      retro_atomic_fetch_add_int(&workers->workers_finished, 1);
      return true;
   }
}

static void workers_thread(void *user)
{
   struct rsx_call_workers *workers = (struct rsx_call_workers*)user;

   for (;;)
   {
      /* the word first, then what is waited for: a thing given after this
       * moves the word, and the wait returns at once */
      const int seen = rsx_wake_seen(&workers->workers_wake);

      if (retro_atomic_load_acquire_int(&workers->workers_quit))
         return;
      if (!workers_next(workers))
         rsx_wake_wait(&workers->workers_wake, seen);
   }
}

bool rsx_call_workers_start(struct rsx_call_workers *workers, unsigned count, void (*call)(void *thing))
{
   unsigned i;

   workers->workers_call  = call;
   workers->workers_count = 0;
   for (i = 0; i < RSX_CALL_WORKERS_THINGS; i++)
      retro_atomic_ptr_init(&workers->workers_things[i], NULL);
   retro_atomic_int_init(&workers->workers_given, 0);
   retro_atomic_int_init(&workers->workers_claimed, 0);
   retro_atomic_int_init(&workers->workers_finished, 0);
   retro_atomic_int_init(&workers->workers_quit, 0);
   rsx_wake_init(&workers->workers_wake);

   if (count < 1)
      count = 1;
   if (count > RSX_CALL_WORKERS_MOST)
      count = RSX_CALL_WORKERS_MOST;
   while (workers->workers_count < count)
   {
      void *thread = sthread_create(workers_thread, workers);
      if (!thread)
         break;
      workers->workers_threads[workers->workers_count++] = thread;
   }
   return workers->workers_count != 0;
}

bool rsx_call_workers_give(struct rsx_call_workers *workers, void *thing)
{
   uint32_t given;

   if (!workers->workers_count)
      return false;
   given = (uint32_t)retro_atomic_load_acquire_int(&workers->workers_given);
   if (given - (uint32_t)retro_atomic_load_acquire_int(&workers->workers_claimed) >= RSX_CALL_WORKERS_THINGS)
      return false;
   retro_atomic_store_release_ptr(&workers->workers_things[given & (RSX_CALL_WORKERS_THINGS - 1)], thing);
   retro_atomic_store_release_int(&workers->workers_given, (int)(given + 1));
   rsx_wake_signal(&workers->workers_wake);
   return true;
}

bool rsx_call_workers_busy(struct rsx_call_workers *workers)
{
   return workers->workers_count
      && retro_atomic_load_acquire_int(&workers->workers_given) != retro_atomic_load_acquire_int(&workers->workers_finished);
}

void rsx_call_workers_stop(struct rsx_call_workers *workers)
{
   uint32_t i;

   if (!workers->workers_count)
      return;
   retro_atomic_store_release_int(&workers->workers_quit, 1);
   rsx_wake_signal(&workers->workers_wake);
   for (i = 0; i < workers->workers_count; i++)
      sthread_join((sthread_t*)workers->workers_threads[i]);
   workers->workers_count = 0;
}
