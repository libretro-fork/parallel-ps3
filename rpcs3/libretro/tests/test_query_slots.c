/* Which of the GPU's queries each of the game's is made of
 * (Emu/RSX/Common/query_slots.c): no slot is with two of them, each has its
 * own in order, all come back, and running out is told. */

#include <stdio.h>
#include <string.h>

#include "../../Emu/RSX/Common/query_slots.h"
#include "test_common.h"

static struct rsx_query_slots slots;
static uint16_t owned[RSX_QUERIES][64];
static uint32_t owned_count[RSX_QUERIES];
static unsigned seed = 1;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return seed >> 8; }

static void whole(uint32_t room)
{
   static uint8_t there[RSX_QUERY_SLOTS];
   uint32_t i, slot, count = 0;

   memset(there, 0, sizeof(there));
   for (i = 0; i < slots.slots_free_count; i++)
   {
      slot = slots.slots_free[(slots.slots_free_first + i) % room];
      TEST_CHECK(slot < room && !there[slot]);
      there[slot] = 1;
      count++;
   }

   for (i = 0; i < RSX_QUERIES; i++)
   {
      uint32_t k = 0;
      for (slot = slots.slots_first[i]; slot != RSX_QUERY_NONE; slot = slots.slots_next[slot], k++)
      {
         TEST_CHECK(k < owned_count[i] && owned[i][k] == slot && !there[slot]);
         there[slot] = 1;
         count++;
         TEST_CHECK(slots.slots_next[slot] != RSX_QUERY_NONE || slots.slots_last[i] == slot);
      }
      TEST_CHECK(k == owned_count[i]);
   }

   TEST_CHECK(count == room);
}

int main(void)
{
   uint32_t rooms[2] = { RSX_QUERY_SLOTS, 100 };
   int r, step;

   for (r = 0; r < 2; r++)
   {
      const uint32_t queries = r ? 10 : RSX_QUERIES;
      rsx_query_slots_reset(&slots, rooms[r]);
      memset(owned_count, 0, sizeof(owned_count));
      whole(rooms[r]);

      for (step = 0; step < 40000; step++)
      {
         const uint32_t query = rnd() % queries;
         uint32_t parts       = rnd() % 20, slot;

         rsx_query_slots_begin(&slots, query);
         owned_count[query] = 0;
         TEST_CHECK(!slots.slots_short[query]);

         while (parts--)
         {
            const uint32_t left = slots.slots_free_count;
            slot = rsx_query_slots_open(&slots);
            if (!left)
            {
               TEST_CHECK(slot == RSX_QUERY_NONE && slots.slots_short[query]);
               break;
            }
            TEST_CHECK(slot < rooms[r]);
            owned[query][owned_count[query]++] = (uint16_t)slot;
            /* it counts already */
            TEST_CHECK(rsx_query_slots_open(&slots) == RSX_QUERY_NONE);
            TEST_CHECK(rsx_query_slots_close(&slots) == slot);
            TEST_CHECK(rsx_query_slots_close(&slots) == RSX_QUERY_NONE);
         }

         slots.slots_now = RSX_QUERY_NONE;
         TEST_CHECK(rsx_query_slots_open(&slots) == RSX_QUERY_NONE);

         if (rnd() % 3 == 0)
         {
            const uint32_t gone = rnd() % queries;
            rsx_query_slots_drop(&slots, gone);
            owned_count[gone] = 0;
         }

         if (step % 997 == 0)
            whole(rooms[r]);
      }

      whole(rooms[r]);
   }

   rsx_query_slots_lost(&slots);
   rsx_query_slots_begin(&slots, 3);
   TEST_CHECK(!slots.slots_short[3]);
   rsx_query_slots_lost(&slots);
   TEST_CHECK(slots.slots_short[3]);

   if (!test_failures)
      printf("test_query_slots: ok\n");
   return test_failures ? 1 : 0;
}
