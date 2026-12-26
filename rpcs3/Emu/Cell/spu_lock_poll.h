/* An SPU program that waits by taking a lock, looking at what the lock is
 * for, and giving it back, over and over: SPURS's job queues do when they
 * are asked for a job and have none. Every round writes the line twice, so
 * it is not seen as a wait by what looks for one reservation read again.
 *
 * It is one here when 64 rounds running were the same: the same two
 * instructions wrote the line, it was left as it was found, each within a
 * few microseconds of the last, all by this thread, with no other MFC
 * command between. The thread can then sleep until the line is written.
 *
 * It must not while it holds the lock. That is known by both of:
 * - a lock is taken by writing something where there was zero and given back
 *   by writing zero there again (one to four bytes, nothing else changed);
 * - what a lock is for is looked at while it is held: the line is read again
 *   before it is given back, over and above the read a write needs, and is
 *   not read between giving it back and taking it but for that one. A count
 *   that is taken by going to zero has it the other way round, and is never
 *   taken for a wait.
 *
 * One thread's own, all of it. C89. */

#ifndef SPU_LOCK_POLL_H
#define SPU_LOCK_POLL_H

#include <boolean.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SPU_LOCK_POLL_ROUNDS 64u

/* Ticks of the time stamp counter a round can take */
#define SPU_LOCK_POLL_TICKS  20000u

/* All zero to begin with */
struct spu_lock_poll
{
   uint64_t poll_given;    /* when it was given back last */
   uint32_t poll_addr;     /* of the line */
   uint32_t poll_take_pc;
   uint32_t poll_give_pc;
   uint32_t poll_reads;    /* since the last write */
   uint32_t poll_rounds;   /* the same so far */
   uint8_t  poll_held;
   uint8_t  poll_first;    /* the bytes of the lock */
   uint8_t  poll_last;
   uint8_t  poll_line[128]; /* as it was left */
};

/* A reservation is read (GETLLAR) */
void spu_lock_poll_read(struct spu_lock_poll *poll, uint32_t addr);

/* A reservation's line was written (PUTLLC, with success): what was there,
 * and what is now. True when the thread waits and the lock is free. */
bool spu_lock_poll_write(struct spu_lock_poll *poll, uint32_t addr, uint32_t pc,
      const void *before, const void *after, uint64_t now);

/* The thread slept after that: not a part of the round */
void spu_lock_poll_slept(struct spu_lock_poll *poll, uint64_t now);

/* Any other MFC command, or such a write that failed */
void spu_lock_poll_other(struct spu_lock_poll *poll);

#ifdef __cplusplus
}
#endif

#endif
