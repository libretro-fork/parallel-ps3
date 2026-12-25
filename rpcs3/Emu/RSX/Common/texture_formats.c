/* The console's texture and buffer formats (texture_formats.h). C89. */

#include "texture_formats.h"

#define ALL    (RSX_FORMAT_CAN_SIGNED | RSX_FORMAT_CAN_BIASED | RSX_FORMAT_CAN_GAMMA)
#define BIASED RSX_FORMAT_CAN_BIASED
#define COLOUR RSX_FORMAT_IS_COLOUR

/* From 0x80. What may be done to them is from tests on the console: for a
 * depth format, X16, Y16_X16 and the two HILO8 gamma hangs it, and what is
 * left out for them besides is ignored; nothing works for floats. Where
 * alpha is always one it is not to be read as signed. */
static const struct rsx_texture_format s_texture_formats[32] =
{
   {  0, 1, 1, 0,      COLOUR, 15,  0 },
   {  1, 1, 1, ALL,    COLOUR, 14,  9 },  /* B8 */
   {  2, 1, 1, ALL,    COLOUR, 15,  2 },  /* A1R5G5B5 */
   {  2, 1, 1, ALL,    COLOUR, 15,  0 },  /* A4R4G4B4 */
   {  2, 1, 1, ALL,    COLOUR, 14,  3 },  /* R5G6B5 */
   {  4, 1, 1, ALL,    COLOUR, 15,  8 },  /* A8R8G8B8 */
   {  8, 4, 4, ALL,    COLOUR, 15,  0 },  /* DXT1 */
   { 16, 4, 4, ALL,    COLOUR, 15,  0 },  /* DXT23 */
   { 16, 4, 4, ALL,    COLOUR, 15,  0 },  /* DXT45 */
   {  0, 1, 1, 0,      COLOUR, 15,  0 },
   {  0, 1, 1, 0,      COLOUR, 15,  0 },
   {  2, 1, 1, ALL,    COLOUR, 15, 10 },  /* G8B8 */
   {  0, 1, 1, 0,      COLOUR, 15,  0 },
   {  4, 2, 1, ALL,    COLOUR, 14,  0 },  /* B8R8_G8R8 */
   {  4, 2, 1, ALL,    COLOUR, 14,  0 },  /* R8B8_R8G8 */
   {  2, 1, 1, ALL,    COLOUR, 14,  0 },  /* R6G5B5 */
   {  4, 1, 1, BIASED, RSX_FORMAT_IS_DEPTH24,  15, 0 },
   {  4, 1, 1, BIASED, RSX_FORMAT_IS_DEPTH24F, 15, 0 },
   {  2, 1, 1, BIASED, RSX_FORMAT_IS_DEPTH16,  15, 0 },
   {  2, 1, 1, BIASED, RSX_FORMAT_IS_DEPTH16F, 15, 0 },
   {  2, 1, 1, BIASED | RSX_FORMAT_CAN_16BITS, COLOUR, 15, 0 },  /* X16 */
   {  4, 1, 1, RSX_FORMAT_CAN_SIGNED | BIASED | RSX_FORMAT_CAN_16BITS, COLOUR, 15, 0 },  /* Y16_X16 */
   {  0, 1, 1, 0,      COLOUR, 15,  0 },
   {  2, 1, 1, ALL,    COLOUR, 15,  0 },  /* R5G5B5A1 */
   {  2, 1, 1, BIASED, COLOUR, 15,  0 },  /* HILO8 */
   {  2, 1, 1, 0,      COLOUR, 15,  0 },  /* HILO_S8 */
   {  8, 1, 1, 0,      COLOUR, 15, 11 },  /* W16_Z16_Y16_X16_FLOAT */
   { 16, 1, 1, 0,      COLOUR, 15, 12 },  /* W32_Z32_Y32_X32_FLOAT */
   {  4, 1, 1, 0,      COLOUR, 15, 13 },  /* X32_FLOAT */
   {  2, 1, 1, ALL,    COLOUR, 14,  0 },  /* D1R5G5B5 */
   {  4, 1, 1, ALL,    COLOUR, 14,  0 },  /* D8R8G8B8 */
   {  4, 1, 1, 0,      COLOUR, 15,  0 }   /* Y16_X16_FLOAT */
};

/* As they are drawn: all four channels, blue in all, green and blue twice,
 * alpha one, alpha nothing */
enum { OUT_RGBA = 0, OUT_BBBB, OUT_GBGB, OUT_RGB1, OUT_RGB0 };

static const struct rsx_colour_format s_colour_formats[17] =
{
   {  0, 0,    OUT_RGBA },
   {  2, 0x82, OUT_RGB0 },  /* X1R5G5B5_Z1R5G5B5 */
   {  2, 0x82, OUT_RGB1 },  /* X1R5G5B5_O1R5G5B5 */
   {  2, 0x84, OUT_RGBA },  /* R5G6B5 */
   {  4, 0x85, OUT_RGB0 },  /* X8R8G8B8_Z8R8G8B8 */
   {  4, 0x85, OUT_RGB1 },  /* X8R8G8B8_O8R8G8B8 */
   {  0, 0,    OUT_RGBA },
   {  0, 0,    OUT_RGBA },
   {  4, 0x85, OUT_RGBA },  /* A8R8G8B8 */
   {  1, 0x81, OUT_BBBB },  /* B8 */
   {  2, 0x8B, OUT_GBGB },  /* G8B8 */
   {  8, 0x9A, OUT_RGBA },  /* W16Z16Y16X16 */
   { 16, 0x9B, OUT_RGBA },  /* W32Z32Y32X32 */
   {  4, 0x9C, OUT_RGBA },  /* X32 */
   {  4, 0x85, OUT_RGB0 },  /* X8B8G8R8_Z8B8G8R8 */
   {  4, 0x85, OUT_RGB1 },  /* X8B8G8R8_O8B8G8R8 */
   {  4, 0x85, OUT_RGBA }   /* A8B8G8R8 */
};

const struct rsx_texture_format *rsx_texture_format_of(uint32_t format)
{
   /* (the first is none) */
   return &s_texture_formats[(format & ~(uint32_t)31) == 0x80 ? format & 31 : 0];
}

const struct rsx_colour_format *rsx_colour_format_of(uint32_t format)
{
   return &s_colour_formats[format < 17 ? format : 0];
}
