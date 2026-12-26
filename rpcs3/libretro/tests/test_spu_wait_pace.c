/* spu_wait_pace.c: how long the sleeps of a waiting SPU thread are. C89. */

#include "test_common.h"
#include "../../Emu/Cell/spu_wait_pace.h"

int main(void)
{
   struct spu_plain_writes w;
   uint32_t slept = 0, last = 0, total = 0, n = 0, i;

   memset(&w, 0, sizeof(w));
   TEST_CHECK(!spu_plain_writes_sleep(&w, 0));
   TEST_CHECK(!spu_plain_writes_sleep(&w, 0x1000));
   spu_plain_writes_add(&w, 0, 4);
   TEST_CHECK(w.plain_next == 0);
   spu_plain_writes_add(&w, 0x1000, 4);
   spu_plain_writes_add(&w, 0x1000, 4);
   TEST_CHECK(w.plain_next == 1 && spu_plain_writes_sleep(&w, 0x1000));
   for (i = 1; i < SPU_PLAIN_WRITES; i++)
      spu_plain_writes_add(&w, 0x1000 + i * 128, 4);
   TEST_CHECK(spu_plain_writes_sleep(&w, 0x1000));
   spu_plain_writes_add(&w, 0x9000, 4);
   TEST_CHECK(!spu_plain_writes_sleep(&w, 0x1000));
   TEST_CHECK(spu_plain_writes_sleep(&w, 0x1080) && spu_plain_writes_sleep(&w, 0x9000));

   /* Forgotten after so many sleeps, and counted anew by a write */
   memset(&w, 0, sizeof(w));
   spu_plain_writes_add(&w, 0x80, 4);
   for (i = 0; i < SPU_PLAIN_SLEEPS - 1; i++)
      TEST_CHECK(spu_plain_writes_sleep(&w, 0x80));
   spu_plain_writes_add(&w, 0x80, 4);
   for (i = 0; i < SPU_PLAIN_SLEEPS; i++)
      TEST_CHECK(spu_plain_writes_sleep(&w, 0x80));
   TEST_CHECK(!spu_plain_writes_sleep(&w, 0x80));

   /* The word it was is still known then, where it was given */
   TEST_CHECK(spu_plain_writes_word(&w, 0x80) == 4);
   TEST_CHECK(spu_plain_writes_word(&w, 0x100) >= 128);
   TEST_CHECK(spu_plain_writes_word(&w, 0) >= 128);
   spu_plain_writes_add(&w, 0x80, 128);
   TEST_CHECK(spu_plain_writes_word(&w, 0x80) >= 128 && spu_plain_writes_sleep(&w, 0x80));

   /* Never shorter than the one before, never more than a quarter of what
    * was slept once past the least, never past the most */
   while (total < 16000)
   {
      const uint32_t us = spu_wait_pace_next(&slept, 100, 1000);

      TEST_CHECK(us >= last && us >= 100 && us <= 1000);
      TEST_CHECK(us == 100 || us <= total / 4);
      total += us;
      last   = us;
      n++;
      TEST_CHECK(slept == total);
   }
   TEST_CHECK(last == 1000 && n < 32);

   for (i = 0; i < 2000000; i++)
      TEST_CHECK(spu_wait_pace_next(&slept, 100, 1000) == 1000);

   slept = 0;
   TEST_CHECK(spu_wait_pace_next(&slept, 50, 1000) == 50);

   if (!test_failures)
      printf("test_spu_wait_pace: ok\n");
   return test_failures ? 1 : 0;
}
