/* Which bytes of a stretch are covered: see byte_cover.h. C89. */

#include "byte_cover.h"

#include <stdlib.h>
#include <string.h>

#define COVER_ALL (~(uint64_t)0)

int byte_cover_begin(struct byte_cover *cover, uint32_t length)
{
   const size_t words = (size_t)(length / 64u) + (length % 64u != 0);

   if (words > cover->cover_room)
   {
      /* its old bits are of no use: no copy */
      free(cover->cover_words);
      cover->cover_room   = 0;
      cover->cover_length = 0;
      if (!(cover->cover_words = (uint64_t*)calloc(words, sizeof(uint64_t))))
         return 0;
      cover->cover_room   = words;
   }
   else if (words)
      memset(cover->cover_words, 0, words * sizeof(uint64_t));
   cover->cover_length = length;
   return 1;
}

int byte_cover_row(struct byte_cover *cover, uint32_t offset, uint32_t length)
{
   uint64_t open = 0, mask;
   uint64_t *word, *end;
   uint32_t last;

   if (offset >= cover->cover_length || !length)
      return 0;
   if (length > cover->cover_length - offset)
      length = cover->cover_length - offset;
   last = offset + length - 1;
   word = cover->cover_words + offset / 64u;
   end  = cover->cover_words + last / 64u;
   mask = COVER_ALL << (offset % 64u);

   for (; word < end; word++, mask = COVER_ALL)
   {
      open |= ~*word & mask;
      *word |= mask;
   }
   mask &= COVER_ALL >> (63u - last % 64u);
   open |= ~*word & mask;
   *word |= mask;
   return open != 0;
}

void byte_cover_free(struct byte_cover *cover)
{
   free(cover->cover_words);
   memset(cover, 0, sizeof(*cover));
}
