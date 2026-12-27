/* See guest_page_locks.h */

#include <stdlib.h>

#include "guest_page_locks.h"

#include <retro_atomic.h>

#if defined(__SSE2__) || defined(_M_X64) || defined(_M_IX86)
#include <emmintrin.h>
#endif

/* 4 GiB of guest addresses in 4 KiB pages. A page's word: sections that
 * have it locked read-only in the low 14 bits, no-access in the high
 * half, and between them the bit that says somebody other than the
 * texture cache has the page locked (rsx_page_locks_hold) and the bit that
 * says a guest thread has the page in hand (rsx_page_locks_begin_write). */
#define PAGE_SHIFT 12
#define PAGE_COUNT (1u << 20)
#define RO_ONE     1
#define HELD       (1 << 14)
#define PAGE_LAST  0xFFFu
#define IN_HAND    (1 << 15)
#define NA_ONE     (1 << 16)
#define RO_OF(w)   ((uint32_t)(w) & 0x3FFFu)
#define NA_OF(w)   ((uint32_t)(w) >> 16)

static retro_atomic_int_t page_locks[PAGE_COUNT];

/* A note is the page's number plus one; 0 is an empty slot */
static retro_atomic_int_t notes[RSX_PAGE_NOTES];
static retro_atomic_int_t notes_waiting;
/* Where the next one probably has room: those of a run lie in their order,
 * and none is looked for from the start */
static retro_atomic_int_t notes_next;

void rsx_page_locks_reset(void)
{
   uint32_t i;

   for (i = 0; i < PAGE_COUNT; i++)
   {
      /* Most were never touched: leave those pages of the table alone.
       * What somebody else holds is theirs to release. */
      int word = retro_atomic_load_relaxed_int(&page_locks[i]);

      if (word & ~HELD)
         retro_atomic_fetch_and_int(&page_locks[i], HELD);
   }

   for (i = 0; i < RSX_PAGE_NOTES; i++)
      retro_atomic_store_relaxed_int(&notes[i], 0);

   retro_atomic_store_relaxed_int(&notes_next, 0);
   retro_atomic_store_release_int(&notes_waiting, 0);
}

void rsx_page_locks_add(uint32_t first, uint32_t last, int no_access)
{
   uint32_t i;
   uint32_t end = last >> PAGE_SHIFT;

   for (i = first >> PAGE_SHIFT; i <= end; i++)
      retro_atomic_fetch_add_int(&page_locks[i], no_access ? NA_ONE : RO_ONE);
}

void rsx_page_locks_remove(uint32_t first, uint32_t last, int no_access)
{
   uint32_t i;
   uint32_t end = last >> PAGE_SHIFT;

   for (i = first >> PAGE_SHIFT; i <= end; i++)
      retro_atomic_fetch_sub_int(&page_locks[i], no_access ? NA_ONE : RO_ONE);
}

static void pause_a_moment(void)
{
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_IX86)
   _mm_pause();
#endif
}

int rsx_page_locks_begin_write(uint32_t address)
{
   uint32_t page = address >> PAGE_SHIFT;
   int waited    = 0;

   for (;;)
   {
      int word = retro_atomic_load_acquire_int(&page_locks[page]);

      if (word & IN_HAND)
      {
         /* Another guest thread's: it is a protection call from done */
         waited = 1;
         pause_a_moment();
         continue;
      }

      if (waited)
         return 2;

      if (!RO_OF(word) || NA_OF(word) || (word & HELD))
         return 0;

      if (retro_atomic_cas_int(&page_locks[page], word, word | IN_HAND))
         return 1;
   }
}

int rsx_page_locks_end_write(uint32_t address)
{
   uint32_t page = address >> PAGE_SHIFT;
   uint32_t next = (uint32_t)retro_atomic_load_relaxed_int(&notes_next);
   uint32_t i;
   int left = 0;

   for (i = 0; i < RSX_PAGE_NOTES; i++)
   {
      uint32_t at = (next + i) % RSX_PAGE_NOTES;

      if (retro_atomic_load_relaxed_int(&notes[at]))
         continue;

      if (retro_atomic_cas_int(&notes[at], 0, (int)(page + 1)))
      {
         retro_atomic_fetch_add_int(&notes_waiting, 1);
         retro_atomic_store_relaxed_int(&notes_next, (int)((at + 1) % RSX_PAGE_NOTES));
         left = 1;
         break;
      }
   }

   /* The note is there before the page is given up: a lock that waited
    * for the page finds it */
   retro_atomic_fetch_sub_int(&page_locks[page], IN_HAND);
   return left;
}

