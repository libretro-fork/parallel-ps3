#ifndef CELLSYNC_LINE_H__
#define CELLSYNC_LINE_H__

/* cellSync's objects changed and waited for as a guest's atomic
 * instructions change and wait for them (cellSync.cpp, with the "HLE
 * cellSync" core option).
 *
 * A guest's 128-byte line has a time word (vm's reservation): it moves
 * on by 128 with each write of the line, its low 7 bits count the
 * writers in it at the moment (a shared lock), and CELL_SYNC_LINE_UNIQUE
 * (given by the caller) is a PUTLLC's lock of the whole line. A change
 * made here takes the shared lock, changes the object's word with a
 * compare-and-swap, and moves the time on only when it wrote: other
 * threads' reservations on the line end then, and a failed try leaves
 * them be. The caller tells the threads waiting on the line (vm's
 * reservation notices). */

#include <stdint.h>
#include <retro_atomic.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Takes the line's shared lock unless the line is locked whole (@unique
 * set in its time): 1 when taken */
int cell_sync_line_lock(retro_atomic_64_t *time, uint64_t unique);

/* What a change does to a copy of the object's word (its bytes as in
 * the guest's memory, big-endian): nonzero when it could */
typedef int (*cell_sync_change_t)(void *copy, void *ctx);

#define CELL_SYNC_CHANGED 1 /* what the change returned, for the copy that stuck */
#define CELL_SYNC_STORED  2 /* the word was written (the copy differed) */

/* Changes the 4- or 8-byte word at @word (aligned to its size) as
 * @change says, again on a new copy until a compare-and-swap sticks or
 * nothing is to be written; CELL_SYNC_CHANGED and CELL_SYNC_STORED */
unsigned cell_sync_word_change(void *word, unsigned size,
      cell_sync_change_t change, void *ctx);

/* Lets the shared lock go, moving the time on when @stored: the time
 * before (the one the threads waiting on the line waited from) */
uint64_t cell_sync_line_unlock(retro_atomic_64_t *time, int stored);

/* The time to wait from, after a look at the line */
uint64_t cell_sync_line_time(retro_atomic_64_t *time);

/* Waits until a word is no longer its value: the waiters' flag of the
 * line, the thread's state, the guest's frame clock */
void cell_sync_wait(const void *flag, unsigned flag_value,
      const void *state, unsigned state_value,
      const void *clock, unsigned clock_value);

#ifdef __cplusplus
}
#endif

#endif
