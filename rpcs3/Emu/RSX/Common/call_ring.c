/* Calls made by one thread and carried out by another: see call_ring.h.
 * C89. */

#include <stdlib.h>
#include <string.h>

#include "call_ring.h"

/* How much is carried out before the maker is told there is room again */
#define CALL_RING_BATCH 0x8000u

static void call_ring_thread(void *userdata)
{
   struct rsx_call_ring *ring = (struct rsx_call_ring*)userdata;
   size_t at                  = 0;

   for (;;)
   {
      const size_t told = retro_atomic_load_acquire_size(&ring->ring_told);
      size_t until;

      if (at == told)
      {
         int key;
         if (retro_atomic_load_acquire_int(&ring->ring_quit))
            break;
         key = retro_eventcount_prepare_wait(&ring->ring_work);
         if (     retro_atomic_load_acquire_size(&ring->ring_told) != at
               || retro_atomic_load_acquire_int(&ring->ring_quit))
         {
            retro_eventcount_cancel_wait(&ring->ring_work);
            continue;
         }
         retro_eventcount_commit_wait(&ring->ring_work, key);
         continue;
      }

      until = told - at > CALL_RING_BATCH ? at + CALL_RING_BATCH : told;
      while (at < until)
      {
         const struct rsx_call_packet *packet = (const struct rsx_call_packet*)(void*)(ring->ring_memory + (at & (ring->ring_size - 1)));
         if (packet->packet_op)
            ring->ring_play(ring->ring_userdata, packet->packet_op, packet + 1);
         at += packet->packet_size;
      }

      retro_atomic_store_release_size(&ring->ring_done, at);
      retro_eventcount_notify(&ring->ring_progress);
   }
}

bool rsx_call_ring_start(struct rsx_call_ring *ring, size_t size, rsx_call_ring_play_t play, void *userdata)
{
   memset(ring, 0, sizeof(*ring));
   if (!size || (size & (size - 1)) || !(ring->ring_memory = (unsigned char*)malloc(size)))
      return false;
   ring->ring_size     = size;
   ring->ring_play     = play;
   ring->ring_userdata = userdata;
   retro_atomic_size_init(&ring->ring_told, 0);
   retro_atomic_size_init(&ring->ring_done, 0);
   retro_atomic_int_init(&ring->ring_quit, 0);

   if (retro_eventcount_init(&ring->ring_work))
   {
      if (retro_eventcount_init(&ring->ring_progress))
      {
         if ((ring->ring_thread = sthread_create(call_ring_thread, ring)))
            return true;
         retro_eventcount_free(&ring->ring_progress);
      }
      retro_eventcount_free(&ring->ring_work);
   }
   free(ring->ring_memory);
   memset(ring, 0, sizeof(*ring));
   return false;
}

void rsx_call_ring_stop(struct rsx_call_ring *ring)
{
   if (!ring->ring_thread)
      return;
   rsx_call_ring_drain(ring);
   retro_atomic_store_release_int(&ring->ring_quit, 1);
   retro_eventcount_notify(&ring->ring_work);
   sthread_join(ring->ring_thread);
   retro_eventcount_free(&ring->ring_work);
   retro_eventcount_free(&ring->ring_progress);
   free(ring->ring_memory);
   memset(ring, 0, sizeof(*ring));
}

void rsx_call_ring_wake(struct rsx_call_ring *ring)
{
   ring->ring_untold  = 0;
   ring->ring_unwoken = 0;
   retro_atomic_store_release_size(&ring->ring_told, ring->ring_made);
   retro_eventcount_notify(&ring->ring_work);
}

/* Until the other thread is at least at position at */
static void call_ring_wait(struct rsx_call_ring *ring, size_t at)
{
   while (retro_atomic_load_acquire_size(&ring->ring_done) < at)
   {
      const int key = retro_eventcount_prepare_wait(&ring->ring_progress);
      if (retro_atomic_load_acquire_size(&ring->ring_done) >= at)
      {
         retro_eventcount_cancel_wait(&ring->ring_progress);
         break;
      }
      retro_eventcount_commit_wait(&ring->ring_progress, key);
   }
}

void rsx_call_ring_drain(struct rsx_call_ring *ring)
{
   if (retro_atomic_load_acquire_size(&ring->ring_done) < ring->ring_made)
   {
      rsx_call_ring_wake(ring);
      call_ring_wait(ring, ring->ring_made);
   }
   ring->ring_done_seen = ring->ring_made;
}

void rsx_call_ring_until(struct rsx_call_ring *ring, size_t position)
{
   if (ring->ring_done_seen >= position)
      return;
   ring->ring_done_seen = retro_atomic_load_acquire_size(&ring->ring_done);
   if (ring->ring_done_seen < position)
   {
      rsx_call_ring_wake(ring);
      call_ring_wait(ring, position);
      ring->ring_done_seen = retro_atomic_load_acquire_size(&ring->ring_done);
   }
}

void rsx_call_ring_room(struct rsx_call_ring *ring, size_t end)
{
   ring->ring_done_seen = retro_atomic_load_acquire_size(&ring->ring_done);
   if (end - ring->ring_done_seen > ring->ring_size)
   {
      rsx_call_ring_wake(ring);
      call_ring_wait(ring, end - ring->ring_size);
      ring->ring_done_seen = retro_atomic_load_acquire_size(&ring->ring_done);
   }
}
