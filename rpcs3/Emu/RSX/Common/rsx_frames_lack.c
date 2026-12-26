/* Frames that lack something: see rsx_frames_lack.h. C89. */

#include "rsx_frames_lack.h"

static void rsx_frames_lack_mark(struct rsx_frames_lack *lack, uint32_t since,
      const uint32_t *pictures, unsigned count)
{
   unsigned i;

   lack->lack_frame = true;

   for (i = 0; i < count; i++)
   {
      uint32_t at;

      if (!pictures[i])
         continue;
      for (at = 0; at < lack->lack_count; at++)
         if (lack->lack_address[at] == pictures[i])
            break;
      if (at == lack->lack_count)
      {
         if (at == RSX_FRAMES_LACK_PICTURES)
            continue;
         lack->lack_address[at] = pictures[i];
         lack->lack_since[at]   = 0;
         lack->lack_count++;
      }
      if (lack->lack_since[at] < since)
         lack->lack_since[at] = since;
   }
}

void rsx_frames_lack_left_out(struct rsx_frames_lack *lack,
      const uint32_t *pictures, unsigned count)
{
   lack->lack_last = lack->lack_now + 1;
   rsx_frames_lack_mark(lack, lack->lack_last, pictures, count);
}

uint32_t rsx_frames_lack_since(const struct rsx_frames_lack *lack,
      uint32_t picture)
{
   uint32_t at;

   if (!picture)
      return 0;
   for (at = 0; at < lack->lack_count; at++)
      if (lack->lack_address[at] == picture)
         return lack->lack_since[at] >= lack->lack_now ? lack->lack_since[at] : 0;
   return 0;
}

void rsx_frames_lack_pass(struct rsx_frames_lack *lack, uint32_t since,
      const uint32_t *pictures, unsigned count)
{
   if (since)
      rsx_frames_lack_mark(lack, since, pictures, count);
}

void rsx_frames_lack_ended(struct rsx_frames_lack *lack, unsigned buffer)
{
   uint32_t at, kept = 0;

   if (buffer < 32)
   {
      if (lack->lack_frame)
         lack->lack_buffers |= (uint32_t)1 << buffer;
      else
         lack->lack_buffers &= ~((uint32_t)1 << buffer);
   }
   lack->lack_frame = false;
   lack->lack_now++;

   /* The ones that do not matter any more */
   for (at = 0; at < lack->lack_count; at++)
      if (lack->lack_since[at] >= lack->lack_now)
      {
         lack->lack_address[kept] = lack->lack_address[at];
         lack->lack_since[kept]   = lack->lack_since[at];
         kept++;
      }
   lack->lack_count = kept;
}

bool rsx_frames_lack_shown(struct rsx_frames_lack *lack, unsigned buffer)
{
   if (buffer >= 32)
      return true;
   if (!((lack->lack_buffers >> buffer) & 1))
   {
      lack->lack_held = 0;
      return true;
   }
   if (lack->lack_held >= RSX_FRAMES_LACK_HELD)
      return true;
   lack->lack_held++;
   return false;
}
