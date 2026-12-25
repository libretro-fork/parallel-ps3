/* Blocks kept to be used again (Utilities/lf_block_slots.c): the one given
 * last comes back, more than there is room for are freed, and no block is
 * ever two threads' at once. (Built a second time with ThreadSanitizer.) */

#include "../../../Utilities/lf_block_slots.h"
#include "test_common.h"

#include <pthread.h>

static struct lf_block_slots shared;

static void *turn(void *ud)
{
   const size_t me = (size_t)ud;
   size_t *held[3] = { NULL, NULL, NULL };
   size_t bad = 0;
   unsigned i;

   for (i = 0; i < 60000; i++)
   {
      size_t **at = &held[(i * 7 + me) % 3];
      if (*at)
      {
         bad += (*at)[0] != me || (*at)[15] != me;
         lf_block_give(&shared, *at);
         *at = NULL;
      }
      else
      {
         *at = (size_t*)lf_block_take(&shared, 16 * sizeof(size_t));
         (*at)[0]  = me;
         (*at)[15] = me;
      }
      if (me == 1 && !(i % 5000))
         lf_block_drop(&shared);
   }
   for (i = 0; i < 3; i++)
      if (held[i])
         lf_block_give(&shared, held[i]);
   return (void*)bad;
}

int main(void)
{
   struct lf_block_slots slots;
   void *blocks[LF_BLOCK_SLOTS + 4];
   pthread_t threads[4];
   size_t i;
   void *a;

   memset(&slots, 0, sizeof(slots));
   a = lf_block_take(&slots, 100);
   TEST_CHECK(a != NULL);
   lf_block_give(&slots, a);
   TEST_CHECK(lf_block_take(&slots, 100) == a);
   lf_block_give(&slots, a);
   for (i = 0; i < LF_BLOCK_SLOTS + 4; i++)
      blocks[i] = lf_block_take(&slots, 100);
   for (i = 0; i < LF_BLOCK_SLOTS + 4; i++)
      lf_block_give(&slots, blocks[i]);
   lf_block_drop(&slots);
   for (i = 0; i < LF_BLOCK_SLOTS; i++)
      TEST_CHECK(!retro_atomic_load_acquire_ptr(&slots.blocks[i]));

   for (i = 0; i < 4; i++)
      pthread_create(&threads[i], NULL, turn, (void*)(i + 1));
   for (i = 0; i < 4; i++)
   {
      void *bad;
      pthread_join(threads[i], &bad);
      TEST_CHECK(!bad);
   }
   lf_block_drop(&shared);

   printf("test_lf_block_slots: %s\n", test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
