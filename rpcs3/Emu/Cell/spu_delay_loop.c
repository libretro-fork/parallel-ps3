/* Loops that wait for an SPU's decrementer (spu_delay_loop.h). C89. */

#include "spu_delay_loop.h"

#define OP_RDCH_DEC 0x01A00400u   /* rdch of channel 8, without its target */
#define OP_SF       0x040
#define OP_CLGT     0x2C0
#define OP_CGT      0x240
#define OP_NOP      0x201
#define OP_LNOP     0x001
#define OP_HBR      0x1AC
#define OP_BRZ      0x040
#define OP_BRNZ     0x042
#define OP_BR       0x064
#define OP_CLGTI    0x5C
#define OP_CGTI     0x4C
#define NONE        128
#define LONGEST     12

/* Does nothing: a nop, or a hint of where a branch goes */
static int delay_nothing(uint32_t op)
{
   return (op >> 21) == OP_NOP || (op >> 21) == OP_LNOP || (op >> 21) == OP_HBR || (op >> 26) == 4;
}

/* Where a relative branch goes, in instructions from itself */
static int32_t delay_branch(uint32_t op)
{
   const int32_t by = (int32_t)((op >> 7) & 0xFFFF);
   return by & 0x8000 ? by - 0x10000 : by;
}

/* Whether at is where the loop begins that reads the decrementer at index:
 * there, or before it with nothing between */
static int delay_begins(const uint32_t *code, int32_t at, int32_t index)
{
   if (at < 0 || at > index)
      return 0;
   for (; at < index; at++)
      if (!delay_nothing(code[at]))
         return 0;
   return 1;
}

int spu_delay_loop_at(const uint32_t *code, uint32_t count, uint32_t index,
      struct spu_delay_loop *loop)
{
   uint32_t now, passed = NONE, test = NONE, over = 0, i, last;

   if (index >= count || (code[index] & ~(uint32_t)0x7F) != OP_RDCH_DEC)
      return 0;

   now  = code[index] & 0x7F;
   last = count - index > LONGEST ? index + LONGEST : count;
   loop->delay_base = loop->delay_limit = NONE;
   loop->delay_value = 0;

   for (i = index + 1; i < last; i++)
   {
      const uint32_t op = code[i];
      const uint32_t rt = op & 0x7F, ra = (op >> 7) & 0x7F, rb = (op >> 14) & 0x7F;

      if (delay_nothing(op))
         continue;

      if (passed == NONE)
      {
         /* rb less ra */
         if ((op >> 21) != OP_SF || ra != now || rb == now)
            return 0;
         passed           = rt;
         loop->delay_base = rb;
      }
      else if (test == NONE)
      {
         if ((op >> 21) == OP_CLGT || (op >> 21) == OP_CGT)
         {
            if (ra == rb || (ra != passed && rb != passed))
               return 0;
            over              = ra == passed;
            loop->delay_limit = over ? rb : ra;
         }
         else if (((op >> 24) == OP_CLGTI || (op >> 24) == OP_CGTI) && ra == passed)
         {
            const uint32_t value = (op >> 14) & 0x3FF;
            over              = 1;
            loop->delay_value = value & 0x200 ? value | 0xFFFFFC00u : value;
         }
         else
            return 0;
         test = rt;
      }
      else
      {
         const int32_t to = (int32_t)i + delay_branch(op);
         uint32_t on_true = (op >> 23) == OP_BRNZ;

         if ((!on_true && (op >> 23) != OP_BRZ) || rt != test)
            return 0;

         if (!delay_begins(code, to, (int32_t)index))
         {
            /* out of it, then: and what follows goes back */
            if (to >= 0 && to <= (int32_t)i && to > (int32_t)index)
               return 0;
            on_true = !on_true;
            for (i++; i < last && delay_nothing(code[i]); i++)
               ;
            if (i >= last || (code[i] >> 23) != OP_BR || !delay_begins(code, (int32_t)i + delay_branch(code[i]), (int32_t)index))
               return 0;
         }

         /* once more while it is not over the limit, or under it */
         if (on_true == over)
            return 0;

         loop->delay_past = over;
         return loop->delay_base != passed && loop->delay_base != test &&
               loop->delay_limit != now && loop->delay_limit != passed && loop->delay_limit != test;
      }
   }

   return 0;
}
