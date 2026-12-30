/* What is known of the registers where a block begins
 * (rpcs3/Emu/Cell/spu_flow.c), against the same walk with the values
 * themselves, as it was done before: for programs made up here, down to
 * which tag each value was given. C89. */

#include <stdlib.h>

#include "test_common.h"
#include "../../Emu/Cell/spu_flow.h"

#define MOST 14
#define LEADS 10

typedef struct spu_flow_value value_t;

struct plain
{
   value_t own[SPU_FLOW_REGS], begin[SPU_FLOW_REGS], end[SPU_FLOW_REGS];
   uint32_t pc, leads[LEADS], leads_count, first_tag;
   int known, was_known;
};

static struct plain blocks[MOST];
static uint32_t blocks_count, last_tag;
static uint32_t seed = 1;
static uint32_t way[64], steps;

static uint32_t below(uint32_t n)
{
   seed ^= seed << 13;
   seed ^= seed >> 17;
   seed ^= seed << 5;
   return ((seed * 0x9E3779B1u) >> 8) % n;
}

static value_t unknown(uint32_t origin, uint32_t tag)
{
   value_t v;
   memset(&v, 0, sizeof(v));
   v.flow_origin = origin;
   v.flow_tag    = tag;
   return v;
}

static int equal(const value_t *a, const value_t *b)
{
   if ((a->flow_flags ^ b->flow_flags) & ~(uint32_t)(SPU_FLOW_NULL | SPU_FLOW_MASK))
      return 0;
   if (a->flow_flags & SPU_FLOW_CONST)
      return a->flow_value == b->flow_value;
   return a->flow_tag == b->flow_tag && a->flow_origin == b->flow_origin && a->flow_instruction == b->flow_instruction
      && a->flow_ones == b->flow_ones && a->flow_zeroes == b->flow_zeroes;
}

static value_t as_bits(value_t v)
{
   if (v.flow_flags & SPU_FLOW_CONST)
   {
      v.flow_ones   = v.flow_value;
      v.flow_zeroes = ~v.flow_value;
      v.flow_flags  = SPU_FLOW_MASK;
   }
   else if (!(v.flow_flags & ~(uint32_t)SPU_FLOW_NULL))
   {
      v.flow_ones  = v.flow_zeroes = 0;
      v.flow_flags = SPU_FLOW_MASK;
   }
   return v;
}

static value_t merge(const value_t *a, const value_t *b, uint32_t pc)
{
   const uint32_t both = SPU_FLOW_CONST | SPU_FLOW_MASK;

   if (equal(a, b))
      return *b;
   if (((a->flow_flags | b->flow_flags) & both) == both)
   {
      const value_t x = as_bits(*a), y = as_bits(*b);
      value_t v = unknown(pc, 0);
      v.flow_flags  = SPU_FLOW_MASK;
      v.flow_ones   = x.flow_ones & y.flow_ones;
      v.flow_zeroes = x.flow_zeroes & y.flow_zeroes;
      if (x.flow_flags & y.flow_flags & SPU_FLOW_MASK && (v.flow_ones | v.flow_zeroes))
      {
         v.flow_tag = ++last_tag;
         return v;
      }
   }
   return unknown(pc, ++last_tag);
}

/* What a block leaves. @to: where it is to be when it is not for good */
static void walk(uint32_t at, uint32_t deep, value_t *to)
{
   struct plain *const b = &blocks[at];
   value_t (*left)[SPU_FLOW_REGS] = (value_t (*)[SPU_FLOW_REGS])malloc(LEADS * sizeof(*left));
   value_t *in = (value_t*)malloc(sizeof(*left));
   int cut[LEADS], any = 0, all = 1;
   uint32_t i, k, r;

   way[deep] = at;
   steps++;
   for (i = 0; i < b->leads_count; i++)
   {
      uint32_t been = 0;
      cut[i] = 0;
      if (blocks[b->leads[i]].known)
         continue;
      for (k = 1; k <= deep; k++)
         been += way[k] == b->leads[i];
      if (been >= (deep < 20 ? 2u : 1u) || deep >= 22 || b->leads_count >= 8)
         cut[i] = 1;
      else
         walk(b->leads[i], deep + 1, left[i]);
   }
   for (i = 0; i < b->leads_count; i++)
   {
      const struct plain *const f = &blocks[b->leads[i]];
      const value_t *const from = f->known ? f->end : left[i];
      if (cut[i] || !f->known)
         all = 0;
      if (cut[i])
         continue;
      for (r = 0; r < SPU_FLOW_REGS; r++)
         in[r] = any ? merge(&in[r], &from[r], b->pc) : from[r];
      any = 1;
   }
   if (!deep || all)
   {
      if (any)
         memcpy(b->begin, in, sizeof(b->begin));
      b->known = 1;
      to       = b->end;
   }
   for (r = 0; r < SPU_FLOW_REGS; r++)
      to[r] = any && ((b->own[r].flow_flags & SPU_FLOW_NULL) || equal(&in[r], &b->own[r])) ? in[r] : b->own[r];
   free(left);
   free(in);
}

