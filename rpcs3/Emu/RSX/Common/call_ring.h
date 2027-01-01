/* Calls made by one thread and carried out by another, in order.
 *
 * The thread that makes them writes each as a packet into a ring: what it
 * is, and its arguments, which are copied. A thread of the ring's own
 * carries them out. Neither takes a lock or looks at a clock: each waits,
 * when it has to, on the other's position (an eventcount).
 *
 * A packet is not split over the ring's end: one that does not fit before
 * it has a pad put there. Positions are byte counts that only grow. The
 * maker's is told to the other thread every so often and not with each
 * packet, whose line would go back and forth between the two; the same for
 * waking it, which is a call into the system. C89. */

#ifndef RSX_CALL_RING_H
#define RSX_CALL_RING_H

#include <stddef.h>
#include <stdint.h>

#include <boolean.h>
#include <retro_atomic.h>
#include <retro_inline.h>
#include <rthreads/rthreads.h>
#include <rthreads/retro_eventcount.h>

#ifdef __cplusplus
extern "C" {
#endif

struct rsx_call_packet
{
   uint32_t packet_op;    /* the user's, from 1 */
   uint32_t packet_size;  /* bytes, this included; a multiple of 8 */
};

/* Carries out a packet whose arguments are at args, 8-byte aligned: on the
 * ring's thread */
typedef void (*rsx_call_ring_play_t)(void *userdata, uint32_t op, const void *args);

#define RSX_CALL_RING_ALIGN(n) (((size_t)(n) + 7) & ~(size_t)7)

/* A packet's weight is how much it is to carry out. The ring's thread is
 * told of what was made at every 16 of it, and woken at every 1024 */
#define RSX_CALL_RING_TELL 16
#define RSX_CALL_RING_WAKE 1024

struct rsx_call_ring
{
   /* the maker's */
   unsigned char      *ring_memory;
   size_t              ring_size;      /* a power of two */
   size_t              ring_made;      /* its position */
   size_t              ring_done_seen; /* the other's, when last looked at */
   unsigned            ring_untold;
   unsigned            ring_unwoken;
   sthread_t          *ring_thread;
   rsx_call_ring_play_t ring_play;
   void               *ring_userdata;
   char                ring_pad0[64];
   retro_atomic_size_t ring_told;      /* written by the maker */
   retro_atomic_int_t  ring_quit;
   char                ring_pad1[64];
   retro_atomic_size_t ring_done;      /* written by the ring's thread */
   char                ring_pad2[64];
   retro_eventcount_t  ring_work;      /* the ring's thread waits here */
   retro_eventcount_t  ring_progress;  /* the maker waits here */
};

/* A ring of size bytes, a power of two, and its thread. False, with nothing
 * kept, when they cannot be had. No packet may be over a quarter of it. */
bool rsx_call_ring_start(struct rsx_call_ring *ring, size_t size, rsx_call_ring_play_t play, void *userdata);

/* Everything made is carried out, then the thread ends */
void rsx_call_ring_stop(struct rsx_call_ring *ring);

/* ---- the maker's thread alone ---- */

/* The ring's thread told of all that was made, and woken */
void rsx_call_ring_wake(struct rsx_call_ring *ring);

/* Until all that was made is carried out */
void rsx_call_ring_drain(struct rsx_call_ring *ring);

/* Until what was made when ring_made was position is carried out */
void rsx_call_ring_until(struct rsx_call_ring *ring, size_t position);

/* Waits for room up to position end; for rsx_call_ring_begin */
void rsx_call_ring_room(struct rsx_call_ring *ring, size_t end);

/* A packet with this many bytes of arguments: where to write them */
static INLINE void *rsx_call_ring_begin(struct rsx_call_ring *ring, uint32_t op, size_t bytes)
{
   const size_t size = sizeof(struct rsx_call_packet) + RSX_CALL_RING_ALIGN(bytes);
   size_t at         = ring->ring_made & (ring->ring_size - 1);
   struct rsx_call_packet *packet;

   if (at + size > ring->ring_size)
   {
      const size_t pad = ring->ring_size - at;
      if (ring->ring_made + pad + size - ring->ring_done_seen > ring->ring_size)
         rsx_call_ring_room(ring, ring->ring_made + pad + size);
      packet              = (struct rsx_call_packet*)(void*)(ring->ring_memory + at);
      packet->packet_op   = 0;
      packet->packet_size = (uint32_t)pad;
      ring->ring_made    += pad;
      at                  = 0;
   }
   else if (ring->ring_made + size - ring->ring_done_seen > ring->ring_size)
      rsx_call_ring_room(ring, ring->ring_made + size);

   packet              = (struct rsx_call_packet*)(void*)(ring->ring_memory + at);
   packet->packet_op   = op;
   packet->packet_size = (uint32_t)size;
   return packet + 1;
}

/* Its arguments are written */
static INLINE void rsx_call_ring_end(struct rsx_call_ring *ring, unsigned weight)
{
   const struct rsx_call_packet *packet = (const struct rsx_call_packet*)(void*)(ring->ring_memory + (ring->ring_made & (ring->ring_size - 1)));
   ring->ring_made    += packet->packet_size;
   ring->ring_untold  += weight;
   ring->ring_unwoken += weight;
   if (ring->ring_unwoken >= RSX_CALL_RING_WAKE)
      rsx_call_ring_wake(ring);
   else if (ring->ring_untold >= RSX_CALL_RING_TELL)
   {
      ring->ring_untold = 0;
      retro_atomic_store_release_size(&ring->ring_told, ring->ring_made);
   }
}

#ifdef __cplusplus
}
#endif

#endif
