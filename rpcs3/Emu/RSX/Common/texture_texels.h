/* Levels of textures whose texels no GPU, or not every one, takes as the
 * console has them, made into ones it does: straight from the console's
 * memory to where the GPU reads them. What only has to be put in rows or
 * turned over is texture_rows.h's.
 *
 * What is written to is memory the GPU reads (write-combined, uncached): it
 * is never read. No memory is allocated.
 *
 * C89. */

#ifndef RSX_TEXTURE_TEXELS_H
#define RSX_TEXTURE_TEXELS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct rsx_texture_texels
{
   const void *texels_from;
   void       *texels_to;
   size_t      texels_to_pitch;    /* bytes from one row (of texels, or of blocks that stay blocks) to the next */
   size_t      texels_from_pitch;  /* the same there; what is swizzled has none */
   uint32_t    texels_width;       /* texels, or blocks, of a row */
   uint32_t    texels_height;      /* rows of them */
   uint32_t    texels_depth;       /* one slice after another */
   uint32_t    texels_border;      /* texels around a slice that are not wanted */
};

/* Texels of 16 bits, in the console's byte order, and what is made of them */
enum rsx_texels_kind
{
   RSX_TEXELS_R6G5B5_R5G6B5 = 0,   /* 16 bits, the lowest of red is lost */
   /* these to 32 bits, blue first in memory */
   RSX_TEXELS_R5G6B5,
   RSX_TEXELS_R6G5B5,
   RSX_TEXELS_A4R4G4B4,
   RSX_TEXELS_A1R5G5B5,
   RSX_TEXELS_D1R5G5B5,
   RSX_TEXELS_R5G5B5A1
};

/* swizzled: in the console's order, the sides (with the border) taken up to
 * powers of two */
void rsx_texels_convert(const struct rsx_texture_texels *texels, enum rsx_texels_kind kind, int swizzled);

/* Two texels to 32 bits, which have their green and blue together: as four
 * bytes red, blue, red, green, or (blue_first) blue, red, green, red. The
 * width is of those pairs. To 32 bits each, blue first. */
void rsx_texels_pairs(const struct rsx_texture_texels *texels, int blue_first);

/* The blocks of a compressed volume (bytes: 8 or 16 each), which the console
 * and NVIDIA's OpenGL have four slices at a time, a block of each in turn:
 * a slice after another, and the other way */
void rsx_texels_volume_apart(const struct rsx_texture_texels *texels, uint32_t bytes);
void rsx_texels_volume_together(const struct rsx_texture_texels *texels, uint32_t bytes);

/* Compressed blocks (kind: 1, 2 or 3 of BC1 to BC3), for a GPU that has none
 * of them, to 32 bits a texel, blue first. The width and height are of
 * blocks, the pitch written with is a row of texels'. */
void rsx_texels_blocks(const struct rsx_texture_texels *texels, uint32_t kind);

/* Depth that is a float of 24 bits above 8 of stencil, words in the host's
 * order, as OpenGL has it: a float and a word with the stencil lowest */
void rsx_texels_depth24f(uint32_t *to, const uint32_t *from, size_t count);

/* That is a float of 16 bits, four of them exponent: as one of 32 */
void rsx_texels_depth16f(uint32_t *to, const uint16_t *from, size_t count);

#ifdef __cplusplus
}
#endif

#endif
