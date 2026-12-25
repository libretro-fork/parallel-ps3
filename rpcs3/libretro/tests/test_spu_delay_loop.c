/* Loops that wait for an SPU's decrementer (Emu/Cell/spu_delay_loop.c): one
 * a game has, the ways they are written, and what is not one. */

#include "../../Emu/Cell/spu_delay_loop.h"
#include "test_common.h"

#define RDCH(rt)          (0x01A00400u | (rt))
#define RRR(op, t, a, b)  ((uint32_t)(op) << 21 | (uint32_t)(b) << 14 | (uint32_t)(a) << 7 | (uint32_t)(t))
#define SF(t, a, b)       RRR(0x040, t, a, b)
#define CLGT(t, a, b)     RRR(0x2C0, t, a, b)
#define CLGTI(t, a, i)    (0x5Cu << 24 | ((uint32_t)(i) & 0x3FF) << 14 | (uint32_t)(a) << 7 | (uint32_t)(t))
#define BRANCH(op, t, by) ((uint32_t)(op) << 23 | ((uint32_t)(by) & 0xFFFF) << 7 | (uint32_t)(t))
#define BRZ(t, by)        BRANCH(0x040, t, by)
#define BRNZ(t, by)       BRANCH(0x042, t, by)
#define BR(by)            BRANCH(0x064, 0, by)
#define NOP               0x40200000u
#define HBRR              0x12001994u

static struct spu_delay_loop loop;

static int at(const uint32_t *code, uint32_t count, uint32_t index)
{
   return spu_delay_loop_at(code, count, index, &loop);
}

int main(void)
{
   /* as a game has it: rdch r3; again: rdch r61; r59 = r3 - r61; over r4? out; again */
   static const uint32_t game[7] = { 0x4083e784u, 0x01a00403u, 0x01a0043du, 0x0800debbu, 0x58011dbau, 0x217efabau, 0x327ffe00u };
   uint32_t code[10];
   uint32_t i;

   TEST_CHECK(at(game, 7, 2) && loop.delay_base == 3 && loop.delay_limit == 4 && loop.delay_past);
   for (i = 0; i < 7; i++)
      if (i != 2)
         TEST_CHECK(!at(game, 7, i));
   /* not without its end */
   for (i = 0; i < 7; i++)
      TEST_CHECK(!at(game, i, 2));

   /* back while the limit is over it, with what does nothing between */
   code[0] = NOP;           code[1] = RDCH(10);      code[2] = NOP;
   code[3] = SF(11, 10, 5); code[4] = HBRR;          code[5] = CLGT(12, 6, 11);
   code[6] = BRNZ(12, -6);  code[7] = NOP;
   TEST_CHECK(at(code, 8, 1) && loop.delay_base == 5 && loop.delay_limit == 6 && !loop.delay_past);
   code[6] = BRNZ(12, -5);
   TEST_CHECK(at(code, 8, 1));
   /* back when it is not: that is no wait */
   code[6] = BRZ(12, -5);
   TEST_CHECK(!at(code, 8, 1));

   /* a number, and back while it is not over that */
   code[5] = CLGTI(12, 11, 100);
   TEST_CHECK(at(code, 8, 1) && loop.delay_limit >= 128 && loop.delay_value == 100 && loop.delay_past);
   code[5] = CLGTI(12, 11, -2);
   TEST_CHECK(at(code, 8, 1) && loop.delay_value == 0xFFFFFFFEu);
   code[6] = BRNZ(12, -5);
   TEST_CHECK(!at(code, 8, 1));

   /* something else is done in it */
   code[5] = CLGT(12, 6, 11);
   TEST_CHECK(at(code, 8, 1));
   code[2] = 0x1c0304c0u;   /* ai */
   TEST_CHECK(!at(code, 8, 1));
   code[2] = 0x01a00386u;   /* rdch of another channel */
   TEST_CHECK(!at(code, 8, 1));
   code[2] = NOP;
   code[0] = 0x24004540u;   /* stqd, where the loop begins before the read */
   TEST_CHECK(at(code, 8, 1));
   code[6] = BRNZ(12, -6);
   TEST_CHECK(!at(code, 8, 1));

   /* what it is held to is written in it */
   code[6] = BRNZ(12, -5);
   code[3] = SF(5, 10, 5);  code[5] = CLGT(12, 6, 5);
   TEST_CHECK(!at(code, 8, 1));
   code[3] = SF(11, 10, 5); code[5] = CLGT(6, 6, 11); code[6] = BRNZ(6, -5);
   TEST_CHECK(!at(code, 8, 1));
   code[3] = SF(11, 10, 5); code[5] = CLGT(12, 10, 11); code[6] = BRNZ(12, -5);
   TEST_CHECK(!at(code, 8, 1));

   /* any words at all: nothing outside of them is read */
   for (i = 0; i < 200000; i++)
   {
      static uint32_t seed = 1;
      uint32_t k;
      for (k = 0; k < 10; k++)
      {
         static const uint32_t some[8] = { RDCH(1), SF(2, 1, 3), CLGT(4, 2, 5), NOP, 0, 0, 0, 0 };
         seed = seed * 1103515245u + 12345u;
         code[k] = some[(seed >> 16) & 7] ? some[(seed >> 16) & 7] : (seed >> 20) & 1 ? BRNZ(4, (int)((seed >> 8) & 15) - 12) : BR((int)((seed >> 8) & 15) - 12);
      }
      if (at(code, 10, i % 10))
         TEST_CHECK(loop.delay_base == 3 && loop.delay_limit == 5);
   }

   printf("test_spu_delay_loop: %s\n", test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
