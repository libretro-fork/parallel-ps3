/* Words written with a plain store: see spu_plain_word.h. C89. */

#include <string.h>

#include "spu_plain_word.h"

retro_atomic_64_t  spu_plain_words[SPU_PLAIN_WORDS];
retro_atomic_int_t spu_plain_words_put;

int spu_plain_word_add(uint32_t addr, uint32_t seen)
{
   const int64_t word = (int64_t)spu_plain_word_make(addr, seen);
   int i;

   if (!addr)
      return -1;

   for (i = 0; i < SPU_PLAIN_WORDS; i++)
      if (!retro_atomic_load_acquire_64(&spu_plain_words[i])
            && retro_atomic_cas_64(&spu_plain_words[i], 0, word))
      {
         retro_atomic_fetch_add_int(&spu_plain_words_put, 1);
         return i;
      }
   return -1;
}

bool spu_plain_word_take(int at, uint64_t word)
{
   if (!retro_atomic_cas_64(&spu_plain_words[at], (int64_t)word, 0))
      return false;
   retro_atomic_fetch_sub_int(&spu_plain_words_put, 1);
   return true;
}

uint32_t spu_plain_word_find(const void *seen, const void *now)
{
   const uint8_t *a = (const uint8_t*)seen;
   const uint8_t *b = (const uint8_t*)now;
   uint32_t at;

   for (at = 0; at < 128; at += 4)
      if (memcmp(a + at, b + at, 4))
         break;
   return at;
}