static void set_held(uint32_t first, uint32_t last, int held)
{
   uint32_t i;
   uint32_t end = last >> PAGE_SHIFT;

   for (i = first >> PAGE_SHIFT; i <= end; i++)
   {
      for (;;)
      {
         int word = retro_atomic_load_acquire_int(&page_locks[i]);
         int want = held ? (word | HELD) : (word & ~HELD);

         if (word == want || retro_atomic_cas_int(&page_locks[i], word, want))
            break;
      }
   }
}

void rsx_page_locks_hold(uint32_t first, uint32_t last)
{
   set_held(first, last, 1);
}

void rsx_page_locks_release(uint32_t first, uint32_t last)
{
   set_held(first, last, 0);
}

void rsx_page_locks_settle(uint32_t first, uint32_t last)
{
   uint32_t i;
   uint32_t end = last >> PAGE_SHIFT;

   for (i = first >> PAGE_SHIFT; i <= end; i++)
   {
      while (retro_atomic_load_acquire_int(&page_locks[i]) & IN_HAND)
         pause_a_moment();
   }
}

int rsx_page_locks_pending(void)
{
   return retro_atomic_load_acquire_int(&notes_waiting);
}

int rsx_page_locks_take(uint32_t *page_address)
{
   uint32_t i;

   if (!retro_atomic_load_acquire_int(&notes_waiting))
      return 0;

   for (i = 0; i < RSX_PAGE_NOTES; i++)
   {
      int note;

      if (!retro_atomic_load_relaxed_int(&notes[i]))
         continue;

      note = retro_atomic_exchange_int(&notes[i], 0);

      if (note)
      {
         retro_atomic_fetch_sub_int(&notes_waiting, 1);
         *page_address = ((uint32_t)note - 1) << PAGE_SHIFT;
         return 1;
      }
   }

   return 0;
}

static int page_run_order(const void *a, const void *b)
{
   const uint32_t x = ((const struct rsx_page_run*)a)->run_first;
   const uint32_t y = ((const struct rsx_page_run*)b)->run_first;
   return (x > y) - (x < y);
}

uint32_t rsx_page_locks_take_runs(struct rsx_page_run *runs)
{
   uint32_t i, kept;
   uint32_t count  = 0;
   int      sorted = 1;
   int      left   = retro_atomic_load_acquire_int(&notes_waiting);

   for (i = 0; i < RSX_PAGE_NOTES && left > 0; i++)
   {
      uint32_t first;
      int note;

      if (!retro_atomic_load_relaxed_int(&notes[i]))
         continue;

      note  = retro_atomic_exchange_int(&notes[i], 0);
      first = ((uint32_t)note - 1) << PAGE_SHIFT;
      retro_atomic_fetch_sub_int(&notes_waiting, 1);
      left--;

      if (count && first == runs[count - 1].run_last + 1)
         runs[count - 1].run_last = first | PAGE_LAST;
      else
      {
         sorted = sorted && (!count || first > runs[count - 1].run_last);
         runs[count].run_first = first;
         runs[count].run_last  = first | PAGE_LAST;
         count++;
      }
   }

   if (sorted)
      return count;

   qsort(runs, count, sizeof(*runs), page_run_order);
   for (i = 1, kept = 0; i < count; i++)
   {
      if (runs[i].run_first <= runs[kept].run_last || runs[i].run_first == runs[kept].run_last + 1)
      {
         if (runs[i].run_last > runs[kept].run_last)
            runs[kept].run_last = runs[i].run_last;
      }
      else
         runs[++kept] = runs[i];
   }
   return kept + 1;
}

uint32_t rsx_page_runs_find(const struct rsx_page_run *runs, uint32_t count,
      uint32_t first, uint32_t last)
{
   uint32_t from = 0;
   uint32_t to   = count;

   while (from < to)
   {
      uint32_t middle = (from + to) / 2;

      if (runs[middle].run_last < first)
         from = middle + 1;
      else
         to = middle;
   }
   return from < count && runs[from].run_first <= last ? from : count;
}

void rsx_page_locks_get(uint32_t address, uint32_t *read_only,
      uint32_t *no_access)
{
   int word   = retro_atomic_load_acquire_int(&page_locks[address >> PAGE_SHIFT]);
   *read_only = RO_OF(word);
   *no_access = NA_OF(word);
}

int rsx_page_locks_held(uint32_t address)
{
   return (retro_atomic_load_acquire_int(&page_locks[address >> PAGE_SHIFT]) & HELD) != 0;
}
