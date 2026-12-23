/* Draws made as one (Emu/RSX/Common/draw_merge.c) against the same draws made
 * one after the other: random blocks of a game's, put into ranges the way
 * the core puts them (rsx::draw_clause::append), are to come out as the same
 * shapes in the same order. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_common.h"
#include "../../Emu/RSX/Common/draw_merge.h"

#define RANGES 4096
#define SHAPES 65536

struct range { uint32_t first, count; };
struct shape { uint32_t kind, at; };
struct draw  { uint32_t block, kind, first, count; };

struct clause
{
   struct range ranges[RANGES];
   uint32_t used, last, primitive, kind;
   bool     barrier;
};

static struct clause now;
static struct draw   drawn[RANGES];
static struct shape  one[SHAPES], many[SHAPES];
static uint32_t      cuts[RANGES][2], cuts_used;
static uint32_t      seed = 1;

static uint32_t next(uint32_t range)
{
   seed = seed * 1664525u + 1013904223u;
   return (seed >> 8) % range;
}

static uint32_t shape_of(uint32_t primitive)
{
   return primitive == 5 ? 3 : primitive == 8 ? 4 : primitive == 2 ? 2 : primitive == 1 ? 1 : 0;
}

/* As the core does: longer when it goes on where the last ended (a strip is
 * cut there when it is another block's), left out when it is there already,
 * and before those that start later */
static void append(struct clause *to, uint32_t first, uint32_t count)
{
   const bool barrier = to->barrier;
   uint32_t i;
   to->barrier = false;
   if (to->used)
   {
      struct range *last = &to->ranges[to->last];
      if (last->first + last->count == first)
      {
         if (barrier && !shape_of(to->primitive))
         {
            cuts[cuts_used][0]   = first;
            cuts[cuts_used++][1] = 1;
         }
         last->count += count;
         return;
      }
      for (i = 0; i < to->used; i++)
      {
         if (to->ranges[i].first == first && to->ranges[i].count == count)
            return;
         if (to->ranges[i].first > first)
         {
            memmove(&to->ranges[i + 1], &to->ranges[i], (to->used++ - i) * sizeof(to->ranges[0]));
            to->ranges[i].first = first;
            to->ranges[i].count = count;
            to->last            = i;
            return;
         }
      }
   }
   to->ranges[to->used].first = first;
   to->ranges[to->used].count = count;
   to->last                   = to->used++;
}

/* The shapes a clause comes out as */
static uint32_t emit(struct clause *from, struct shape *to, uint32_t used)
{
   const uint32_t shape = shape_of(from->primitive);
   uint32_t i, v, c;
   for (i = 0; i < from->used; i++)
   {
      const struct range *r = &from->ranges[i];
      uint32_t begin        = r->first;
      for (v = r->first; v < r->first + r->count; v++)
      {
         if (!shape)
            for (c = 0; c < cuts_used; c++)
               if (cuts[c][0] == v)
                  begin = v;
         if (shape ? (v - r->first) % shape == shape - 1 : v - begin >= 2)
         {
            to[used].kind = from->kind;
            to[used++].at = v;
         }
      }
   }
   from->used    = 0;
   from->last    = 0;
   from->barrier = false;
   cuts_used     = 0;
   return used;
}

int main(void)
{
   static const uint32_t primitives[5] = { 5, 8, 6, 2, 1 };
   uint32_t round, joined = 0, blocks_all = 0;

   for (round = 0; round < 20000; round++)
   {
      struct rsx_draw_merge merge;
      uint32_t blocks = 1 + next(12), b, i, one_used = 0, many_used = 0, chain = 0, draws_used = 0;
      uint32_t primitive = primitives[next(5)], kind = 1, at = 0;

      rsx_draw_merge_start(&merge);
      memset(&now, 0, sizeof(now));

      for (b = 0; b < blocks; b++)
      {
         const uint32_t shape = shape_of(primitive);
         uint32_t draws       = 1 + next(3), d;
         blocks_all++;

         /* what is drawn next: after the last, over again, before it, ... */
         switch (next(6))
         {
            case 0: at = next(200); break;
            case 1: at = merge.merge_end; break;
            case 2: at += next(40); break;
            default: break;
         }
         if (!next(6))
            kind ^= 3;

         if (chain)
         {
            rsx_draw_merge_block(&merge);
            now.barrier = true;
         }
         else
            rsx_draw_merge_start(&merge);

         now.primitive = primitive;

         for (d = 0; d < draws; d++)
         {
            /* mostly whole shapes, now and then with some left over */
            const uint32_t count = (shape ? shape : 1) * (1 + next(8)) + (next(5) ? 0 : 1) + (shape ? 0 : 2);
            if (!rsx_draw_merge_draw(&merge, primitive, kind, at, count, chain != 0))
            {
               TEST_CHECK(chain != 0);
               many_used = emit(&now, many, many_used);
               chain     = 0;
            }
            now.kind = kind;
            append(&now, at, count);
            drawn[draws_used].block   = b;
            drawn[draws_used].kind    = kind;
            drawn[draws_used].first   = at;
            drawn[draws_used++].count = count;
            at += count + (next(4) ? 0 : next(9));
         }
         if (chain)
            joined++;
         chain++;
      }
      many_used = emit(&now, many, many_used);

      /* one block after the other */
      for (i = 0; i < draws_used; i++)
      {
         if (i && drawn[i].block != drawn[i - 1].block)
            one_used = emit(&now, one, one_used);
         now.kind = drawn[i].kind;
         append(&now, drawn[i].first, drawn[i].count);
      }
      one_used = emit(&now, one, one_used);

      TEST_CHECK(one_used == many_used && !memcmp(one, many, one_used * sizeof(one[0])));
      if (test_failures)
         break;
   }

   TEST_CHECK(joined > blocks_all / 10);
   printf("test_draw_merge: %u blocks, %u of them made with the one before: %s\n", blocks_all, joined, test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
