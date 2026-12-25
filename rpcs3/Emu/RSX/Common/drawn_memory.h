/* What was drawn, back into the console's memory.
 *
 * A game can read with its processor what it had the RSX draw: how bright
 * the picture is, a small copy of it that it adds a glow to. The picture is
 * the GPU's; here is what puts one that was copied back from there where the
 * game looks for it, in the console's own format, and what keeps in mind
 * which pictures a game does read, so that those can be copied before they
 * are asked for.
 *
 * Neither knows of a graphics API. C89. */

#ifndef RSX_DRAWN_MEMORY_H
#define RSX_DRAWN_MEMORY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* How a texel goes from the GPU's picture to the console's memory */
enum rsx_drawn_texel
{
   RSX_DRAWN_BYTES1 = 0,   /* one byte, as it is */
   RSX_DRAWN_HALF1,        /* 16 bits, the bytes the other way round */
   RSX_DRAWN_WORD1,        /* 32 bits, so too */
   RSX_DRAWN_HALF4,        /* four of 16 */
   RSX_DRAWN_WORD4,        /* four of 32 */
   RSX_DRAWN_R5G6B5,       /* from blue, green, red, alpha of 8 bits each */
   RSX_DRAWN_X1R5G5B5,
   /* Depth. From 32 bits: 24 of depth, the lowest, and the stencil in the
    * highest 8 or in rows of its own */
   RSX_DRAWN_Z24S8,        /* depth above stencil */
   RSX_DRAWN_Z24FS8,       /* the depth a float of 24 bits */
   RSX_DRAWN_Z16,
   RSX_DRAWN_Z16F          /* a float of 16 bits, four of them the exponent and no sign */
};

struct rsx_drawn_picture
{
   const void *picture_texels;       /* the GPU's */
   size_t      picture_row_pitch;
   uint32_t    picture_scaled_width; /* how large it is */
   uint32_t    picture_scaled_height;
   uint32_t    picture_width;        /* and for the game: one of those for each of these, */
   uint32_t    picture_height;
   uint32_t    picture_across;       /* which is this many of the memory's texels, */
   uint32_t    picture_down;         /* across and down (1 or 2) */
   int         picture_texel;        /* enum rsx_drawn_texel */
   const void *picture_stencil;      /* the stencil, a byte each, when it is not beside the depth; else NULL */
   size_t      picture_stencil_pitch;
};

/* Bytes of a texel in the console's memory */
uint32_t rsx_drawn_texel_size(int texel);

/* The whole picture to memory, rows pitch apart. Between them nothing is
 * written. Memory starts at a multiple of a texel's unit (2 or 4 bytes). */
void rsx_drawn_to_memory(void *memory, uint32_t pitch, const struct rsx_drawn_picture *picture);

/* The other way: width texels of a row in the console's memory, step bytes
 * from one to the next, as the GPU has them. Those of 16 bits a colour are
 * blue, green, red, alpha of 8 bits each then; depth is the word that a
 * colour of that kind has: 24 bits of it above the stencil, from 16 bits
 * the nearest of 24. Written in order and not read. */
void rsx_drawn_from_memory(void *to, const void *memory, uint32_t step, uint32_t width, int texel);

/* Words with a depth that is a float of 24 bits above the stencil, in the
 * host's order, as the GPU has them: the stencil above 24 bits of depth. to
 * is only written, and may be from. */
void rsx_drawn_z24f_words(uint32_t *to, const uint32_t *from, size_t count);

/* The same of depth that is a float of 16 bits: the nearest of 16 bits */
void rsx_drawn_z16f_words(uint16_t *to, const uint16_t *from, size_t count);

/* Bytes of a texel the GPU has then */
uint32_t rsx_drawn_texel_host(int texel);

/* ---- the pictures a game reads ---- */

#define RSX_DRAWN_READS 16
/* This often a picture that is put into memory before it is asked for is
 * left for the game to ask for, to know whether it still does */
#define RSX_DRAWN_READS_ASK 64

struct rsx_drawn_read
{
   uint32_t read_address;     /* 0: none */
   uint32_t read_used;        /* the clock's when it was last copied or asked for */
   uint32_t read_ahead;       /* copies made before they were asked for */
   int      read_asking;      /* the last copy waits to be asked for */
};

struct rsx_drawn_reads
{
   struct rsx_drawn_read reads_of[RSX_DRAWN_READS];
   uint32_t              reads_clock;
   uint32_t              reads_count;
};

/* The game asked for the picture at address: its number from here on, below
 * RSX_DRAWN_READS; that of the one unused longest when there is no other */
unsigned rsx_drawn_reads_asked(struct rsx_drawn_reads *reads, uint32_t address);

/* The picture at address was drawn. Its number, to copy it now; or -1: the
 * game does not read it. *ahead: whether it is to go to memory as soon as
 * it is there, or to wait until the game asks. */
int rsx_drawn_reads_drawn(struct rsx_drawn_reads *reads, uint32_t address, int *ahead);

/* Memory that is the same word all over, as one that was cleared, as the
 * colour a buffer of the texels of texel over it is all of: 0 when that is
 * not one colour or not one that is known. (The console clears no float
 * format: a game clears that memory as one of 32 bits.) */
int rsx_drawn_cleared(float *colour, uint32_t word, int texel);

#ifdef __cplusplus
}
#endif

#endif
