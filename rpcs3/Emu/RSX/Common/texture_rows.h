/* The texels of a texture's level as rows, straight from the console's
 * memory to where the GPU reads them: out of the order the console keeps a
 * swizzled texture in, and out of its byte order, in one go.
 *
 * What is written to is memory the GPU reads (write-combined, uncached): it
 * is never read.
 *
 * C89. */

#ifndef RSX_TEXTURE_ROWS_H
#define RSX_TEXTURE_ROWS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct rsx_texture_rows
{
   const void *rows_from;
   void       *rows_to;
   size_t      rows_to_pitch;    /* bytes from one row to the next */
   size_t      rows_from_pitch;  /* the same there; a swizzled one has none */
   uint32_t    rows_width;       /* texels to write of each */
   uint32_t    rows_height;
   uint32_t    rows_depth;       /* one after another, rows_height rows each */
   uint32_t    rows_texel;       /* bytes: 1, 2 or 4 of a swizzled one */
   uint32_t    rows_word;        /* bytes that are turned over: 1 (none), 2 or 4 */
   int         rows_ssse3;       /* the processor has SSSE3 (only x86 looks) */
};

/* Rows that are rows there as well */
void rsx_texture_rows_linear(const struct rsx_texture_rows *rows);

/* A swizzled level of width by height by the rows' depth, all of them taken
 * up to powers of two, from the texel at left, top of each slice */
void rsx_texture_rows_swizzled(const struct rsx_texture_rows *rows,
      uint32_t width, uint32_t height, uint32_t left, uint32_t top);

#ifdef __cplusplus
}
#endif

#endif
