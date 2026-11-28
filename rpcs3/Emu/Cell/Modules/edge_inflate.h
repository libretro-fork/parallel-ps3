#pragma once

/* One segment of Sony's EDGE zlib, decoded on the calling thread.
 *
 * A game that uses EDGE zlib hands each segment of a compressed file (64 KiB
 * of it at most, a raw deflate stream or a stored copy) to a SPURS task on
 * the SPUs and waits for an event flag. A game's entry in the patch file can
 * have this done here in place of the task (RPCS3_HLE_LIBRARY:
 * EdgeZlibInflateElement, Modules/HLE_PATCHES.cpp): straight from the game's
 * buffer into the game's buffer, with no buffer in between. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* @in_len octets at @in to @out_len octets at @out: copied if @stored, else
 * inflated as a raw deflate stream. 1 if @out was filled, 0 if the stream is
 * bad or of another size (what could be decoded of it is at @out then, as
 * the task leaves it). Any thread. */
int edge_inflate_segment(const uint8_t *in, size_t in_len,
      uint8_t *out, size_t out_len, int stored);

/* The decoders this keeps are let go (the game is closed). No segment may
 * be in flight. */
void edge_inflate_free(void);

#ifdef __cplusplus
}
#endif
