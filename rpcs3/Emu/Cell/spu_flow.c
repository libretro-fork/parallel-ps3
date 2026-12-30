/* What is known of the registers where a block begins: see spu_flow.h */

#include <stdlib.h>
#include <string.h>

#include "spu_flow.h"

/* A value's number. Below FLOW_OWN: nothing is known of it, the upper half
 * is where it is from and the lower one its tag. Else what a block leaves
 * in a register, or one made by merging two */
#define FLOW_OWN    ((uint64_t)1 << 62)
#define FLOW_MADE   ((uint64_t)1 << 63)

/* How far back a way is walked, and from how many blocks on that lead to
 * one none of them is walked to */
#define FLOW_DEEP   22u
#define FLOW_TWICE  20u
#define FLOW_WIDE   8u

struct flow_block
{
   const struct spu_flow_value *own;
   uint32_t pc;
   uint32_t leads, leads_count;
   uint32_t writes_count;
   int      known;
   uint8_t  writes[SPU_FLOW_REGS];        /* the registers it writes */
   uint64_t is[SPU_FLOW_REGS];            /* what it leaves in those */
   uint64_t begin[SPU_FLOW_REGS];
   uint64_t end[SPU_FLOW_REGS];
};

/* A block on the way back */
struct flow_step
{
   uint32_t block, done;
   uint32_t cut;                          /* the leads not walked, a bit each */
   uint32_t taken;                        /* which lead of the one before this is */
   uint64_t left[FLOW_WIDE][SPU_FLOW_REGS];
};

struct spu_flow
{
   struct flow_block     *blocks;
   uint32_t               blocks_size, blocks_room;
   uint32_t              *leads;
   uint32_t               leads_size, leads_room;
   struct spu_flow_value *made;
   uint32_t               made_size, made_room;
   uint32_t              *tag;
   int                    failed;
   uint64_t               merged[SPU_FLOW_REGS];
   struct flow_step       steps[FLOW_DEEP + 1];
   uint32_t               at[SPU_FLOW_LAST / 4 + 1];   /* the block at each address, if it is that one */
};

struct spu_flow *spu_flow_new(void)
{
   return (struct spu_flow*)calloc(1, sizeof(struct spu_flow));
}

void spu_flow_free(struct spu_flow *flow)
{
   if (!flow)
      return;
   free(flow->blocks);
   free(flow->leads);
   free(flow->made);
   free(flow);
}

void spu_flow_reset(struct spu_flow *flow)
{
   flow->blocks_size = 0;
   flow->leads_size  = 0;
   flow->made_size   = 0;
   flow->failed      = 0;
}

/* Room for one more */
static int flow_room(void **data, uint32_t size, uint32_t *room, size_t each)
{
   void *more;
   uint32_t to;

   if (size < *room)
      return 1;
   to = *room ? *room * 2 : 64;
   if (to < *room || to > (size_t)-1 / each)
      return 0;
   more = realloc(*data, to * each);
   if (!more)
      return 0;
   *data = more;
   *room = to;
   return 1;
}

static uint64_t flow_unknown(uint32_t origin, uint32_t tag)
{
   return (uint64_t)origin << 32 | tag;
}

uint32_t spu_flow_find(const struct spu_flow *flow, uint32_t pc)
{
   uint32_t i;

   if (pc > SPU_FLOW_LAST || (pc & 3))
      return SPU_FLOW_NO;
   i = flow->at[pc / 4];
   return i < flow->blocks_size && flow->blocks[i].pc == pc ? i : SPU_FLOW_NO;
}

uint32_t spu_flow_block(struct spu_flow *flow, uint32_t pc, const struct spu_flow_value *own, uint32_t first_tag, int known)
{
   const uint32_t number = flow->blocks_size;
   void *blocks = flow->blocks;
   struct flow_block *b;
   uint32_t r;

   if (pc > SPU_FLOW_LAST || (pc & 3) || !flow_room(&blocks, number, &flow->blocks_room, sizeof(*b)))
      return SPU_FLOW_NO;
   flow->blocks    = (struct flow_block*)blocks;
   b               = &flow->blocks[number];
   b->own          = own;
   b->pc           = pc;
   b->leads        = flow->leads_size;
   b->leads_count  = 0;
   b->writes_count = 0;
   b->known        = known;
   for (r = 0; r < SPU_FLOW_REGS; r++)
   {
      const struct spu_flow_value *const v = &own[r];
      uint64_t is = FLOW_OWN | (uint64_t)number << 32 | r;

      if (!(v->flow_flags & ~(uint32_t)SPU_FLOW_NULL) && !v->flow_value && !v->flow_ones && !v->flow_zeroes && !v->flow_instruction
            && v->flow_origin <= SPU_FLOW_LAST)
         is = flow_unknown(v->flow_origin, v->flow_tag);
      if (!(v->flow_flags & SPU_FLOW_NULL))
         b->writes[b->writes_count++] = (uint8_t)r;
      b->is[r]    = is;
      b->end[r]   = is;
      b->begin[r] = flow_unknown(pc, first_tag + r);
   }
   flow->at[pc / 4]  = number;
   flow->blocks_size = number + 1;
   return number;
}

