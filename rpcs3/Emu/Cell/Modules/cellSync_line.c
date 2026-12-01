/* cellSync's objects changed and waited for as a guest's atomic
 * instructions change and wait for them (cellSync_line.h). */

#include "cellSync_line.h"

#include <string.h>

#include <rthreads/retro_waitaddr.h>

int cell_sync_line_lock(retro_atomic_64_t *time, uint64_t unique)
{
   for (;;)
   {
      int64_t t = retro_atomic_load_acquire_64(time);

      if ((uint64_t)t & unique)
         return 0;

      if (retro_atomic_cas_64(time, t, t + 1))
         return 1;
   }
}

unsigned cell_sync_word_change(void *word, unsigned size,
      cell_sync_change_t change, void *ctx)
{
   for (;;)
   {
      unsigned char before[8];
      unsigned char after[8];
      int changed;

      if (size == 8)
      {
         int64_t v = retro_atomic_load_acquire_64((retro_atomic_64_t*)word);
         memcpy(before, &v, 8);
      }
      else
      {
         int v = retro_atomic_load_acquire_int((retro_atomic_int_t*)word);
         memcpy(before, &v, 4);
      }

      memcpy(after, before, size);
      changed = change(after, ctx) ? CELL_SYNC_CHANGED : 0;

      if (!memcmp(before, after, size))
         return (unsigned)changed;

      if (size == 8)
      {
         int64_t o, n;
         memcpy(&o, before, 8);
         memcpy(&n, after, 8);

         if (retro_atomic_cas_64((retro_atomic_64_t*)word, o, n))
            return (unsigned)changed | CELL_SYNC_STORED;
      }
      else
      {
         int o, n;
         memcpy(&o, before, 4);
         memcpy(&n, after, 4);

         if (retro_atomic_cas_int((retro_atomic_int_t*)word, o, n))
            return (unsigned)changed | CELL_SYNC_STORED;
      }
   }
}

uint64_t cell_sync_line_unlock(retro_atomic_64_t *time, int stored)
{
   /* The lock's 1 back, and a write's 128 on when stored */
   return (uint64_t)retro_atomic_fetch_add_64(time, stored ? 127 : -1);
}

uint64_t cell_sync_line_time(retro_atomic_64_t *time)
{
   return (uint64_t)retro_atomic_load_acquire_64(time) & ~(uint64_t)127;
}

void cell_sync_wait(const void *flag, unsigned flag_value,
      const void *state, unsigned state_value,
      const void *clock, unsigned clock_value)
{
   retro_waitaddr_t list[3];

   list[0].addr  = flag;
   list[0].old   = flag_value;
   list[1].addr  = state;
   list[1].old   = state_value;
   list[2].addr  = clock;
   list[2].old   = clock_value;

   retro_waitaddr_wait(list, 3, -1);
}
