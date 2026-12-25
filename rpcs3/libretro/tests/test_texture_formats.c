/* The console's texture and buffer formats (Emu/RSX/Common/texture_formats.c):
 * every one there is, what is no format, and that a buffer and the texture it
 * reads as have texels of one size. */

#include <stdio.h>

#include "../../Emu/RSX/Common/texture_formats.h"
#include "test_common.h"

int main(void)
{
   /* bytes of a texel, or of a block, by format from 0x80 */
   static const uint8_t bytes[32] =
   {
      0, 1, 2, 2, 2, 4, 8, 16, 16, 0, 0, 2, 0, 4, 4, 2,
      4, 4, 2, 2, 2, 4, 0, 2, 2, 2, 8, 16, 4, 2, 4, 4
   };
   static const uint8_t colours[17] = { 0, 2, 2, 2, 4, 4, 0, 0, 4, 1, 2, 8, 16, 4, 4, 4, 4 };
   uint32_t i;

   for (i = 0; i < 0x400; i++)
   {
      const struct rsx_texture_format *format = rsx_texture_format_of(i);
      const struct rsx_colour_format  *colour = rsx_colour_format_of(i);

      TEST_CHECK(format->format_block_bytes == (i >= 0x80 && i < 0xA0 ? bytes[i - 0x80] : 0));
      TEST_CHECK((format->format_block_height == 4) == (i >= 0x86 && i <= 0x88));
      TEST_CHECK(format->format_block_width == (i >= 0x86 && i <= 0x88 ? 4 : i == 0x8D || i == 0x8E ? 2 : 1));
      TEST_CHECK((format->format_kind != RSX_FORMAT_IS_COLOUR) == (i >= 0x90 && i <= 0x93));

      if (format->format_surface)
         TEST_CHECK(rsx_colour_format_of(format->format_surface)->colour_bytes == format->format_block_bytes &&
               rsx_colour_format_of(format->format_surface)->colour_texture == i);

      TEST_CHECK(colour->colour_bytes == (i < 17 ? colours[i] : 0));
      if (colour->colour_bytes)
         TEST_CHECK(rsx_texture_format_of(colour->colour_texture)->format_block_bytes == colour->colour_bytes);
   }

   /* a number far off is none */
   TEST_CHECK(!rsx_texture_format_of(0xFFFFFF85u)->format_block_bytes);
   TEST_CHECK(!rsx_colour_format_of(0xFFFFFFFFu)->colour_bytes);

   printf("test_texture_formats: %s\n", test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
