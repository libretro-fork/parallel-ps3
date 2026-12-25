/* Blocks kept to be used again (lf_block_slots.h) */

#include "lf_block_slots.h"

#include <stdlib.h>

void *lf_block_take(struct lf_block_slots *slots, size_t size)
{
   unsigned i;

   for (i = 0; i < LF_BLOCK_SLOTS; i++)
   {
      void *block = retro_atomic_load_acquire_ptr(&slots->blocks[i]);
      if (block && (block = retro_atomic_exchange_ptr(&slots->blocks[i], NULL)))
         return block;
   }

   return malloc(size);
}

void lf_block_give(struct lf_block_slots *slots, void *block)
{
   unsigned i;

   for (i = 0; i < LF_BLOCK_SLOTS; i++)
      if (     !retro_atomic_load_acquire_ptr(&slots->blocks[i])
            && retro_atomic_cas_ptr(&slots->blocks[i], NULL, block))
         return;

   free(block);
}

void lf_block_drop(struct lf_block_slots *slots)
{
   unsigned i;

   for (i = 0; i < LF_BLOCK_SLOTS; i++)
      free(retro_atomic_exchange_ptr(&slots->blocks[i], NULL));
}
