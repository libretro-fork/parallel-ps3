/* The compression of an EDAT's blocks (Crypto/edat_lz.c), against an encoder
 * of this test's own:
 *
 * - what is encoded comes out, whatever it is: noise, text, runs that go on
 *   into themselves, one byte for all of it, nothing, with an end marked or
 *   the block full;
 * - a block that is stored as it is has its length, and no more is copied
 *   than there is;
 * - cut short, damaged or too large for the room there is it fails, and
 *   nothing outside of the buffers is touched (built with the sanitizers). */

#include <string.h>

#include "../../Crypto/edat_lz.h"
#include "edat_lz_encode.h"
#include "test_common.h"

#define BLOCK EDAT_LZ_BLOCK

static void fill(unsigned char *p, size_t n, int kind)
{
   static const char words[] = "the edat of the game is read by the block, and the block by the byte; ";
   unsigned int x = 7u + (unsigned int)kind;
   size_t i;
   for (i = 0; i < n; i++)
   {
      x = x * 1664525u + 1013904223u;
      switch (kind)
      {
         case 0:  p[i] = (unsigned char)(x >> 24); break;
         case 1:  p[i] = (unsigned char)words[(i + (i / 700) * 13) % (sizeof(words) - 1)]; break;
         case 2:  p[i] = 0; break;
         case 3:  p[i] = (unsigned char)(i % 3 + (i / 1000)); break;
         case 4:  p[i] = (unsigned char)(x >> 30); break;
         default: p[i] = (x >> 28) ? (unsigned char)(i ? p[i / 2] : 1) : (unsigned char)(x >> 16); break;
      }
   }
}

int main(void)
{
   static struct lzenc e;
   static unsigned char in[BLOCK], out[BLOCK + 8];
   static const size_t sizes[] = { 1, 2, 7, 64, 1000, BLOCK };
   size_t s;
   int kind, head, bad = 0;

   for (kind = 0; kind < 6; kind++)
      for (s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++)
         for (head = 0; head <= 8; head += 4)
         {
            const size_t n = sizes[s];
            unsigned char *tight;
            size_t cut;

            fill(in, n, kind);

            lzenc_encode(&e, in, n, head, 1);
            memset(out, 0xEE, sizeof(out));
            TEST_CHECK(edat_lz_decode(out, BLOCK, e.out, e.size) == (int)n && !memcmp(in, out, n));

            lzenc_encode(&e, in, n, head, 0);
            memset(out, 0xEE, sizeof(out));
            TEST_CHECK(edat_lz_decode(out, n, e.out, e.size) == (int)n && !memcmp(in, out, n) && out[n] == 0xEE);

            /* Too large, or some of it: in memory of just that size */
            TEST_CHECK(edat_lz_decode(out, n - 1, e.out, e.size) <= (int)n - 1);
            for (cut = 0; cut < e.size; cut += 1 + e.size / 23)
            {
               tight = (unsigned char*)malloc(cut ? cut : 1);
               memcpy(tight, e.out, cut);
               bad += edat_lz_decode(out, n, tight, cut) > (int)n;
               free(tight);
            }
            tight = (unsigned char*)malloc(e.size);
            for (cut = 1; cut < e.size; cut += 1 + e.size / 37)
            {
               memcpy(tight, e.out, e.size);
               tight[cut] ^= (unsigned char)(1u << (cut & 7));
               bad += edat_lz_decode(out, n, tight, e.size) > (int)n;
            }
            free(tight);
         }
   TEST_CHECK(!bad);

   /* Nothing, and as it is */
   lzenc_encode(&e, in, 0, 0, 1);
   TEST_CHECK(edat_lz_decode(out, BLOCK, e.out, e.size) == 0);
   fill(in, 100, 0);
   e.out[0] = 0xFF;
   e.out[1] = e.out[2] = e.out[3] = 0;
   e.out[4] = 100;
   memcpy(e.out + 5, in, 100);
   TEST_CHECK(edat_lz_decode(out, BLOCK, e.out, 105) == 100 && !memcmp(in, out, 100));
   TEST_CHECK(edat_lz_decode(out, 99, e.out, 105) == -1);
   TEST_CHECK(edat_lz_decode(out, BLOCK, e.out, 104) == -1);
   TEST_CHECK(edat_lz_decode(out, BLOCK, e.out, 4) == -1);

   if (test_failures)
      return 1;
   printf("PASS: test_edat_lz\n");
   return 0;
}
