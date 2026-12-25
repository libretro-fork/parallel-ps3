/* The covered bytes of a stretch (util/byte_cover.c) against a table with an
 * entry a byte. */

#include "../../util/byte_cover.h"
#include "test_common.h"

static unsigned seed = 1;
static unsigned rnd(unsigned n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; }

int main(void)
{
   static uint8_t table[5000];
   struct byte_cover cover = { NULL, 0, 0 };
   unsigned round, k, i, seen = 0;

   for (round = 0; round < 3000; round++)
   {
      const unsigned length = 1 + rnd(round % 7 ? 700 : 4999);
      TEST_CHECK(byte_cover_begin(&cover, length));
      memset(table, 0, sizeof(table));
      for (k = 0; k < 40; k++)
      {
         const unsigned offset = rnd(length + 20), row = rnd(round % 2 ? 300 : 9);
         int open = 0;
         for (i = offset; i < offset + row && i < length; i++)
         {
            open |= !table[i];
            table[i] = 1;
         }
         TEST_CHECK(byte_cover_row(&cover, offset, row) == open);
         seen += (unsigned)open;
      }
      /* the one past the end, and one as long as there can be */
      TEST_CHECK(!byte_cover_row(&cover, length, 1));
      byte_cover_row(&cover, length - 1, 0xFFFFFFFFu);
      TEST_CHECK(!byte_cover_row(&cover, length - 1, 5));
   }
   byte_cover_free(&cover);
   TEST_CHECK(byte_cover_begin(&cover, 0) && !byte_cover_row(&cover, 0, 1));
   byte_cover_free(&cover);
   printf("test_byte_cover: %u rows over something new: %s\n", seen, test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
