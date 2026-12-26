/* Words of memory that an SPU thread sleeps on and a PPU thread writes with
 * a plain store, which wakes nobody: the end of a list of commands, say.
 *
 * Which word it is was found out once, when a sleep ran out with it changed
 * (spu_wait_pace.h). From then on the SPU thread puts it here, with what it
 * saw there, for as long as it sleeps. Each PPU thread looks, where it comes
 * by anyway - it reads a reservation or makes a system call - whether one of
 * them is not what was seen anymore, and wakes the sleeper. The sleep still
 * has its end: a PPU thread may not come by after its store.
 *
 * Any thread, no locks. C89. */

#ifndef SPU_PLAIN_WORD_H
#define SPU_PLAIN_WORD_H

#include <boolean.h>
#include <stdint.h>

#include <retro_atomic.h>
#include <retro_inline.h>

#ifdef __cplusplus
extern "C" {
#endif

/* As many SPU threads as sleep so at once; one more just does without */
#define SPU_PLAIN_WORDS 8

/* The address in the high half, what was seen in the low one; 0 for none */
extern retro_atomic_64_t  spu_plain_words[SPU_PLAIN_WORDS];
extern retro_atomic_int_t spu_plain_words_put; /* how many there are */

static INLINE bool spu_plain_word_any(void)
{
   return retro_atomic_load_relaxed_int(&spu_plain_words_put) != 0;
}

/* Puts it there: where, or -1 with no room. The word is to be looked at once
 * more afterwards, behind a full fence, before the thread sleeps. */
int spu_plain_word_add(uint32_t addr, uint32_t seen);

/* Takes out what is there, the sleeper after its sleep and a PPU thread
 * before it wakes it: true for the one of them that did. */
bool spu_plain_word_take(int at, uint64_t word);

static INLINE uint64_t spu_plain_word_make(uint32_t addr, uint32_t seen)
{
   return ((uint64_t)addr << 32) | seen;
}

/* The first word of 128 bytes that differs, in bytes; 128 when none does */
uint32_t spu_plain_word_find(const void *seen, const void *now);

#ifdef __cplusplus
}
#endif

#endif
