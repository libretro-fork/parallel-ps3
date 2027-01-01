/* The ring calls go through to another thread (call_ring.h): every one is
 * carried out once, in order, with its arguments as they were, whatever its
 * size and wherever the ring ends. Run under ThreadSanitizer as well. C89. */

#include <stdio.h>
#include <string.h>

#include "../../Emu/RSX/Common/call_ring.h"
#include "test_common.h"

struct told
{
   uint32_t told_number;
   uint32_t told_bytes;
   unsigned char told_rest[1];
};

struct carried
{
   uint32_t carried_count;
   uint32_t carried_wrong;
   uint32_t carried_last; /* read by the maker after a drain */
};

static void play(void *userdata, uint32_t op, const void *args)
{
   struct carried *c    = (struct carried*)userdata;
   const struct told *t = (const struct told*)args;
   uint32_t i;
   if (op != 1 + t->told_number % 7 || t->told_number != c->carried_count)
      c->carried_wrong++;
   for (i = 0; i < t->told_bytes; i++)
      if (t->told_rest[i] != (unsigned char)(t->told_number * 31 + i))
         c->carried_wrong++;
   c->carried_last = t->told_number;
   c->carried_count++;
}

static void make(struct rsx_call_ring *ring, uint32_t number, uint32_t bytes, unsigned weight)
{
   struct told *t = (struct told*)rsx_call_ring_begin(ring, 1 + number % 7, 8 + bytes);
   uint32_t i;
   t->told_number = number;
   t->told_bytes  = bytes;
   for (i = 0; i < bytes; i++)
      t->told_rest[i] = (unsigned char)(number * 31 + i);
   rsx_call_ring_end(ring, weight);
}

int main(void)
{
   static const size_t sizes[] = { 1024, 4096, 1u << 16, 1u << 20 };
   static struct rsx_call_ring ring;
   struct carried c;
   uint32_t n, seed = 1, then = 0;
   size_t position = 0;
   unsigned s;

   TEST_CHECK(!rsx_call_ring_start(&ring, 1000, play, &c));
   TEST_CHECK(!ring.ring_memory && !ring.ring_thread);
   rsx_call_ring_stop(&ring);

   for (s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++)
   {
      memset(&c, 0, sizeof(c));
      TEST_CHECK(rsx_call_ring_start(&ring, sizes[s], play, &c));
      for (n = 0; n < 60000; n++)
      {
         seed = seed * 1103515245u + 12345u;
         make(&ring, n, (seed >> 16) % (seed & 0x40000000u ? 24 : 240), (seed >> 8) & 1 ? 16 : 1);
         if (n % 331 == 0)
         {
            /* all up to some way back */
            if (n)
            {
               rsx_call_ring_until(&ring, position);
               TEST_CHECK(retro_atomic_load_acquire_size(&ring.ring_done) >= position && then + 331 == n);
            }
            position = ring.ring_made;
            then     = n;
         }
         if (n % 977 == 0)
         {
            /* all of it, this one too */
            rsx_call_ring_drain(&ring);
            TEST_CHECK(c.carried_last == n && c.carried_count == n + 1);
         }
      }
      /* made and not told of, when it stops */
      make(&ring, n, 3, 0);
      rsx_call_ring_stop(&ring);
      TEST_CHECK(c.carried_count == 60001 && !c.carried_wrong);
      TEST_CHECK(!ring.ring_memory && !ring.ring_thread);
   }

   /* none made */
   TEST_CHECK(rsx_call_ring_start(&ring, 1024, play, &c));
   rsx_call_ring_drain(&ring);
   rsx_call_ring_wake(&ring);
   rsx_call_ring_stop(&ring);

   printf("test_call_ring: %s\n", test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
