/* The handles a library gives a game: numbers from 1 on, each of one of a
 * table's slots. No lock: a slot is a word, whose lowest bit says the handle
 * is a game's and whose others count the calls that are using what it stands
 * for. A handle closed meanwhile is nobody's at once; what it stood for is
 * given back by the last call that uses it. C89. */

#ifndef HLE_HANDLES_H
#define HLE_HANDLES_H

#include <stdint.h>

#include <retro_atomic.h>

struct hle_handles
{
   retro_atomic_int_t *handles_slots;  /* handles_count, all 0 to begin with */
   uint32_t            handles_count;
   retro_atomic_int_t *handles_next;   /* where the next is looked for first */
};

/* A free one, used by the caller and not the game's yet: 0 when there is
 * none. Made the game's with hle_handles_name, once what it stands for is
 * there. */
uint32_t hle_handles_take(const struct hle_handles *h);
void hle_handles_name(const struct hle_handles *h, uint32_t handle);

/* True when it is the game's, and then it is used until hle_handles_leave */
int hle_handles_enter(const struct hle_handles *h, uint32_t handle);

/* No longer the game's: true when it was, and then it is used by the caller,
 * as after hle_handles_enter */
int hle_handles_close(const struct hle_handles *h, uint32_t handle);

/* No longer used by the caller. True when it is closed and nobody uses it
 * any more: then what it stands for is the caller's to give back, and the
 * slot, with hle_handles_free */
int hle_handles_leave(const struct hle_handles *h, uint32_t handle);
void hle_handles_free(const struct hle_handles *h, uint32_t handle);

#endif
