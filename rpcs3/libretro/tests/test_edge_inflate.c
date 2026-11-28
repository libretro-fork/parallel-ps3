/* One segment of EDGE zlib decoded on the calling thread
 * (Emu/Cell/Modules/edge_inflate.c): a raw deflate stream of up to 64 KiB
 * into the buffer it is for, a stored segment copied, a bad or short
 * stream and a wrong size refused, and the decoders it keeps used again.
 * C89. */

#include "test_common.h"
#include "../../Emu/Cell/Modules/edge_inflate.h"

#include <encodings/deflate.h>

#define SEG 0x10000

static uint8_t s_plain[SEG];
static uint8_t s_packed[SEG * 2];
static uint8_t s_out[SEG + 16];

/* @n octets of s_plain as a raw deflate stream in s_packed: its length */
static size_t pack(size_t n, int level)
{
   void *z = rdeflate_new(level, -15);
   size_t wrote = 0;
   int r;
   TEST_CHECK(z != NULL);
   rdeflate_set_in(z, s_plain, n);
   rdeflate_set_out(z, s_packed, sizeof(s_packed));
   rdeflate_finish(z);
   r = rdeflate_process(z, NULL, &wrote);
   TEST_CHECK(r == RDEFLATE_PROCESS_END);
   rdeflate_free(z);
   return wrote;
}

int main(void)
{
   static const size_t sizes[] = { 1, 2, 255, 4096, 40000, SEG };
   size_t i;
   int round;

   for (round = 0; round < 3; round++)
   {
      for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
      {
         const size_t n = sizes[i];
         size_t packed;

         test_gen(s_plain, n, (uint32_t)(n + round * 7));
         packed = pack(n, round == 0 ? 1 : 9);

         /* Whole, with nothing written past its end */
         memset(s_out, 0xA5, sizeof(s_out));
         TEST_CHECK(edge_inflate_segment(s_packed, packed, s_out, n, 0) == 1);
         TEST_CHECK(memcmp(s_out, s_plain, n) == 0);
         TEST_CHECK(s_out[n] == 0xA5);

         /* The stream cut short, and the wrong size asked for */
         if (packed > 4)
            TEST_CHECK(edge_inflate_segment(s_packed, packed - 3, s_out, n, 0) == 0);
         if (n > 1)
            TEST_CHECK(edge_inflate_segment(s_packed, packed, s_out, n - 1, 0) == 0);
         memset(s_out, 0xA5, sizeof(s_out));
         TEST_CHECK(edge_inflate_segment(s_packed, packed, s_out, n + 8, 0) == 0);
         TEST_CHECK(s_out[n + 8] == 0xA5);

         /* Stored */
         memset(s_out, 0xA5, sizeof(s_out));
         TEST_CHECK(edge_inflate_segment(s_plain, n, s_out, n, 1) == 1);
         TEST_CHECK(memcmp(s_out, s_plain, n) == 0 && s_out[n] == 0xA5);
         TEST_CHECK(edge_inflate_segment(s_plain, n, s_out, n + 1, 1) == 0);
      }
   }

   /* Not a deflate stream at all */
   memset(s_packed, 0xFF, 64);
   TEST_CHECK(edge_inflate_segment(s_packed, 64, s_out, 100, 0) == 0);

   edge_inflate_free();

   /* And after the decoders were let go */
   test_gen(s_plain, 4096, 99);
   i = pack(4096, 9);
   TEST_CHECK(edge_inflate_segment(s_packed, i, s_out, 4096, 0) == 1);
   TEST_CHECK(memcmp(s_out, s_plain, 4096) == 0);
   edge_inflate_free();

   if (test_failures)
      return 1;
   printf("test_edge_inflate: ok\n");
   return 0;
}
