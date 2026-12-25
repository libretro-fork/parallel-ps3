/* Which bytes of a stretch of memory something lies over: a bit for each,
 * marked a row at a time, and every row told whether it lies over any byte
 * that nothing before it did. For which of several pictures in the same
 * memory can still be seen.
 *
 * The bits are kept from one use to the next: nothing is allocated for a
 * stretch no longer than one before. One thread. C89. */

#ifndef BYTE_COVER_H
#define BYTE_COVER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct byte_cover
{
   uint64_t *cover_words;    /* zeroed, with the rest, before its first use */
   size_t    cover_room;     /* words there is memory for */
   uint32_t  cover_length;   /* bytes of the stretch */
};

/* A stretch of length bytes, none of them covered. 0 without memory. */
int byte_cover_begin(struct byte_cover *cover, uint32_t length);

/* Covers length bytes from offset on, as far as the stretch goes. 1 when any
 * of them was not. */
int byte_cover_row(struct byte_cover *cover, uint32_t offset, uint32_t length);

void byte_cover_free(struct byte_cover *cover);

#ifdef __cplusplus
}
#endif

#endif
