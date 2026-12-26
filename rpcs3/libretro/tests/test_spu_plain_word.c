/* Words written with a plain store that an SPU thread sleeps on
 * (Emu/Cell/spu_plain_word.c):
 *
 * - a word put there is found, with what was seen, and taken out once;
 * - with no room it is said so, and nothing is lost of what is there;
 * - with threads that put words and threads that take them, each is taken by
 *   exactly one of them and none is left. */

#include <pthread.h>

#include "../../Emu/Cell/spu_plain_word.h"
#include "test_common.h"

#define ROUNDS 200000

static retro_atomic_int_t s_taken, s_done;

static void *sleeper(void *arg)
{
   const uint32_t addr = 0x10000u + 0x80u * (uint32_t)(size_t)arg;
   uint32_t n;
   int own = 0, put = 0;

   for (n = 0; n < ROUNDS; n++)
   {
      const int at = spu_plain_word_add(addr, n);

      if (at < 0)
         continue;
      put++;
      if (spu_plain_word_take(at, spu_plain_word_make(addr, n)))
         own++;
   }

   /* The others were taken by a waker */
   retro_atomic_fetch_add_int(&s_taken, put - own);
   retro_atomic_fetch_add_int(&s_done, 1);
   return NULL;
}

static void *waker(void *arg)
{
   int took = 0;

   (void)arg;
   while (retro_atomic_load_acquire_int(&s_done) < 6)
   {
      int i;

      if (!spu_plain_word_any())
         continue;
      for (i = 0; i < SPU_PLAIN_WORDS; i++)
      {
         const uint64_t word = (uint64_t)retro_atomic_load_acquire_64(&spu_plain_words[i]);

         if (word && spu_plain_word_take(i, word))
            took++;
      }
   }
   retro_atomic_fetch_sub_int(&s_taken, took);
   return NULL;
}

int main(void)
{
   pthread_t t[8];
   uint8_t a[128], b[128];
   unsigned i;
   int at[SPU_PLAIN_WORDS];

   TEST_CHECK(!spu_plain_word_any());
   TEST_CHECK(spu_plain_word_add(0, 5) < 0);
   for (i = 0; i < SPU_PLAIN_WORDS; i++)
   {
      at[i] = spu_plain_word_add(0x1b56380u, i);
      TEST_CHECK(at[i] == (int)i && spu_plain_word_any());
   }
   TEST_CHECK(spu_plain_word_add(0x2000, 1) < 0);
   TEST_CHECK(!spu_plain_word_take(at[3], spu_plain_word_make(0x1b56380u, 4)));
   TEST_CHECK(spu_plain_word_take(at[3], spu_plain_word_make(0x1b56380u, 3)));
   TEST_CHECK(!spu_plain_word_take(at[3], spu_plain_word_make(0x1b56380u, 3)));
   TEST_CHECK(spu_plain_word_add(0xd0000004u, 0xffffffffu) == at[3]);
   TEST_CHECK((uint64_t)retro_atomic_load_acquire_64(&spu_plain_words[at[3]]) >> 32 == 0xd0000004u);
   TEST_CHECK(spu_plain_word_take(at[3], spu_plain_word_make(0xd0000004u, 0xffffffffu)));
   for (i = 0; i < SPU_PLAIN_WORDS; i++)
      if (i != 3)
         TEST_CHECK(spu_plain_word_take(at[i], spu_plain_word_make(0x1b56380u, i)));
   TEST_CHECK(!spu_plain_word_any());

   test_gen(a, 128, 3);
   memcpy(b, a, 128);
   TEST_CHECK(spu_plain_word_find(a, b) == 128);
   for (i = 128; i-- > 0;)
   {
      b[i] ^= 1;
      TEST_CHECK(spu_plain_word_find(a, b) == (i & ~3u));
   }

   for (i = 0; i < 6; i++)
      pthread_create(&t[i], NULL, sleeper, (void*)(size_t)i);
   for (; i < 8; i++)
      pthread_create(&t[i], NULL, waker, NULL);
   for (i = 0; i < 8; i++)
      pthread_join(t[i], NULL);
   TEST_CHECK(!retro_atomic_load_acquire_int(&s_taken));
   TEST_CHECK(!spu_plain_word_any());

   if (test_failures)
      return 1;
   printf("PASS: test_spu_plain_word\n");
   return 0;
}
