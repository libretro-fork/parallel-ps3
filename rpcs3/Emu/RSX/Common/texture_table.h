/* Which slot a texture is in, found by the hash of its key, and which were
 * unused for how long: when there are many, those go first, a few at a time.
 * (All of them went at once: a game's next frame then made and filled every
 * texture it shows again.)
 *
 * The slots' contents are the caller's; one that is handed out stays where
 * it is until it is given up. No memory is allocated. One thread's. */

#ifndef RSX_TEXTURE_TABLE_H
#define RSX_TEXTURE_TABLE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RSX_TEXTURE_TABLE_SLOTS   2048
#define RSX_TEXTURE_TABLE_BUCKETS 4096
#define RSX_TEXTURE_TABLE_NONE    0xFFFFu

struct rsx_texture_table
{
   uint16_t table_buckets[RSX_TEXTURE_TABLE_BUCKETS];
   uint32_t table_hashes[RSX_TEXTURE_TABLE_SLOTS];
   uint32_t table_frames[RSX_TEXTURE_TABLE_SLOTS];  /* the frame each was last used in */
   uint16_t table_next[RSX_TEXTURE_TABLE_SLOTS];    /* in its bucket, or among the free ones */
   uint16_t table_older[RSX_TEXTURE_TABLE_SLOTS];   /* by when they were used */
   uint16_t table_newer[RSX_TEXTURE_TABLE_SLOTS];
   uint32_t table_oldest;
   uint32_t table_newest;
   uint32_t table_free;
   uint32_t table_used;    /* how many there are */
   uint32_t table_frame;
};

void rsx_texture_table_reset(struct rsx_texture_table *table);

/* The slots whose key has that hash, one after the other: the first, and
 * the one after slot. RSX_TEXTURE_TABLE_NONE: there is none (more) */
uint32_t rsx_texture_table_first(const struct rsx_texture_table *table, uint32_t hash);
uint32_t rsx_texture_table_next(const struct rsx_texture_table *table, uint32_t slot);

/* It is used now */
void rsx_texture_table_use(struct rsx_texture_table *table, uint32_t slot);

/* A slot for a key of that hash, used now; RSX_TEXTURE_TABLE_NONE when all
 * are taken */
uint32_t rsx_texture_table_add(struct rsx_texture_table *table, uint32_t hash);

/* The one unused longest, of those not used in this frame */
uint32_t rsx_texture_table_unused(const struct rsx_texture_table *table);
void rsx_texture_table_remove(struct rsx_texture_table *table, uint32_t slot);

#ifdef __cplusplus
}
#endif

#endif
