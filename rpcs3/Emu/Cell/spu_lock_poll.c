/* SPU programs that wait by taking a lock: see spu_lock_poll.h. C89. */

#include <string.h>

#include "spu_lock_poll.h"

void spu_lock_poll_read(struct spu_lock_poll *poll, uint32_t addr)
{
   if (poll->poll_addr != addr)
   {
      poll->poll_addr   = addr;
      poll->poll_rounds = 0;
      poll->poll_reads  = 0;
      poll->poll_held   = 0;
   }

   poll->poll_reads++;
}

void spu_lock_poll_other(struct spu_lock_poll *poll)
{
   poll->poll_addr = 0;
}

void spu_lock_poll_slept(struct spu_lock_poll *poll, uint64_t now)
{
   poll->poll_given = now;
}

/* The bytes that changed, first to last: false when none did or they are
 * more than four */
static bool spu_lock_poll_changed(const uint8_t *before, const uint8_t *after, unsigned *first, unsigned *last)
{
   unsigned a = 0;
   unsigned b = 127;

   while (a < 120 && !memcmp(before + a, after + a, 8))
      a += 8;
   while (a < 128 && before[a] == after[a])
      a++;
   if (a == 128)
      return false;
   if (a + 4 < 128 && memcmp(before + a + 4, after + a + 4, 124 - a))
      return false;
   if (b > a + 3)
      b = a + 3;
   while (before[b] == after[b])
      b--;
   *first = a;
   *last  = b;
   return true;
}

static bool spu_lock_poll_zero(const uint8_t *line, unsigned first, unsigned last)
{
   for (; first <= last; first++)
      if (line[first])
         return false;
   return true;
}

bool spu_lock_poll_write(struct spu_lock_poll *poll, uint32_t addr, uint32_t pc,
      const void *before, const void *after, uint64_t now)
{
   const uint8_t *was   = (const uint8_t*)before;
   const uint8_t *is    = (const uint8_t*)after;
   const uint32_t reads = poll->poll_reads;
   unsigned first, last;

   if (poll->poll_addr != addr || !spu_lock_poll_changed(was, is, &first, &last))
   {
      spu_lock_poll_other(poll);
      return false;
   }

   poll->poll_reads = 0;

   if (!poll->poll_held)
   {
      if (!spu_lock_poll_zero(was, first, last))
      {
         spu_lock_poll_other(poll);
         return false;
      }

      /* Taken */
      if (reads != 1 || pc != poll->poll_take_pc || memcmp(was, poll->poll_line, 128))
         poll->poll_rounds = 0;
      poll->poll_held    = 1;
      poll->poll_take_pc = pc;
      poll->poll_first   = (uint8_t)first;
      poll->poll_last    = (uint8_t)last;
      return false;
   }

   if (first != poll->poll_first || last != poll->poll_last || !spu_lock_poll_zero(is, first, last))
   {
      spu_lock_poll_other(poll);
      return false;
   }

   /* Given back */
   poll->poll_held = 0;

   if (reads < 2 || pc != poll->poll_give_pc || now - poll->poll_given > SPU_LOCK_POLL_TICKS ||
         memcmp(is, poll->poll_line, 128))
   {
      memcpy(poll->poll_line, is, 128);
      poll->poll_rounds = 0;
   }
   else if (poll->poll_rounds < SPU_LOCK_POLL_ROUNDS)
      poll->poll_rounds++;

   poll->poll_give_pc = pc;
   poll->poll_given   = now;
   return poll->poll_rounds >= SPU_LOCK_POLL_ROUNDS;
}
