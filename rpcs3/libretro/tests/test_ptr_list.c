/* util/ptr_list.c against a plain array of flags: the same pointers in it
 * after every add and removal, none twice, and no memory asked for once it
 * has held as many. Usage: test_ptr_list */

#include "../../util/ptr_list.h"
#include "test_common.h"

#include <stdlib.h>

#define THINGS 200

int main(void)
{
   static char things[THINGS];
   static int in[THINGS];
   ptr_list_t l;
   unsigned seed = 12345, step, n = 0, most = 0;
   uint32_t cap = 0;

   memset(&l, 0, sizeof(l));
   TEST_CHECK(!ptr_list_has(&l, things) && !ptr_list_remove(&l, things));

   for (step = 0; step < 200000; step++)
   {
      unsigned at, i;
      seed = seed * 1664525u + 1013904223u;
      at   = (seed >> 8) % THINGS;
      if ((seed >> 28) & 1)
      {
         TEST_CHECK(ptr_list_add(&l, things + at));
         n     += !in[at];
         in[at] = 1;
      }
      else
      {
         TEST_CHECK(ptr_list_remove(&l, things + at) == in[at]);
         n     -= in[at];
         in[at] = 0;
      }
      TEST_CHECK(l.count == n && ptr_list_has(&l, things + at) == in[at]);
      if (n > most)
         most = n;
      if (step == 100000)
         cap = l.cap;
      if (step > 100000 && n <= cap)
         TEST_CHECK(l.cap == cap);
      if (step % 1000 == 0)
      {
         int seen[THINGS];
         memset(seen, 0, sizeof(seen));
         for (i = 0; i < l.count; i++)
            seen[(char*)l.items[i] - things]++;
         TEST_CHECK(!memcmp(seen, in, sizeof(in)));
      }
   }

   ptr_list_free(&l);
   TEST_CHECK(!l.items && !l.count && !l.cap && !ptr_list_has(&l, things));
   printf("ptr list: %s, up to %u\n", test_failures ? "FAIL" : "ok", most);
   return test_failures ? 1 : 0;
}
