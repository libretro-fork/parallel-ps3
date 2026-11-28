#include "edge_inflate.h"

#include <string.h>

#include <retro_atomic.h>
#include <encodings/deflate.h>

/* The decoders: one is 70 KiB of window and tables, so they are made once
 * and kept. A thread takes a free one for the length of a segment; the
 * game's loaders are two or three threads, and one that finds all of these
 * taken makes its own for the segment. */
#define EDGE_INFLATE_STREAMS 8

static void *s_streams[EDGE_INFLATE_STREAMS];
static retro_atomic_int_t s_taken[EDGE_INFLATE_STREAMS];

int edge_inflate_segment(const uint8_t *in, size_t in_len,
      uint8_t *out, size_t out_len, int stored)
{
   void *stream = NULL;
   size_t read  = 0;
   size_t wrote = 0;
   int slot;
   int status;

   if (stored)
   {
      if (in_len != out_len)
         return 0;
      memmove(out, in, out_len);
      return 1;
   }

   for (slot = 0; slot < EDGE_INFLATE_STREAMS; slot++)
   {
      if (!retro_atomic_cas_int(&s_taken[slot], 0, 1))
         continue;

      if (s_streams[slot])
         rinflate_reset(s_streams[slot], -15);
      else
         s_streams[slot] = rinflate_new(-15);

      stream = s_streams[slot];

      if (!stream)
         retro_atomic_store_release_int(&s_taken[slot], 0);
      break;
   }

   if (!stream)
   {
      slot = EDGE_INFLATE_STREAMS;

      if (!(stream = rinflate_new(-15)))
         return 0;
   }

   /* The whole segment in one call, into the buffer it is for: a
    * back-reference is read from that buffer, and a stream that ends is
    * not copied into the decoder's window */
   rinflate_set_in(stream, in, in_len);
   rinflate_set_out(stream, out, out_len);
   status = rinflate_process(stream, &read, &wrote);

   if (slot < EDGE_INFLATE_STREAMS)
      retro_atomic_store_release_int(&s_taken[slot], 0);
   else
      rinflate_free(stream);

   return status == RDEFLATE_PROCESS_END && wrote == out_len;
}

void edge_inflate_free(void)
{
   int slot;

   for (slot = 0; slot < EDGE_INFLATE_STREAMS; slot++)
   {
      if (s_streams[slot])
         rinflate_free(s_streams[slot]);
      s_streams[slot] = NULL;
      retro_atomic_store_release_int(&s_taken[slot], 0);
   }
}
