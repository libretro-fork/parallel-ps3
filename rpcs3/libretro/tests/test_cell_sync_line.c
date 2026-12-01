/* cellSync's objects changed and waited for as guest atomics are
 * (Emu/Cell/Modules/cellSync_line.c).
 *
 * - Alone: a change that writes moves the line's time on by 128 and
 *   reports it stored; one that cannot (a held lock's try) leaves the
 *   word and the time; a whole-line lock refuses the shared one.
 * - Four threads (50000 rounds each) take a cellSyncMutex-like lock
 *   (rel and acq in one 32-bit word, big-endian) with try-lock and let
 *   it go, stepping a counter under it twice: the counter is never seen
 *   odd under the lock and ends right, the time moved on by 128 for
 *   each write and no more, and no shared lock is left.
 * - A waiter on a flag, as the try-and-wait loop waits: woken by the
 *   change of the flag, and returns at once when the flag is already
 *   past what it saw. */

#include "../../Emu/Cell/Modules/cellSync_line.h"
#include "test_common.h"

#include <pthread.h>
#include <retro_atomic.h>
#include <rthreads/retro_waitaddr.h>

#define UNIQUE 64u

static retro_atomic_64_t line_time;
static retro_atomic_int_t mutex_word; /* rel, acq: two big-endian 16-bit halves */

static unsigned be16(const unsigned char *p) { return ((unsigned)p[0] << 8) | p[1]; }
static void set_be16(unsigned char *p, unsigned v) { p[0] = (unsigned char)(v >> 8); p[1] = (unsigned char)v; }

static int try_lock(void *copy, void *ctx)
{
   unsigned char *c = (unsigned char*)copy;
   (void)ctx;
   if (be16(c) != be16(c + 2))
      return 0;
   set_be16(c + 2, (be16(c + 2) + 1) & 0xffff);
   return 1;
}

static int unlock(void *copy, void *ctx)
{
   unsigned char *c = (unsigned char*)copy;
   (void)ctx;
   set_be16(c, (be16(c) + 1) & 0xffff);
   return 1;
}

static unsigned op(cell_sync_change_t f)
{
   unsigned r;
   while (!cell_sync_line_lock(&line_time, UNIQUE)) {}
   r = cell_sync_word_change((void*)&mutex_word, 4, f, NULL);
   cell_sync_line_unlock(&line_time, (r & CELL_SYNC_STORED) != 0);
   return r;
}

static void alone(void)
{
   TEST_CHECK(op(try_lock) == (CELL_SYNC_CHANGED | CELL_SYNC_STORED));
   TEST_CHECK(cell_sync_line_time(&line_time) == 128);
   /* Held: the try cannot, nothing written, the time stays */
   TEST_CHECK(op(try_lock) == 0);
   TEST_CHECK(retro_atomic_load_acquire_64(&line_time) == 128);
   TEST_CHECK(op(unlock) == (CELL_SYNC_CHANGED | CELL_SYNC_STORED));
   TEST_CHECK(retro_atomic_load_acquire_64(&line_time) == 256);
   /* Locked whole (a PUTLLC): no shared lock */
   retro_atomic_store_release_64(&line_time, 256 | UNIQUE);
   TEST_CHECK(!cell_sync_line_lock(&line_time, UNIQUE));
   retro_atomic_store_release_64(&line_time, 256);
   TEST_CHECK(cell_sync_line_lock(&line_time, UNIQUE));
   TEST_CHECK(retro_atomic_load_acquire_64(&line_time) == 257);
   TEST_CHECK(cell_sync_line_unlock(&line_time, 0) == 257);
   TEST_CHECK(retro_atomic_load_acquire_64(&line_time) == 256);
}

#define ROUNDS 50000
#define THREADS 4

static volatile unsigned counter;
static retro_atomic_int_t odd_seen;
static retro_atomic_int_t writes;

static void *locker(void *arg)
{
   int i;
   (void)arg;
   for (i = 0; i < ROUNDS; i++)
   {
      unsigned r;
      while (!((r = op(try_lock)) & CELL_SYNC_CHANGED)) {}
      retro_atomic_fetch_add_int(&writes, 1);
      if (counter & 1)
         retro_atomic_fetch_add_int(&odd_seen, 1);
      counter++;
      counter++;
      op(unlock);
      retro_atomic_fetch_add_int(&writes, 1);
   }
   return NULL;
}

static retro_atomic_int_t flag;
static retro_atomic_int_t woken;

static void *waiter(void *arg)
{
   int state = 0, clock = 0;
   (void)arg;
   cell_sync_wait((const void*)&flag, 0, &state, 0, &clock, 0);
   retro_atomic_store_release_int(&woken, 1);
   return NULL;
}

int main(void)
{
   pthread_t t[THREADS];
   int i, state = 0, clock = 0;

   alone();

   retro_atomic_store_release_64(&line_time, 0);
   retro_atomic_store_release_int(&mutex_word, 0);
   for (i = 0; i < THREADS; i++)
      pthread_create(&t[i], NULL, locker, NULL);
   for (i = 0; i < THREADS; i++)
      pthread_join(t[i], NULL);

   TEST_CHECK(counter == 2u * ROUNDS * THREADS);
   TEST_CHECK(retro_atomic_load_acquire_int(&odd_seen) == 0);
   TEST_CHECK((uint64_t)retro_atomic_load_acquire_64(&line_time)
         == (uint64_t)retro_atomic_load_acquire_int(&writes) * 128);

   pthread_create(&t[0], NULL, waiter, NULL);
   retro_atomic_store_release_int(&flag, 1);
   retro_waitaddr_notify_all((const void*)&flag);
   pthread_join(t[0], NULL);
   TEST_CHECK(retro_atomic_load_acquire_int(&woken) == 1);

   /* Already past: no wait */
   cell_sync_wait((const void*)&flag, 0, &state, 0, &clock, 0);

   if (test_failures)
      return 1;
   printf("cell_sync_line: ok\n");
   return 0;
}
