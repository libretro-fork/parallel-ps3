/* Where textures are and which were not used for long (texture_table.h) */

#include "texture_table.h"

#define TABLE_NONE RSX_TEXTURE_TABLE_NONE

void rsx_texture_table_reset(struct rsx_texture_table *table)
{
   uint32_t i;

   for (i = 0; i < RSX_TEXTURE_TABLE_BUCKETS; i++)
      table->table_buckets[i] = TABLE_NONE;
   for (i = 0; i < RSX_TEXTURE_TABLE_SLOTS; i++)
      table->table_next[i] = (uint16_t)(i + 1 < RSX_TEXTURE_TABLE_SLOTS ? i + 1 : TABLE_NONE);

   table->table_free   = 0;
   table->table_oldest = TABLE_NONE;
   table->table_newest = TABLE_NONE;
   table->table_used   = 0;
   table->table_frame  = 0;
}

uint32_t rsx_texture_table_first(const struct rsx_texture_table *table, uint32_t hash)
{
   uint32_t slot = table->table_buckets[hash % RSX_TEXTURE_TABLE_BUCKETS];
   while (slot != TABLE_NONE && table->table_hashes[slot] != hash)
      slot = table->table_next[slot];
   return slot;
}

uint32_t rsx_texture_table_next(const struct rsx_texture_table *table, uint32_t slot)
{
   const uint32_t hash = table->table_hashes[slot];
   do
      slot = table->table_next[slot];
   while (slot != TABLE_NONE && table->table_hashes[slot] != hash);
   return slot;
}

/* Out of the order of use */
static void table_unlink(struct rsx_texture_table *table, uint32_t slot)
{
   const uint16_t older = table->table_older[slot];
   const uint16_t newer = table->table_newer[slot];

   if (older == TABLE_NONE)
      table->table_oldest = newer;
   else
      table->table_newer[older] = newer;

   if (newer == TABLE_NONE)
      table->table_newest = older;
   else
      table->table_older[newer] = older;
}

static void table_link(struct rsx_texture_table *table, uint32_t slot)
{
   table->table_older[slot] = (uint16_t)table->table_newest;
   table->table_newer[slot] = TABLE_NONE;

   if (table->table_newest == TABLE_NONE)
      table->table_oldest = slot;
   else
      table->table_newer[table->table_newest] = (uint16_t)slot;

   table->table_newest       = slot;
   table->table_frames[slot] = table->table_frame;
}

void rsx_texture_table_use(struct rsx_texture_table *table, uint32_t slot)
{
   /* (their order within a frame is nothing to anybody) */
   if (table->table_frames[slot] == table->table_frame)
      return;

   table_unlink(table, slot);
   table_link(table, slot);
}

uint32_t rsx_texture_table_add(struct rsx_texture_table *table, uint32_t hash)
{
   const uint32_t slot   = table->table_free;
   const uint32_t bucket = hash % RSX_TEXTURE_TABLE_BUCKETS;

   if (slot == TABLE_NONE)
      return TABLE_NONE;

   table->table_free            = table->table_next[slot];
   table->table_hashes[slot]    = hash;
   table->table_next[slot]      = table->table_buckets[bucket];
   table->table_buckets[bucket] = (uint16_t)slot;
   table->table_used++;
   table_link(table, slot);
   return slot;
}

uint32_t rsx_texture_table_unused(const struct rsx_texture_table *table)
{
   const uint32_t slot = table->table_oldest;
   return slot != TABLE_NONE && table->table_frames[slot] != table->table_frame ? slot : TABLE_NONE;
}

void rsx_texture_table_remove(struct rsx_texture_table *table, uint32_t slot)
{
   uint16_t *at = &table->table_buckets[table->table_hashes[slot] % RSX_TEXTURE_TABLE_BUCKETS];

   while (*at != slot)
      at = &table->table_next[*at];
   *at = table->table_next[slot];

   table_unlink(table, slot);
   table->table_next[slot] = (uint16_t)table->table_free;
   table->table_free       = slot;
   table->table_used--;
}
