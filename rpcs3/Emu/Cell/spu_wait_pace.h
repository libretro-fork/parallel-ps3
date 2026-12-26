/* How long an SPU thread that waits for memory to be written sleeps before
 * it looks for itself.
 *
 * Nearly all writes to what an SPU has a reservation on wake those that wait
 * for it. A plain store of a PPU thread's does not, so each sleep has an end,
 * and what is there is looked at then. With nothing written for long that is
 * done less and less often: each sleep is a quarter of what was slept so far.
 * Where a write was found that nothing had woken for, it is not: there each
 * sleep is as short as the first, until there were many with no such write.
 * Which word it was is kept for longer than that (spu_plain_word.h).
 *
 * One thread's own, all of it. C89. */

#ifndef SPU_WAIT_PACE_H
#define SPU_WAIT_PACE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SPU_PLAIN_WRITES 8

/* Short sleeps after the last such write, one or two seconds of them */
#define SPU_PLAIN_SLEEPS 16384

/* Reservations (addresses of 128 bytes) a write was found on that woke
 * nobody, the last few. All zero to begin with */
struct spu_plain_writes
{
   uint32_t plain_addr[SPU_PLAIN_WRITES];
   uint32_t plain_left[SPU_PLAIN_WRITES]; /* short sleeps still to come */
   uint32_t plain_word[SPU_PLAIN_WRITES]; /* what was written, bytes from there; 128 or more: not known */
   uint32_t plain_next;
};

void spu_plain_writes_add(struct spu_plain_writes *writes, uint32_t addr,
      uint32_t word);

/* For a sleep that waits for a write there: whether it is to be a short one,
 * which is counted */
int spu_plain_writes_sleep(struct spu_plain_writes *writes, uint32_t addr);

/* The word there that was written so last, in bytes; 128 or more: not known */
uint32_t spu_plain_writes_word(const struct spu_plain_writes *writes,
      uint32_t addr);

/* Microseconds to sleep now, from least_us to most_us, for a wait that slept
 * *slept_us so far; they are added to it. 0 there begins a wait. */
uint32_t spu_wait_pace_next(uint32_t *slept_us, uint32_t least_us,
      uint32_t most_us);

#ifdef __cplusplus
}
#endif

#endif
