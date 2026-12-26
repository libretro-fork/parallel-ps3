/* See spu_wait_pace.h. C89. */

#include "spu_wait_pace.h"

static int spu_plain_writes_find(const struct spu_plain_writes *writes,
      uint32_t addr)
{
   int i;

   if (addr)
      for (i = 0; i < SPU_PLAIN_WRITES; i++)
         if (writes->plain_addr[i] == addr)
            return i;
   return -1;
}

void spu_plain_writes_add(struct spu_plain_writes *writes, uint32_t addr,
      uint32_t word)
{
   int at = spu_plain_writes_find(writes, addr);

   if (!addr)
      return;
   if (at < 0)
      at = (int)(writes->plain_next++ % SPU_PLAIN_WRITES);
   writes->plain_addr[at] = addr;
   writes->plain_left[at] = SPU_PLAIN_SLEEPS;
   writes->plain_word[at] = word;
}

int spu_plain_writes_sleep(struct spu_plain_writes *writes, uint32_t addr)
{
   const int at = spu_plain_writes_find(writes, addr);

   if (at < 0 || !writes->plain_left[at])
      return 0;
   writes->plain_left[at]--;
   return 1;
}

uint32_t spu_plain_writes_word(const struct spu_plain_writes *writes,
      uint32_t addr)
{
   const int at = spu_plain_writes_find(writes, addr);

   return at < 0 ? 128 : writes->plain_word[at];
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
