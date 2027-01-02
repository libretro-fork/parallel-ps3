/* The handles a library gives a game: see hle_handles.h. C89. */

#include "hle_handles.h"

#define HANDLE_NAMED 1
#define HANDLE_USE   2

uint32_t hle_handles_take(const struct hle_handles *h)
{
   const uint32_t from = (uint32_t)retro_atomic_load_acquire_int(h->handles_next) % h->handles_count;
   uint32_t i;

   for (i = 0; i < h->handles_count; i++)
   {
      const uint32_t at = (from + i) % h->handles_count;
      if (     !retro_atomic_load_acquire_int(&h->handles_slots[at])
            && retro_atomic_cas_int(&h->handles_slots[at], 0, HANDLE_USE))
      {
         /* a handle that was closed is not given again at once */
         retro_atomic_store_release_int(h->handles_next, (int)(at + 1));
         return at + 1;
      }
   }
   return 0;
}

void hle_handles_name(const struct hle_handles *h, uint32_t handle)
{
   retro_atomic_store_release_int(&h->handles_slots[handle - 1], HANDLE_NAMED);
}

/* A named slot's word changed by change */
static int handles_change(const struct hle_handles *h, uint32_t handle, int change)
{
   retro_atomic_int_t *slot;
   int now;

   if (!handle || handle > h->handles_count)
      return 0;
   slot = &h->handles_slots[handle - 1];
   do
   {
      now = retro_atomic_load_acquire_int(slot);
      if (!(now & HANDLE_NAMED))
         return 0;
   } while (!retro_atomic_cas_int(slot, now, now + change));
   return 1;
}

int hle_handles_enter(const struct hle_handles *h, uint32_t handle)
{
   return handles_change(h, handle, HANDLE_USE);
}

int hle_handles_close(const struct hle_handles *h, uint32_t handle)
{
   return handles_change(h, handle, HANDLE_USE - HANDLE_NAMED);
}

int hle_handles_leave(const struct hle_handles *h, uint32_t handle)
{
   retro_atomic_int_t *slot = &h->handles_slots[handle - 1];
   int now;

   do
   {
      now = retro_atomic_load_acquire_int(slot);
      /* the last of a closed one: still taken, so that nobody has it while
       * what it stands for is given back */
      if (now == HANDLE_USE)
         return 1;
   } while (!retro_atomic_cas_int(slot, now, now - HANDLE_USE));
   return 0;
}

void hle_handles_free(const struct hle_handles *h, uint32_t handle)
{
   retro_atomic_store_release_int(&h->handles_slots[handle - 1], 0);
}