static void make(void)
{
   uint32_t i, k, r;

   blocks_count = 1 + below(MOST);
   last_tag     = 0;
   memset(blocks, 0, sizeof(blocks));
   for (i = 0; i < blocks_count; i++)
   {
      blocks[i].pc        = 0x3000 + i * 0x40;
      blocks[i].first_tag = last_tag + 1;
      last_tag           += SPU_FLOW_REGS;
      blocks[i].known     = blocks[i].was_known = !i || !below(12);
   }
   for (i = 0; i < blocks_count; i++)
   {
      struct plain *const b = &blocks[i];
      const uint32_t writes = below(6) ? 3 : 0;
      for (r = 0; r < SPU_FLOW_REGS; r++)
      {
         value_t v = unknown(b->pc, b->first_tag + r);
         b->begin[r] = v;
         if (!b->known)
            v.flow_flags = SPU_FLOW_NULL;
         if (below(12) < writes)
         {
            v = unknown(b->pc, 0);
            switch (below(6))
            {
               case 0:
               case 1:
                  v.flow_flags = SPU_FLOW_CONST;
                  v.flow_value = below(3) * 0x10;
                  v.flow_tag   = SPU_FLOW_NO;
                  break;
               case 2:
                  v.flow_flags  = SPU_FLOW_MASK;
                  v.flow_ones   = below(4);
                  v.flow_zeroes = 0xF0;
                  v.flow_tag    = ++last_tag;
                  break;
               case 3:
                  /* that of another register */
                  v.flow_tag = b->first_tag + below(SPU_FLOW_REGS);
                  break;
               case 4:
                  v.flow_tag         = ++last_tag;
                  v.flow_instruction = 1;
                  break;
               default:
                  v.flow_tag    = 5;
                  v.flow_origin = SPU_FLOW_NO;   /* the address in front of a program at 0 */
                  break;
            }
         }
         b->own[r] = v;
      }
      memcpy(b->end, b->own, sizeof(b->end));
   }
   /* One after the other mostly, with some ways across */
   for (i = 1; i < blocks_count; i++)
      blocks[i].leads[blocks[i].leads_count++] = i - 1;
   for (k = below(blocks_count); k; k--)
   {
      i = below(blocks_count);
      if (blocks[i].leads_count < 3)
         blocks[i].leads[blocks[i].leads_count++] = below(blocks_count);
   }
   if (!below(8))
      for (i = below(blocks_count); blocks[i].leads_count < LEADS; )
         blocks[i].leads[blocks[i].leads_count++] = below(blocks_count);
}

static int same(const value_t *a, const value_t *b)
{
   return !((a->flow_flags ^ b->flow_flags) & ~(uint32_t)SPU_FLOW_NULL) && a->flow_value == b->flow_value && a->flow_tag == b->flow_tag
      && a->flow_ones == b->flow_ones && a->flow_zeroes == b->flow_zeroes && a->flow_origin == b->flow_origin
      && a->flow_instruction == b->flow_instruction;
}

int main(int argc, char **argv)
{
   static value_t at[SPU_FLOW_REGS];
   const uint32_t times = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 0) : 400;
   struct spu_flow *const flow = spu_flow_new();
   uint32_t n, i, k, r, tag;

   TEST_CHECK(flow != NULL);
   if (!flow)
      return 1;
   for (n = 0; n < times && !test_failures; n++)
   {
      make();
      tag = last_tag;
      spu_flow_reset(flow);
      for (i = 0; i < blocks_count; i++)
      {
         TEST_CHECK(spu_flow_block(flow, blocks[i].pc, blocks[i].own, blocks[i].first_tag, blocks[i].was_known) == i);
         for (k = 0; k < blocks[i].leads_count; k++)
            TEST_CHECK(spu_flow_lead(flow, i, blocks[blocks[i].leads[k]].pc));
      }
      TEST_CHECK(spu_flow_solve(flow, &tag));
      for (i = 0; i < blocks_count; i++)
         if (!blocks[i].known)
            walk(i, 0, NULL);
      TEST_CHECK(tag == last_tag);
      for (i = 0; i < blocks_count; i++)
      {
         int leaves = 0;
         TEST_CHECK(spu_flow_find(flow, blocks[i].pc) == i);
         spu_flow_begin(flow, i, at);
         for (r = 0; r < SPU_FLOW_REGS; r++)
         {
            TEST_CHECK(same(&at[r], &blocks[i].begin[r]));
            TEST_CHECK(!(at[r].flow_flags & SPU_FLOW_NULL));
            leaves |= (blocks[i].end[r].flow_flags & SPU_FLOW_CONST) && (blocks[i].end[r].flow_value & 0xF0) == 0x20;
         }
         TEST_CHECK(!spu_flow_leaves(flow, i, 0x2F, 0xF0) == !leaves);
      }
      TEST_CHECK(spu_flow_find(flow, 0x3000 + blocks_count * 0x40) == SPU_FLOW_NO);
      TEST_CHECK(spu_flow_find(flow, 0x3002) == SPU_FLOW_NO);
   }
   /* From where there is none, and out of turn */
   spu_flow_reset(flow);
   TEST_CHECK(spu_flow_block(flow, 0x100, blocks[0].own, 1, 0) == 0);
   TEST_CHECK(spu_flow_block(flow, 0x200, blocks[0].own, 1, 0) == 1);
   TEST_CHECK(spu_flow_block(flow, 0x40004, blocks[0].own, 1, 0) == SPU_FLOW_NO);
   TEST_CHECK(spu_flow_lead(flow, 0, 0x300) && spu_flow_lead(flow, 1, 0x100));
   TEST_CHECK(!spu_flow_lead(flow, 0, 0x100) && !spu_flow_lead(flow, 2, 0x100));
   TEST_CHECK(!spu_flow_solve(flow, &tag));
   spu_flow_free(flow);
   spu_flow_free(NULL);
   if (test_failures)
      return 1;
   printf("PASS: test_spu_flow (%u steps)\n", (unsigned)steps);
   return 0;
}
