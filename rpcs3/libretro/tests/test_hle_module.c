/* What the log says of a call of a C library module (hle_module.c): each
 * kind and size of argument, held to what printf makes of it. C89. */

#include <stdio.h>
#include <string.h>

#include "../../Emu/Cell/hle_module.h"
#include "test_common.h"

static int text_at(uint32_t addr, char *out, size_t size)
{
   if (addr != 0x10000)
      return 0;
   strncpy(out, "a name", size);
   return 1;
}

int main(void)
{
   static const uint64_t values[] = { 0, 1, 127, 128, 255, 32767, 32768, 65535, 99999, 0x7fffffffu, 0x80000000u, 0xffffffffu, 0x80410402u };
   uint64_t gpr[8];
   double fpr[13];
   struct hle_caller call;
   char said[128], want[128];
   unsigned i, n;

   memset(fpr, 0, sizeof(fpr));
   call.hle_thread = NULL;
   call.hle_gpr    = gpr;
   call.hle_fpr    = fpr;
   for (i = 0; i < sizeof(values) / sizeof(values[0]); i++)
   {
      uint32_t v = (uint32_t)values[i];
      for (n = 0; n < 8; n++)
         /* what is above an argument's size is not it */
         gpr[n] = ((uint64_t)0xabcdef01u << 32) | v;
      sprintf(want, "a=%d, b=%u, c=*0x%x, d=%d, e=%u, f=%d, g=%x%%", (int)(int32_t)v, (unsigned)v, (unsigned)v,
            (int)(int8_t)v, (unsigned)(uint8_t)v, (int)(int16_t)v, (unsigned)(uint16_t)v);
      hle_format(said, sizeof(said), "a=%1d, b=%2u, c=*0x%3x, d=%4bd, e=%5bu, f=%6hd, g=%7hx%", &call, text_at);
      TEST_CHECK(!strcmp(said, want));
   }

   gpr[0] = (uint64_t)0 - 5;
   gpr[1] = ((uint64_t)0x12345678u << 32) | 0x9abcdef0u;
   gpr[2] = (uint64_t)1 << 63;
   gpr[3] = ((uint64_t)0xffffffffu << 32) | 0xffffffffu;
   n = (unsigned)hle_format(said, sizeof(said), "%1ld %2lx %3ld %4lu", &call, text_at);
   TEST_CHECK(!strcmp(said, "-5 123456789abcdef0 -9223372036854775808 18446744073709551615"));
   TEST_CHECK(n == strlen(said));

   gpr[0] = 0x10000;
   gpr[1] = 0;
   gpr[2] = 0x20000;
   fpr[1] = 0.5;
   hle_format(said, sizeof(said), "v=%2f, w=%1f", &call, text_at);
   TEST_CHECK(!strcmp(said, "v=0.5, w=0"));

   hle_format(said, sizeof(said), "%1s %2s %3s", &call, text_at);
   TEST_CHECK(!strcmp(said, "\"a name\" (null) *0x20000"));

   /* cut off, and never past its end */
   for (n = 1; n < 20; n++)
   {
      memset(said, '#', sizeof(said));
      TEST_CHECK(hle_format(said, n, "%1s %2s %3s", &call, text_at) == n - 1);
      TEST_CHECK(strlen(said) == n - 1 && said[n] == '#' && !memcmp(said, "\"a name\" (null) *0x20000", n - 1));
   }
   TEST_CHECK(hle_format(said, 0, "x", &call, text_at) == 0);
   TEST_CHECK(hle_format(said, sizeof(said), "", &call, text_at) == 0 && !said[0]);
   TEST_CHECK(hle_format(said, sizeof(said), "%", &call, text_at) == 1 && said[0] == '%');
   TEST_CHECK(hle_format(said, sizeof(said), "%1", &call, text_at) && !strcmp(said, "65536"));

   printf("test_hle_module: %s\n", test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
