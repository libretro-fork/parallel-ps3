/* Threads that do what they are given (Emu/RSX/Common/call_workers.c): each
 * thing is done once, what it leaves is there when it says so, a full ring
 * is told, what goes first is begun before all that waits, and stopping ends
 * them in the middle of it. */

#include <stdio.h>
#include <string.h>

#include "../../Emu/RSX/Common/call_workers.h"
#include "test_common.h"

#define THINGS 20000

struct thing
{
   unsigned           left;    /* by the one who does it */
   unsigned           times;
   retro_atomic_int_t done;
};

static struct thing things[THINGS];
static struct rsx_call_workers workers;

/* In which order one worker does them, the first of which holds it until all
 * are given */
static retro_atomic_int_t order_all_given;
static struct thing *order[400];
static unsigned order_count;

static void call_order(void *arg)
{
   while (!retro_atomic_load_acquire_int(&order_all_given))
   {
      /* (a test may) */
   }
   order[order_count++] = (struct thing*)arg;
}

static void test_first(void)
{
   unsigned i;

   retro_atomic_int_init(&order_all_given, 0);
   TEST_CHECK(rsx_call_workers_start(&workers, 1, call_order));
   TEST_CHECK(rsx_call_workers_give(&workers, &things[0]));
   while (retro_atomic_load_acquire_int(&workers.workers_rings[1].ring_claimed) != 1)
   {
      /* (a test may) */
   }
   for (i = 1; i <= 100; i++)
      TEST_CHECK(rsx_call_workers_give(&workers, &things[i]));
   for (i = 101; i <= 100 + RSX_CALL_WORKERS_FIRST; i++)
      TEST_CHECK(rsx_call_workers_give_first(&workers, &things[i]));
   /* no room there: after the others, and none when there is none at all */
   for (; i <= RSX_CALL_WORKERS_THINGS + RSX_CALL_WORKERS_FIRST; i++)
      TEST_CHECK(rsx_call_workers_give_first(&workers, &things[i]));
   TEST_CHECK(!rsx_call_workers_give_first(&workers, &things[i]) && !rsx_call_workers_give(&workers, &things[i]));
   TEST_CHECK(rsx_call_workers_busy(&workers));
   retro_atomic_store_release_int(&order_all_given, 1);
   while (rsx_call_workers_busy(&workers))
   {
      /* (a test may) */
   }
   rsx_call_workers_stop(&workers);

   TEST_CHECK(order_count == RSX_CALL_WORKERS_THINGS + RSX_CALL_WORKERS_FIRST + 1);
   TEST_CHECK(order[0] == &things[0]);
   for (i = 0; i < RSX_CALL_WORKERS_FIRST; i++)
      TEST_CHECK(order[1 + i] == &things[101 + i]);
   for (i = 1; i <= 100; i++)
      TEST_CHECK(order[RSX_CALL_WORKERS_FIRST + i] == &things[i]);
   for (i = 101 + RSX_CALL_WORKERS_FIRST; i < order_count; i++)
      TEST_CHECK(order[i] == &things[i]);
}

static void call(void *arg)
{
   struct thing *t = (struct thing*)arg;
   unsigned i, n = (unsigned)(t - things);
   for (i = 0; i < 200; i++)
      n = n * 1103515245u + 12345u;
   t->left = n;
   t->times++;
   retro_atomic_store_release_int(&t->done, 1);
}

static unsigned wanted(unsigned n)
{
   unsigned i;
   for (i = 0; i < 200; i++)
      n = n * 1103515245u + 12345u;
   return n;
}

int main(void)
{
   unsigned i, at = 0, here = 0, seen = 0, undone = 0;

   memset(&workers, 0, sizeof(workers));
   TEST_CHECK(!rsx_call_workers_give(&workers, &things[0]) && !rsx_call_workers_busy(&workers));
   rsx_call_workers_stop(&workers);

   TEST_CHECK(rsx_call_workers_start(&workers, 3, call));
   for (i = 0; i < THINGS; i++)
      retro_atomic_int_init(&things[i].done, 0);
   for (i = 0; i < THINGS; i++)
   {
      if (!rsx_call_workers_give(&workers, &things[i]))
      {
         here++;
         call(&things[i]);
      }
      /* what is done by now is whole */
      while (at <= i && retro_atomic_load_acquire_int(&things[at].done))
      {
         TEST_CHECK(things[at].left == wanted(at) && things[at].times == 1);
         at++;
         seen++;
      }
   }
   while (rsx_call_workers_busy(&workers))
   {
      /* (a test may) */
   }
   for (i = 0; i < THINGS; i++)
      TEST_CHECK(retro_atomic_load_acquire_int(&things[i].done) && things[i].left == wanted(i) && things[i].times == 1);
   rsx_call_workers_stop(&workers);
   TEST_CHECK(!rsx_call_workers_busy(&workers));

   /* Stopped with things not begun: those are not done, and none is half */
   for (i = 0; i < 200; i++)
   {
      things[i].times = things[i].left = 0;
      retro_atomic_int_init(&things[i].done, 0);
   }
   TEST_CHECK(rsx_call_workers_start(&workers, 2, call));
   for (i = 0; i < 200; i++)
      TEST_CHECK(rsx_call_workers_give(&workers, &things[i]));
   rsx_call_workers_stop(&workers);
   for (i = 0; i < 200; i++)
   {
      const int done = retro_atomic_load_acquire_int(&things[i].done);
      TEST_CHECK(done ? things[i].left == wanted(i) && things[i].times == 1 : !things[i].times);
      undone += !done;
   }

   test_first();

   printf("test_call_workers: %u things done once each, %u of them by the giver as the ring was full, %u seen done meanwhile; stopped with %u of 200 not begun: %s\n",
         (unsigned)THINGS, here, seen, undone, test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
