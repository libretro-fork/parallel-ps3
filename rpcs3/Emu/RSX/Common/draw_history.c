/* What a draw was made with the frame before: see draw_history.h. C89. */

#include <stdlib.h>
#include <string.h>

#include "draw_history.h"

#define RSX_DRAW_HISTORY_ENTRIES 4096u
#define RSX_DRAW_HISTORY_BLOCKS  0x100000u

static uint32_t rsx_draw_history_slot(uint64_t signature, uint32_t ordinal, uint32_t room)
{
   uint64_t h = signature + (uint64_t)ordinal * 0x9E3779B97F4A7C15ull;
   h ^= h >> 29;
   h *= 0xBF58476D1CE4E5B9ull;
   h ^= h >> 32;
   return (uint32_t)h & (room - 1);
}

/* The place of a signature and ordinal: the entry that has them, or the
 * empty one where they would go */
static struct rsx_draw_history_entry *rsx_draw_history_find(const struct rsx_draw_history_frame *frame,
      uint64_t signature, uint32_t ordinal)
{
   uint32_t slot = rsx_draw_history_slot(signature, ordinal, frame->frame_entries_room);
   for (;;)
   {
      struct rsx_draw_history_entry *entry = &frame->frame_entries[slot];
      if (!entry->entry_block || (entry->entry_signature == signature && entry->entry_ordinal == ordinal))
         return entry;
      slot = (slot + 1) & (frame->frame_entries_room - 1);
   }
}

static bool rsx_draw_history_frame_make(struct rsx_draw_history_frame *frame)
{
   memset(frame, 0, sizeof(*frame));
   frame->frame_entries = (struct rsx_draw_history_entry*)calloc(RSX_DRAW_HISTORY_ENTRIES, sizeof(*frame->frame_entries));
   frame->frame_blocks  = (uint8_t*)malloc(RSX_DRAW_HISTORY_BLOCKS);
   if (!frame->frame_entries || !frame->frame_blocks)
      return false;
   frame->frame_entries_room = RSX_DRAW_HISTORY_ENTRIES;
   frame->frame_room         = RSX_DRAW_HISTORY_BLOCKS;
   return true;
}

/* Twice the places, when half are taken */
static bool rsx_draw_history_frame_grow(struct rsx_draw_history_frame *frame)
{
   uint32_t room = frame->frame_entries_room * 2, i;
   struct rsx_draw_history_entry *entries = (struct rsx_draw_history_entry*)calloc(room, sizeof(*entries));
   struct rsx_draw_history_entry *old = frame->frame_entries;
   uint32_t old_room = frame->frame_entries_room;

   if (!entries)
      return false;
   frame->frame_entries      = entries;
   frame->frame_entries_room = room;
   for (i = 0; i < old_room; i++)
      if (old[i].entry_block)
         *rsx_draw_history_find(frame, old[i].entry_signature, old[i].entry_ordinal) = old[i];
   free(old);
   return true;
}

bool rsx_draw_history_make(struct rsx_draw_history *history)
{
   memset(history, 0, sizeof(*history));
   if (     !rsx_draw_history_frame_make(&history->history_frames[0])
         || !rsx_draw_history_frame_make(&history->history_frames[1]))
   {
      rsx_draw_history_free(history);
      return false;
   }
   return true;
}

void rsx_draw_history_free(struct rsx_draw_history *history)
{
   unsigned i;
   for (i = 0; i < 2; i++)
   {
      free(history->history_frames[i].frame_entries);
      free(history->history_frames[i].frame_blocks);
   }
   memset(history, 0, sizeof(*history));
}

static void rsx_draw_history_frame_empty(struct rsx_draw_history_frame *frame)
{
   if (frame->frame_entries_used)
      memset(frame->frame_entries, 0, (size_t)frame->frame_entries_room * sizeof(*frame->frame_entries));
   frame->frame_entries_used = 0;
   frame->frame_used         = 0;
}

void rsx_draw_history_next(struct rsx_draw_history *history)
{
   history->history_now ^= 1u;
   rsx_draw_history_frame_empty(&history->history_frames[history->history_now]);
   history->history_last_tag   = 0;
   history->history_last_block = 0;
   history->history_draws      = 0;
   history->history_matched    = 0;
}

void rsx_draw_history_reset(struct rsx_draw_history *history)
{
   if (!history->history_frames[0].frame_entries)
      return;
   rsx_draw_history_frame_empty(&history->history_frames[0]);
   rsx_draw_history_frame_empty(&history->history_frames[1]);
   history->history_last_tag   = 0;
   history->history_last_block = 0;
}

const void *rsx_draw_history_draw(struct rsx_draw_history *history, uint64_t signature,
      const void *block, uint32_t size, uint64_t tag, uint32_t *before_size)
{
   struct rsx_draw_history_frame *now          = &history->history_frames[history->history_now];
   const struct rsx_draw_history_frame *before = &history->history_frames[history->history_now ^ 1u];
   struct rsx_draw_history_entry *entry;
   const struct rsx_draw_history_entry *was;
   uint32_t ordinal = 0;

   if (!now->frame_entries)
      return NULL;

   /* which of the draws of its signature it is: the first place of the
    * signature's that is empty. The draws of one signature are few. */
   for (;;)
   {
      entry = rsx_draw_history_find(now, signature, ordinal);
      if (!entry->entry_block)
         break;
      ordinal++;
   }

   history->history_draws++;

   if (size && block)
   {
      uint32_t at = 0;
      if (tag && tag == history->history_last_tag && size == history->history_last_size && history->history_last_block)
         at = history->history_last_block;   /* the block the draw before kept */
      else
      {
         size_t need = ((size_t)size + 15u) & ~(size_t)15u;
         if (now->frame_room - now->frame_used < need)
         {
            /* a larger frame than any before: its memory grows, and stays */
            size_t room    = now->frame_room * 2 > now->frame_used + need ? now->frame_room * 2 : now->frame_used + need;
            uint8_t *grown = (uint8_t*)realloc(now->frame_blocks, room);
            if (grown)
            {
               now->frame_blocks = grown;
               now->frame_room   = room;
            }
         }
         if (now->frame_room - now->frame_used >= need && now->frame_used + need < 0xFFFFFFFFu)
         {
            memcpy(now->frame_blocks + now->frame_used, block, size);
            at = (uint32_t)now->frame_used + 1;
            now->frame_used += need;
            history->history_last_tag   = tag;
            history->history_last_block = at;
            history->history_last_size  = size;
         }
      }

      if (at && (now->frame_entries_used * 2 < now->frame_entries_room || rsx_draw_history_frame_grow(now)))
      {
         entry = rsx_draw_history_find(now, signature, ordinal);
         entry->entry_signature = signature;
         entry->entry_ordinal   = ordinal;
         entry->entry_block     = at;
         entry->entry_size      = size;
         now->frame_entries_used++;
      }
   }

   was = rsx_draw_history_find(before, signature, ordinal);
   if (!was->entry_block)
      return NULL;
   history->history_matched++;
   if (before_size)
      *before_size = was->entry_size;
   return before->frame_blocks + (was->entry_block - 1);
}
