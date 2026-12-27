/* An EDAT's last block, kept with the file: see edat_kept.h. C89. */

#include <stdlib.h>

#include "edat_kept.h"

struct edat_kept *edat_kept_take(retro_atomic_ptr_t *keep, size_t room, size_t packed_room)
{
   struct edat_kept *kept = (struct edat_kept*)retro_atomic_exchange_ptr(keep, NULL);

   if (kept)
   {
      if (kept->kept_room == room && kept->kept_packed_room == packed_room)
         return kept;
      free(kept);
   }

   if (room > ((size_t)-1) / 4 || packed_room > ((size_t)-1) / 4)
      return NULL;
   kept = (struct edat_kept*)malloc(sizeof(*kept) + room + packed_room);
   if (!kept)
      return NULL;
   kept->kept_block       = (unsigned char*)(kept + 1);
   kept->kept_packed      = kept->kept_block + room;
   kept->kept_room        = room;
   kept->kept_packed_room = packed_room;
   kept->kept_length      = 0;
   kept->kept_number      = 0;
   return kept;
}

void edat_kept_give(retro_atomic_ptr_t *keep, struct edat_kept *kept)
{
   if (kept)
      free(retro_atomic_exchange_ptr(keep, kept));
}

void edat_kept_free(retro_atomic_ptr_t *keep)
{
   free(retro_atomic_exchange_ptr(keep, NULL));
}
