/* What the console's texture and buffer formats are: how large their texels
 * are, what may be done to them, and which of the one kind stands for which
 * of the other. The numbers are the console's own (gcm_enums.h).
 *
 * C89. */

#ifndef RSX_TEXTURE_FORMATS_H
#define RSX_TEXTURE_FORMATS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What the console can do to a texture's channels as it reads them */
#define RSX_FORMAT_CAN_SIGNED     1   /* read as signed */
#define RSX_FORMAT_CAN_BIASED     2   /* 2x - 1 */
#define RSX_FORMAT_CAN_GAMMA      4
#define RSX_FORMAT_CAN_16BITS     8   /* its channels have 16 bits */

/* As rsx::format_class_ has them */
#define RSX_FORMAT_IS_COLOUR      1
#define RSX_FORMAT_IS_DEPTH16     2
#define RSX_FORMAT_IS_DEPTH16F    4
#define RSX_FORMAT_IS_DEPTH24     8
#define RSX_FORMAT_IS_DEPTH24F    16

struct rsx_texture_format
{
   uint8_t format_block_bytes;    /* of a texel, or of a compressed block; 0: there is no such format */
   uint8_t format_block_width;    /* texels of a block */
   uint8_t format_block_height;
   uint8_t format_can;            /* RSX_FORMAT_CAN_* */
   uint8_t format_kind;           /* RSX_FORMAT_IS_* */
   uint8_t format_signed;         /* its channels a host's signed format reads right: alpha 1, red 2, green 4, blue 8 */
   uint8_t format_surface;        /* the colour buffer that is drawn to in its place; 0: none */
};

struct rsx_colour_format
{
   uint8_t colour_bytes;          /* 0: there is no such format */
   uint8_t colour_texture;        /* the texture format it reads as */
   uint8_t colour_out;            /* what becomes of the channels as they are drawn: ROP_channel_remap */
};

/* The format of a number (CELL_GCM_TEXTURE_*, without its flags). Never
 * NULL: one there is not has no bytes */
const struct rsx_texture_format *rsx_texture_format_of(uint32_t format);

/* That of a colour buffer (CELL_GCM_SURFACE_*). Never NULL */
const struct rsx_colour_format *rsx_colour_format_of(uint32_t format);

#ifdef __cplusplus
}
#endif

#endif
