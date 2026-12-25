/* Where textures are and which were not used for long
 * (Emu/RSX/Common/texture_table.c), against a plain list of them: each found
 * by its hash and no other, keys of one hash apart, the one unused longest
 * first, none of the frame's own; and that a game that goes through more
 * textures than there is room for makes only those that are new to it. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../Emu/RSX/Common/texture_table.h"
#include "test_common.h"

#define SLOTS RSX_TEXTURE_TABLE_SLOTS

static struct rsx_texture_table table;
static uint32_t keys[SLOTS];      /* 0: none */
static uint32_t used_in[SLOTS];
static unsigned seed = 1;
static unsigned rnd(void) { seed = seed * 1103515245u + 12345u; return seed >> 8; }

/* few enough that many keys share one, and buckets are shared as well */
static uint32_t hash_of(uint32_t key) { return key % 3000 * 4099; }

static uint32_t find(uint32_t key)
{
   uint32_t slot = rsx_texture_table_first(&table, hash_of(key));
   while (slot != RSX_TEXTURE_TABLE_NONE && keys[slot] != key)
   {
      TEST_CHECK(hash_of(keys[slot]) == hash_of(key));
      slot = rsx_texture_table_next(&table, slot);
   }
   return slot;
}

static void unused(void)
{
   const uint32_t slot = rsx_texture_table_unused(&table);
   uint32_t i, longest = table.table_frame, count = 0;

   for (i = 0; i < SLOTS; i++)
      if (keys[i])
      {
         count++;
         if (used_in[i] < longest)
            longest = used_in[i];
      }

   TEST_CHECK(count == table.table_used);
   if (longest == table.table_frame)
      TEST_CHECK(slot == RSX_TEXTURE_TABLE_NONE);
   else
      TEST_CHECK(slot < SLOTS && keys[slot] && used_in[slot] == longest);
}

int main(void)
{
   uint32_t frame, i, made = 0, seen = 0;

   rsx_texture_table_reset(&table);
   for (frame = 0; frame < 3000; frame++, table.table_frame++)
   {
      const uint32_t draws = rnd() % 60;
      for (i = 0; i < draws; i++)
      {
         const uint32_t key = 1 + rnd() % 9000;
         uint32_t slot = find(key);
         for (; slot == RSX_TEXTURE_TABLE_NONE; )
         {
            slot = rsx_texture_table_add(&table, hash_of(key));
            if (slot == RSX_TEXTURE_TABLE_NONE)
            {
               const uint32_t gone = rsx_texture_table_unused(&table);
               TEST_CHECK(table.table_used == SLOTS && gone != RSX_TEXTURE_TABLE_NONE);
               rsx_texture_table_remove(&table, gone);
               keys[gone] = 0;
               continue;
            }
            TEST_CHECK(slot < SLOTS && !keys[slot]);
            keys[slot] = key;
         }
         rsx_texture_table_use(&table, slot);
         used_in[slot] = table.table_frame;
         TEST_CHECK(find(key) == slot);
      }

      if (rnd() % 4 == 0)
      {
         i = rnd() % SLOTS;
         if (keys[i])
         {
            rsx_texture_table_remove(&table, i);
            keys[i] = 0;
         }
      }

      if (frame % 7 == 0)
         unused();
   }

   for (i = 1; i <= 9000; i++)
      if (find(i) != RSX_TEXTURE_TABLE_NONE)
         seen++;
   TEST_CHECK(seen == table.table_used);

   /* 600 in view, three new ones a frame and three that are seen no more */
   rsx_texture_table_reset(&table);
   memset(keys, 0, sizeof(keys));
   for (frame = 0; frame < 5000; frame++, table.table_frame++)
   {
      uint32_t slot, left;
      for (left = 8; left && table.table_used > SLOTS / 4 * 3; left--)
      {
         slot = rsx_texture_table_unused(&table);
         TEST_CHECK(slot != RSX_TEXTURE_TABLE_NONE);
         rsx_texture_table_remove(&table, slot);
         keys[slot] = 0;
      }
      for (i = 0; i < 600; i++)
      {
         const uint32_t key = 1 + frame * 3 + i;
         slot = find(key);
         if (slot == RSX_TEXTURE_TABLE_NONE)
         {
            slot       = rsx_texture_table_add(&table, hash_of(key));
            keys[slot] = key;
            made++;
         }
         rsx_texture_table_use(&table, slot);
      }
   }
   TEST_CHECK(made == 600 + 4999 * 3);

   printf("test_texture_table: %s\n", test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
