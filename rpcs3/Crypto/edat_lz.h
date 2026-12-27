/* The compression of an EDAT's blocks: a range coder over an adaptive model,
 * each byte as it is or as a run of what came before.
 *
 * After Hykem's (Copyright (C) 2014 Hykem <hykem@hotmail.com>, GNU GPL
 * version 2.0 or later). The input's end is looked at, and a block that is
 * stored as it is has its length. Nothing is allocated. C89. */

#ifndef EDAT_LZ_H
#define EDAT_LZ_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The block in in, in_size bytes, to out, which has room for out_size. How
 * many bytes it is; -1 when it is damaged, or larger than that */
int edat_lz_decode(unsigned char *out, size_t out_size,
      const unsigned char *in, size_t in_size);

#ifdef __cplusplus
}
#endif

#endif
