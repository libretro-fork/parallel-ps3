/* Threads that do what one thread gives them, so that it need not stand
 * still for it: the Direct3D 11 renderer's new programs.
 *
 * A ring of things with two counts that only go up: given (the giver's) and
 * claimed (the workers': each takes the next for itself with one compare-
 * and-swap). No lock, and nothing is allocated as something is given; a
 * worker with nothing to do sleeps on a word (rsx_wake.h). What becomes of a
 * thing is for the call to leave in it, and for the giver to look for.
 *
 * There are two such rings: what goes first is taken before all that was
 * given and not begun.
 *
 * One thread gives, asks and stops. C89. */

#ifndef RSX_CALL_WORKERS_H
#define RSX_CALL_WORKERS_H

#include <boolean.h>
#include <stdint.h>
#include <retro_atomic.h>

#include "rsx_wake.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RSX_CALL_WORKERS_THINGS 256u  /* a power of two */
#define RSX_CALL_WORKERS_FIRST  64u   /* as many again that go first; a power of two */
#define RSX_CALL_WORKERS_MOST   16u

struct rsx_call_workers_ring
{
   retro_atomic_int_t ring_given;
   retro_atomic_int_t ring_claimed;
};

struct rsx_call_workers
{
   void             (*workers_call)(void *thing);
   retro_atomic_ptr_t workers_things[RSX_CALL_WORKERS_THINGS];
   retro_atomic_ptr_t workers_first[RSX_CALL_WORKERS_FIRST];
   struct rsx_call_workers_ring workers_rings[2];   /* of workers_first, and of workers_things */
   retro_atomic_int_t workers_finished;
   retro_atomic_int_t workers_quit;
   rsx_wake_t         workers_wake;
   void              *workers_threads[RSX_CALL_WORKERS_MOST];
   uint32_t           workers_count;
};

/* Starts count threads (1 to RSX_CALL_WORKERS_MOST), as far as they can be
 * started, which make that call with each thing given. False when none
 * can. */
bool rsx_call_workers_start(struct rsx_call_workers *workers, unsigned count, void (*call)(void *thing));

/* False, with nothing done, when there are no workers or the ring is full:
 * the caller does it itself */
bool rsx_call_workers_give(struct rsx_call_workers *workers, void *thing);

/* As that, before all that is not begun: for what is missed the most. In its
 * turn after all when as many that go first are waiting as there is room
 * for. */
bool rsx_call_workers_give_first(struct rsx_call_workers *workers, void *thing);

/* Whether something that was given is not done yet */
bool rsx_call_workers_busy(struct rsx_call_workers *workers);

/* Each worker is done with what it is at, and gone. What none had begun is
 * not done. */
void rsx_call_workers_stop(struct rsx_call_workers *workers);

#ifdef __cplusplus
}
#endif

#endif
