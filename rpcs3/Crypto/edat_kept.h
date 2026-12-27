/* The block of an EDAT that was decrypted last, kept with the file: small
 * reads follow each other through the same block, which is then decrypted
 * once and not for each of them.
 *
 * One thread at a time has it: it is taken out of the file's word with an
 * exchange and put back with another. Whoever finds it gone makes one of its
 * own, and the one put back last stays. No lock, nobody waits. C89. */

#ifndef EDAT_KEPT_H
#define EDAT_KEPT_H

#include <stddef.h>

#include <retro_atomic.h>

#ifdef __cplusplus
extern "C" {
#endif

struct edat_kept
{
   unsigned char *kept_block;    /* kept_room bytes */
   unsigned char *kept_packed;   /* kept_packed_room, for a block before it is unpacked */
   size_t         kept_room;
   size_t         kept_packed_room;
   size_t         kept_length;   /* of the block; 0: there is none */
   unsigned int   kept_number;   /* which one */
};

/* With this much room: the kept one when it fits, a new one with no block
 * otherwise. NULL without memory */
struct edat_kept *edat_kept_take(retro_atomic_ptr_t *keep, size_t room, size_t packed_room);

void edat_kept_give(retro_atomic_ptr_t *keep, struct edat_kept *kept);

/* Not while the file is read */
void edat_kept_free(retro_atomic_ptr_t *keep);

#ifdef __cplusplus
}
#endif

#endif