int spu_flow_lead(struct spu_flow *flow, uint32_t block, uint32_t from)
{
   void *leads = flow->leads;
   struct flow_block *b;

   if (block >= flow->blocks_size || !flow_room(&leads, flow->leads_size, &flow->leads_room, sizeof(*flow->leads)))
      return 0;
   flow->leads = (uint32_t*)leads;
   b           = &flow->blocks[block];
   if (!b->leads_count)
      b->leads = flow->leads_size;
   else if (b->leads + b->leads_count != flow->leads_size)
      return 0;
   b->leads_count++;
   flow->leads[flow->leads_size++] = from;
   return 1;
}

/* The value a number is of, without SPU_FLOW_NULL */
static void flow_get(const struct spu_flow *flow, uint64_t is, struct spu_flow_value *to)
{
   const uint32_t low = (uint32_t)is;

   if (is & FLOW_MADE)
      *to = flow->made[low];
   else if (is & FLOW_OWN)
   {
      *to = flow->blocks[(uint32_t)(is >> 32) & 0x3FFFFFFFu].own[low];
      to->flow_flags &= ~(uint32_t)SPU_FLOW_NULL;
   }
   else
   {
      memset(to, 0, sizeof(*to));
      to->flow_tag    = low;
      to->flow_origin = (uint32_t)(is >> 32);
   }
}

/* reg_state_t::operator== */
static int flow_equal(const struct spu_flow_value *a, const struct spu_flow_value *b)
{
   if ((a->flow_flags ^ b->flow_flags) & ~(uint32_t)(SPU_FLOW_NULL | SPU_FLOW_MASK))
      return 0;
   if (a->flow_flags & SPU_FLOW_CONST)
      return a->flow_value == b->flow_value;
   return a->flow_tag == b->flow_tag && a->flow_origin == b->flow_origin && !a->flow_instruction == !b->flow_instruction
      && a->flow_ones == b->flow_ones && a->flow_zeroes == b->flow_zeroes;
}

/* The bits known of it. 0: it is not to be seen as bits */
static int flow_bits(const struct spu_flow_value *v, uint32_t *ones, uint32_t *zeroes)
{
   *ones   = v->flow_flags & SPU_FLOW_CONST ? v->flow_value : v->flow_ones;
   *zeroes = v->flow_flags & SPU_FLOW_CONST ? ~v->flow_value : v->flow_zeroes;
   return (v->flow_flags & (SPU_FLOW_CONST | SPU_FLOW_MASK)) != 0;
}

/* reg_state_t::merge, of two whose numbers differ */
static uint64_t flow_merge(struct spu_flow *flow, uint64_t left, uint64_t right, uint32_t pc)
{
   struct spu_flow_value a, b;
   uint32_t ones[2], zeroes[2], flags;

   if ((left | right) < FLOW_OWN)
      return flow_unknown(pc, ++*flow->tag);
   flow_get(flow, left, &a);
   flow_get(flow, right, &b);
   if (flow_equal(&a, &b))
      return right;
   flags = a.flow_flags | b.flow_flags;
   if ((flags & (SPU_FLOW_CONST | SPU_FLOW_MASK)) == (SPU_FLOW_CONST | SPU_FLOW_MASK)
         && flow_bits(&a, &ones[0], &zeroes[0]) && flow_bits(&b, &ones[1], &zeroes[1])
         && ((ones[0] & ones[1]) | (zeroes[0] & zeroes[1])))
   {
      void *made = flow->made;
      if (!flow_room(&made, flow->made_size, &flow->made_room, sizeof(*flow->made)))
         flow->failed = 1;
      else
      {
         struct spu_flow_value *const v = (struct spu_flow_value*)made + flow->made_size;
         flow->made = (struct spu_flow_value*)made;
         memset(v, 0, sizeof(*v));
         v->flow_flags  = SPU_FLOW_MASK;
         v->flow_tag    = ++*flow->tag;
         v->flow_ones   = ones[0] & ones[1];
         v->flow_zeroes = zeroes[0] & zeroes[1];
         v->flow_origin = pc;
         return FLOW_MADE | flow->made_size++;
      }
   }
   return flow_unknown(pc, ++*flow->tag);
}

