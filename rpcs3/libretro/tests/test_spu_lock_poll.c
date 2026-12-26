/* SPU programs that wait by taking a lock (Emu/Cell/spu_lock_poll.c), with
 * the rounds of SPURS's job queues as Dark Souls has them:
 *
 * - 64 rounds that are the same are a wait, and it is said when the lock is
 *   given back, never when it is taken;
 * - it starts over when anything is different: another thread's write, a
 *   round that takes long, another command, another line, other code;
 * - a count taken by going to zero is never one: it would be slept on while
 *   it is held; nor is a lock given back without a look at anything. */

#include "../../Emu/Cell/spu_lock_poll.h"
#include "test_common.h"

#define LINE 0x374ff100u

static struct spu_lock_poll s_poll;
static uint8_t s_line[128];
static uint64_t s_now = 1000000;
static unsigned s_wrong; /* told to sleep with the lock held */

/* A round of it; true when told to sleep */
static bool queue_round(unsigned looks, uint32_t give_pc)
{
   uint8_t was[128];
   bool sleeps;

   spu_lock_poll_read(&s_poll, LINE);
   memcpy(was, s_line, 128);
   s_line[22] = 1;
   if (spu_lock_poll_write(&s_poll, LINE, 0x123dc, was, s_line, s_now))
      s_wrong++;
   for (; looks; looks--)
      spu_lock_poll_read(&s_poll, LINE);
   spu_lock_poll_read(&s_poll, LINE);
   memcpy(was, s_line, 128);
   s_line[22] = 0;
   s_now += 800;
   sleeps = spu_lock_poll_write(&s_poll, LINE, give_pc, was, s_line, s_now);
   return sleeps;
}

/* Rounds until told to sleep */
static unsigned rounds(unsigned looks, uint32_t give_pc)
{
   unsigned n;

   for (n = 1; n < 1000; n++)
      if (queue_round(looks, give_pc))
         return n;
   return 0;
}

int main(void)
{
   uint8_t was[128];
   unsigned i;

   test_gen(s_line, sizeof(s_line), 7);
   s_line[21] = 0x2b;
   s_line[22] = 0;

   TEST_CHECK(rounds(1, 0x12498) == SPU_LOCK_POLL_ROUNDS + 1);
   TEST_CHECK(queue_round(1, 0x12498));

   /* A sleep is not a part of a round; time that is, is */
   s_now += 400000;
   spu_lock_poll_slept(&s_poll, s_now);
   TEST_CHECK(queue_round(1, 0x12498));
   s_now += 400000;
   TEST_CHECK(!queue_round(1, 0x12498));
   TEST_CHECK(rounds(1, 0x12498) == SPU_LOCK_POLL_ROUNDS);

   /* A job is put in by another */
   s_line[3]++;
   TEST_CHECK(!queue_round(1, 0x12498));
   TEST_CHECK(rounds(1, 0x12498) == SPU_LOCK_POLL_ROUNDS);

   /* Another command, another line */
   spu_lock_poll_other(&s_poll);
   TEST_CHECK(rounds(1, 0x12498) >= SPU_LOCK_POLL_ROUNDS);
   spu_lock_poll_read(&s_poll, LINE + 128);
   TEST_CHECK(rounds(1, 0x12498) >= SPU_LOCK_POLL_ROUNDS);

   /* Given back by other code */
   TEST_CHECK(!queue_round(1, 0x12600));
   TEST_CHECK(rounds(1, 0x12498) >= SPU_LOCK_POLL_ROUNDS);

   /* Nothing looked at while it is held */
   TEST_CHECK(!rounds(0, 0x12498));

   /* A count of one, taken (it is zero then), looked at, given back; the
    * wait could begin with either */
   for (i = 0; i < 1000; i++)
   {
      spu_lock_poll_read(&s_poll, LINE);
      memcpy(was, s_line, 128);
      s_line[22] = 1;
      s_now += 400;
      TEST_CHECK(!spu_lock_poll_write(&s_poll, LINE, 0x200, was, s_line, s_now));
      spu_lock_poll_read(&s_poll, LINE);
      memcpy(was, s_line, 128);
      s_line[22] = 0;
      s_now += 400;
      TEST_CHECK(!spu_lock_poll_write(&s_poll, LINE, 0x100, was, s_line, s_now));
      spu_lock_poll_read(&s_poll, LINE); /* the look */
   }

   /* Counters that go up, and writes all over the line */
   for (i = 0; i < 1000; i++)
   {
      spu_lock_poll_read(&s_poll, LINE);
      memcpy(was, s_line, 128);
      s_line[(i * 5) & 127]++;
      if (i & 1)
         s_line[(i * 11) & 127]++;
      TEST_CHECK(!spu_lock_poll_write(&s_poll, LINE, 0x100, was, s_line, s_now++));
   }

   TEST_CHECK(!s_wrong);
   if (test_failures)
      return 1;
   printf("PASS: test_spu_lock_poll\n");
   return 0;
}
