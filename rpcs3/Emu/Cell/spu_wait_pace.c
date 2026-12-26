/* See spu_wait_pace.h. C89. */

#include "spu_wait_pace.h"

int spu_plain_writes_has(const struct spu_plain_writes *writes, uint32_t addr)
{
   int i;

   for (i = 0; i < SPU_PLAIN_WRITES; i++)
      if (writes->plain_addr[i] == addr)
         return addr != 0;
   return 0;
}

void spu_plain_writes_add(struct spu_plain_writes *writes, uint32_t addr)
{
   if (!addr || spu_plain_writes_has(writes, addr))
      return;
   writes->plain_addr[writes->plain_next % SPU_PLAIN_WRITES] = addr;
   writes->plain_next++;
}

uint32_t spu_wait_pace_next(uint32_t *slept_us, uint32_t least_us,
      uint32_t most_us)
{
   uint32_t sleep_us = *slept_us / 4;

   if (sleep_us > most_us)
      sleep_us = most_us;
   if (sleep_us < least_us)
      sleep_us = least_us;

   /* Far past where it makes a difference; it is not to wrap */
   if (*slept_us < 0x40000000u)
      *slept_us += sleep_us;
   return sleep_us;
}