static void flow_merge_all(struct spu_flow *flow, uint64_t *to, const uint64_t *left, const uint64_t *right, uint32_t pc)
{
   uint32_t r, k;

   for (r = 0; r < SPU_FLOW_REGS; r += 4)
   {
      if (!((left[r] ^ right[r]) | (left[r + 1] ^ right[r + 1]) | (left[r + 2] ^ right[r + 2]) | (left[r + 3] ^ right[r + 3])))
      {
         if (to != left)
            memcpy(to + r, left + r, 4 * sizeof(*to));
         continue;
      }
      for (k = r; k < r + 4; k++)
         to[k] = left[k] == right[k] ? left[k] : flow_merge(flow, left[k], right[k], pc);
   }
}

/* What a block leaves, of what it begins with. (What it writes is not
 * another value when it is the same as was there) */
static void flow_pass(const struct spu_flow *flow, const struct flow_block *b, const uint64_t *from, uint64_t *to)
{
   uint32_t i;

   memcpy(to, from, sizeof(b->end));
   for (i = 0; i < b->writes_count; i++)
   {
      const uint32_t r  = b->writes[i];
      const uint64_t is = b->is[r];
      if (to[r] == is)
         continue;
      if ((to[r] | is) >= FLOW_OWN)
      {
         struct spu_flow_value was, now;
         flow_get(flow, to[r], &was);
         flow_get(flow, is, &now);
         if (flow_equal(&was, &now))
            continue;
      }
      to[r] = is;
   }
}

/* One block, and on the way whichever can be told for good */
static void flow_solve_one(struct spu_flow *flow, uint32_t block)
{
   uint32_t at = 0, i;

   flow->steps[0].block = block;
   flow->steps[0].done  = 0;
   flow->steps[0].cut   = 0;
   for (;;)
   {
      struct flow_step *const s  = &flow->steps[at];
      struct flow_block *const b = &flow->blocks[s->block];
      const uint32_t *const from = flow->leads + b->leads;
      const int wide             = b->leads_count >= FLOW_WIDE;
      const uint64_t *first = NULL, *in = NULL;
      int all = 1;

      if (s->done < b->leads_count)
      {
         const uint32_t next = from[s->done++];
         uint32_t been = 0;

         if (flow->blocks[next].known)
            continue;
         for (i = 1; i <= at; i++)
            been += flow->steps[i].block == next;
         if (wide || at >= FLOW_DEEP || been >= (at < FLOW_TWICE ? 2u : 1u))
         {
            if (!wide)
               s->cut |= 1u << (s->done - 1);
            continue;
         }
         at++;
         flow->steps[at].block = next;
         flow->steps[at].done  = 0;
         flow->steps[at].cut   = 0;
         flow->steps[at].taken = s->done - 1;
         continue;
      }
      for (i = 0; i < b->leads_count; i++)
      {
         const struct flow_block *const f = &flow->blocks[from[i]];
         const uint64_t *is;
         /* (one not walked is a loop: it brings nothing new) */
         if (wide ? !f->known : s->cut >> i & 1)
         {
            all = 0;
            continue;
         }
         if (!f->known)
            all = 0;
         is = f->known ? f->end : s->left[i];
         if (!first)
            in = first = is;
         else
         {
            flow_merge_all(flow, flow->merged, in, is, b->pc);
            in = flow->merged;
         }
      }
      if (!at || all)
      {
         if (in)
         {
            memcpy(b->begin, in, sizeof(b->begin));
            flow_pass(flow, b, b->begin, b->end);
         }
         b->known = 1;
      }
      else
      {
         uint64_t *const to = flow->steps[at - 1].left[s->taken];
         if (in)
            flow_pass(flow, b, in, to);
         else
            memcpy(to, b->is, sizeof(b->is));
      }
      if (!at--)
         break;
   }
}

int spu_flow_solve(struct spu_flow *flow, uint32_t *tag)
{
   uint32_t i;

   for (i = 0; i < flow->leads_size; i++)
      if ((flow->leads[i] = spu_flow_find(flow, flow->leads[i])) == SPU_FLOW_NO)
         return 0;
   flow->tag = tag;
   for (i = 0; i < flow->blocks_size; i++)
      if (!flow->blocks[i].known)
         flow_solve_one(flow, i);
   return !flow->failed;
}

void spu_flow_begin(const struct spu_flow *flow, uint32_t block, struct spu_flow_value *to)
{
   uint32_t r;
   for (r = 0; r < SPU_FLOW_REGS; r++)
      flow_get(flow, flow->blocks[block].begin[r], &to[r]);
}

int spu_flow_leaves(const struct spu_flow *flow, uint32_t block, uint32_t value, uint32_t mask)
{
   uint32_t r;
   for (r = 0; r < SPU_FLOW_REGS; r++)
   {
      struct spu_flow_value v;
      if (flow->blocks[block].end[r] < FLOW_OWN)
         continue;
      flow_get(flow, flow->blocks[block].end[r], &v);
      if ((v.flow_flags & SPU_FLOW_CONST) && !((v.flow_value ^ value) & mask))
         return 1;
   }
   return 0;
}
