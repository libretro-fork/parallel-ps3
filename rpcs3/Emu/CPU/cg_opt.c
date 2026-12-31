/* What is done to a function before it is made machine code: see cg_ir.h.
 * C89.
 *
 * The blocks are gone through down the tree of what leads to what, so that
 * all that is sure to have been before is known, and nothing else: what was
 * worked out already is not again, what is in memory already is not read or
 * written again, what is a number is made one, and a branch that only goes
 * one way is none. Then what nothing asks for is taken out.
 *
 * No value gets a new number here. What is taken out is a CG_NOTHING, which
 * is a number nobody uses: cg_order leaves those out. */

#include <stdlib.h>
#include <string.h>

#include "cg_ir.h"

#define OPT_ROUNDS 3
#define OPT_LINE   5         /* 32 bytes, as much as is read or written at once */
#define OPT_KINDS  4         /* of memory: CG_MEM_KIND */

struct opt_block
{
   uint32_t blk_to[2];       /* CG_NO: none */
   uint32_t blk_first;       /* its first way in, in the list of them */
   uint32_t blk_ways;        /* and how many */
   uint32_t blk_number;      /* the later it is left the lower: 1 and up. 0: nothing leads to it */
   uint32_t blk_above;       /* the last block that is sure to have been before */
   uint32_t blk_below;       /* the first it is that of, */
   uint32_t blk_beside;      /* and the next of the same */
   uint32_t blk_next;        /* of blk_to, or of what is below: to be looked at */
};

/* What is known to be somewhere in memory */
struct opt_memory
{
   int64_t  mem_offset;      /* from mem_base */
   uint32_t mem_base;
   uint32_t mem_size;
   uint32_t mem_value;
   uint32_t mem_next;
   uint32_t mem_time;
   uint32_t mem_store;       /* what wrote it, while nothing can have read it: else CG_NO */
   uint32_t mem_block;
   uint32_t mem_kind;
   uint32_t mem_gone;
};

/* The last time a kind of memory was read, or written, by an address that is
 * not known to be another place; and by one from another base than that */
struct opt_last
{
   uint32_t last_time;
   uint32_t last_base;
   uint32_t last_other;
};

/* All that is as it was when the block is left again */
struct opt_frame
{
   uint32_t        frame_block;
   uint32_t        frame_made;
   uint32_t        frame_memory;
   uint32_t        frame_undo;
   uint32_t        frame_sure;
   struct opt_last frame_written[OPT_KINDS];
};

struct opt
{
   struct cg_function *f;
   struct opt_block   *blocks;
   uint32_t           *ways;       /* the blocks that lead to each */
   uint32_t           *order;      /* blocks, by blk_number from the highest down */
   struct opt_frame   *frames;
   uint32_t           *same;       /* the value each is the same as, or itself */
   uint32_t           *next;       /* the one before with the same place in the table */
   uint32_t           *made;       /* what is in it, in the order it was put there */
   uint32_t           *table;
   struct opt_memory  *memory;
   uint32_t           *lines;      /* the table for that */
   uint32_t           *undo;
   uint32_t           *sure;       /* conditions a branch on the way was on: a value * 2, + 1 where it was so */
   uint8_t            *wanted;
   uint32_t            table_mask;
   uint32_t            lines_mask;
   uint32_t            made_size;
   uint32_t            memory_size;
   uint32_t            undo_size;
   uint32_t            sure_size;
   uint32_t            time;
   uint32_t            block;
   struct opt_last     written[OPT_KINDS];
   struct opt_last     read[OPT_KINDS];
   int                 ways_change;
};

struct opt_place
{
   int64_t  at_offset;
   uint32_t at_base;
   uint32_t at_size;
   uint32_t at_kind;
};

static uint32_t opt_same(const struct opt *o, uint32_t v)
{
   while (o->same[v] != v)
      v = o->same[v];
   return v;
}

static unsigned int opt_bits(int type)
{
   static const unsigned char bits[] = { 0, 1, 8, 16, 32, 64 };
   return type <= CG_I64 ? bits[type] : 0;
}

static uint64_t opt_ones(int type)
{
   const unsigned int bits = opt_bits(type);
   return bits >= 64 ? ~(uint64_t)0 : ((uint64_t)1 << bits) - 1;
}

static uint64_t opt_number(const struct opt *o, uint32_t v)
{
   return o->f->ins[v].ins_a | (uint64_t)o->f->ins[v].ins_b << 32;
}

static int64_t opt_signed(uint64_t n, int type)
{
   const uint64_t sign = (uint64_t)1 << (opt_bits(type) - 1);
   return (int64_t)((n ^ sign) - sign);
}

static int opt_is_number(const struct opt *o, uint32_t v)
{
   return o->f->ins[v].ins_op == CG_CONST;
}

/* v is that number from now on */
static uint32_t opt_put(struct opt *o, uint32_t v, uint64_t number)
{
   struct cg_ins *ins = &o->f->ins[v];
   number        &= opt_ones(ins->ins_type);
   ins->ins_op    = CG_CONST;
   ins->ins_aux   = 0;
   ins->ins_flags = 0;
   ins->ins_a     = (uint32_t)number;
   ins->ins_b     = (uint32_t)(number >> 32);
   ins->ins_c     = 0;
   ins->ins_count = 0;
   return v;
}

/* Nothing is left of v */
static void opt_remove(struct opt *o, uint32_t v)
{
   o->f->ins[v].ins_type = CG_I64;
   opt_put(o, v, 0);
}

/* -- blocks -------------------------------------------------------------- */

/* One place to leave the function from is enough where there is nothing left
 * to be done: all other blocks that do just that are not gone to any more */
static void opt_returns(struct cg_function *f, uint32_t *to)
{
   uint32_t b, k, one = CG_NO, changed = 0;

   for (b = 0; b < f->blocks_size; b++)
   {
      const struct cg_block *block = &f->blocks[b];
      const struct cg_ins *last    = &f->ins[block->block_end - 1];

      to[b] = b;
      if (!b || last->ins_op != CG_RET || last->ins_a != CG_NO)
         continue;
      for (k = block->block_first; k + 1 < block->block_end && f->ins[k].ins_op == CG_CONST; k++)
         ;
      if (k + 1 != block->block_end)
         continue;
      if (one == CG_NO)
         one = b;
      changed |= one != b;
      to[b]    = one;
   }
   /* (and where that is much, giving back all registers, once for all) */
   if (f->convention == CG_CALL_KEEPS && one != CG_NO)
      for (b = 0; b < f->blocks_size; b++)
      {
         struct cg_ins *last = &f->ins[f->blocks[b].block_end - 1];
         if (last->ins_op == CG_RET && last->ins_a == CG_NO && to[b] == b && b != one)
         {
            last->ins_op = CG_BR;
            last->ins_a  = one;
         }
      }
   for (b = 0; changed && b < f->blocks_size; b++)
   {
      struct cg_ins *last = &f->ins[f->blocks[b].block_end - 1];
      if (last->ins_op == CG_BR)
         last->ins_a = to[last->ins_a];
      else if (last->ins_op == CG_CONDBR)
      {
         last->ins_b = to[last->ins_b];
         last->ins_c = to[last->ins_c];
      }
   }
}

static void opt_ways(struct opt *o)
{
   struct cg_function *f   = o->f;
   struct opt_block *all   = o->blocks;
   const uint32_t    count = f->blocks_size;
   uint32_t *stack = o->order, top = 0, left = 0, number = 0, b, k, at = 0;
   int again;

   memset(all, 0, count * sizeof(*all));
   for (b = 0; b < count; b++)
   {
      const struct cg_ins *last = &f->ins[f->blocks[b].block_end - 1];
      all[b].blk_to[0] = last->ins_op == CG_BR ? last->ins_a : last->ins_op == CG_CONDBR ? last->ins_b : CG_NO;
      all[b].blk_to[1] = last->ins_op == CG_CONDBR && last->ins_c != last->ins_b ? last->ins_c : CG_NO;
      all[b].blk_above = all[b].blk_below = all[b].blk_beside = CG_NO;
   }

   /* (the stack grows into the order from the start, and what is left is put
    * there from the end: no block is in both) */
   stack[top++]     = 0;
   all[0].blk_ways  = 1;     /* seen, for now */
   while (top)
   {
      struct opt_block *block = &all[stack[top - 1]];
      const uint32_t to = block->blk_next < 2 ? block->blk_to[block->blk_next] : CG_NO;
      if (to == CG_NO)
      {
         block->blk_number = ++number;
         b = stack[--top];
         stack[count - ++left] = b;
         continue;
      }
      block->blk_next++;
      if (!all[to].blk_ways)
      {
         all[to].blk_ways = 1;
         stack[top++]     = to;
      }
   }
   memmove(stack, stack + count - left, left * sizeof(*stack));
   for (b = left; b < count; b++)
      stack[b] = CG_NO;

   for (b = 0; b < count; b++)
      all[b].blk_ways = 0;
   for (b = 0; b < left; b++)
      for (k = 0; k < 2; k++)
         if (all[stack[b]].blk_to[k] != CG_NO)
            all[all[stack[b]].blk_to[k]].blk_ways++;
   for (b = 0; b < count; b++)
   {
      all[b].blk_first = at;
      at              += all[b].blk_ways;
      all[b].blk_ways  = 0;
      all[b].blk_next  = 0;
   }
   for (b = 0; b < left; b++)
      for (k = 0; k < 2; k++)
         if (all[stack[b]].blk_to[k] != CG_NO)
         {
            struct opt_block *to = &all[all[stack[b]].blk_to[k]];
            o->ways[to->blk_first + to->blk_ways++] = stack[b];
         }

   /* What is above each: where the ways up from all that lead to it meet */
   all[0].blk_above = 0;
   do
   {
      again = 0;
      for (b = 1; b < left; b++)
      {
         struct opt_block *block = &all[stack[b]];
         uint32_t above = CG_NO;
         for (k = 0; k < block->blk_ways; k++)
         {
            uint32_t from = o->ways[block->blk_first + k];
            if (all[from].blk_above == CG_NO)
               continue;
            if (above == CG_NO)
               above = from;
            while (above != from)
            {
               while (all[above].blk_number < all[from].blk_number)
                  above = all[above].blk_above;
               while (all[from].blk_number < all[above].blk_number)
                  from = all[from].blk_above;
            }
         }
         if (block->blk_above != above)
         {
            block->blk_above = above;
            again            = 1;
         }
      }
   } while (again);
   for (b = left; b-- > 1; )
   {
      struct opt_block *above     = &all[all[stack[b]].blk_above];
      all[stack[b]].blk_beside    = above->blk_below;
      above->blk_below            = stack[b];
   }
}

/* -- memory -------------------------------------------------------------- */

static void opt_place(const struct opt *o, uint32_t v, struct opt_place *at)
{
   const struct cg_ins *ins = o->f->ins;
   uint64_t offset = 0;
   uint32_t a      = opt_same(o, ins[v].ins_a);
   static const unsigned char sizes[] = { 0, 1, 1, 2, 4, 8, 4, 8, 16, 32 };

   while (ins[a].ins_op == CG_ADD)
   {
      const uint32_t one = opt_same(o, ins[a].ins_a), other = opt_same(o, ins[a].ins_b);
      if (opt_is_number(o, other))
         a = one;
      else if (opt_is_number(o, one))
      {
         offset += opt_number(o, one);
         a       = other;
         continue;
      }
      else
         break;
      offset += opt_number(o, other);
   }
   if (opt_is_number(o, a))
   {
      offset += opt_number(o, a);
      a       = CG_NO - 1;
   }
   at->at_offset = (int64_t)offset;
   at->at_base   = a;
   at->at_size   = ins[v].ins_op == CG_ATOMIC_OR || ins[v].ins_op == CG_LOAD || ins[v].ins_op == CG_STORE ? sizes[ins[v].ins_type] : 0;
   at->at_kind   = CG_MEM_KIND(ins[v].ins_flags);
}

static uint32_t opt_line(const struct opt *o, uint32_t base, int64_t line)
{
   return (uint32_t)((base * (uint64_t)0x9E3779B1u ^ (uint64_t)line * 0x85EBCA77u) >> 7) & o->lines_mask;
}

static void opt_note(struct opt_last *last, uint32_t base, uint32_t time)
{
   if (last->last_base != base)
   {
      last->last_other = last->last_time;
      last->last_base  = base;
   }
   last->last_time = time;
}

/* Something from base, of a kind, and of all the others when that is not known */
static void opt_note_kind(struct opt_last *last, uint32_t base, uint32_t kind, uint32_t time)
{
   uint32_t i;
   opt_note(&last[0], base, time);
   for (i = 1; i < OPT_KINDS; i++)
      if (!kind || kind == i)
         opt_note(&last[i], base, time);
}

static void opt_note_all(struct opt_last *last, uint32_t time)
{
   uint32_t i;
   for (i = 0; i < OPT_KINDS; i++)
   {
      last[i].last_time  = time;
      last[i].last_other = time;
      last[i].last_base  = CG_NO;
   }
}

/* Whether nothing that could be the same place, from another base, was since */
static int opt_since(const struct opt_last *last, const struct opt_memory *mem)
{
   last += mem->mem_kind;
   return mem->mem_time > (last->last_base == mem->mem_base ? last->last_other : last->last_time);
}

static int opt_meets(const struct opt_memory *mem, const struct opt_place *at)
{
   return mem->mem_base == at->at_base && mem->mem_offset < at->at_offset + (int64_t)at->at_size
      && at->at_offset < mem->mem_offset + (int64_t)mem->mem_size;
}

/* For all that is known of where at is: written, or else only read */
static void opt_touch(struct opt *o, const struct opt_place *at, int written, int plain)
{
   int64_t line       = (at->at_offset - 31) >> OPT_LINE;
   const int64_t last = (at->at_offset + (int64_t)at->at_size - 1) >> OPT_LINE;
   uint32_t m;

   for (; line <= last; line++)
      for (m = o->lines[opt_line(o, at->at_base, line)]; m != CG_NO; m = o->memory[m].mem_next)
      {
         struct opt_memory *mem = &o->memory[m];
         if (mem->mem_gone || mem->mem_offset >> OPT_LINE != line || !opt_meets(mem, at))
            continue;
         if (!written)
         {
            mem->mem_store = CG_NO;
            continue;
         }
         /* What was there is not read any more: it did not have to be written */
         if (plain && mem->mem_store != CG_NO && mem->mem_block == o->block && at->at_offset <= mem->mem_offset
               && at->at_offset + at->at_size >= mem->mem_offset + mem->mem_size && opt_since(o->read, mem))
            opt_remove(o, mem->mem_store);
         mem->mem_gone          = 1;
         o->undo[o->undo_size++] = m;
      }
}

static void opt_know(struct opt *o, const struct opt_place *at, uint32_t value, uint32_t store)
{
   struct opt_memory *mem = &o->memory[o->memory_size];
   uint32_t *line         = &o->lines[opt_line(o, at->at_base, at->at_offset >> OPT_LINE)];

   mem->mem_offset = at->at_offset;
   mem->mem_base   = at->at_base;
   mem->mem_size   = at->at_size;
   mem->mem_kind   = at->at_kind;
   mem->mem_value  = value;
   mem->mem_store  = store;
   mem->mem_block  = o->block;
   mem->mem_time   = ++o->time;
   mem->mem_gone   = 0;
   mem->mem_next   = *line;
   *line           = o->memory_size++;
}

/* What is there, as it was written or read at once, or CG_NO */
static uint32_t opt_known(const struct opt *o, const struct opt_place *at, int less)
{
   uint32_t m = o->lines[opt_line(o, at->at_base, at->at_offset >> OPT_LINE)];
   for (; m != CG_NO; m = o->memory[m].mem_next)
   {
      const struct opt_memory *mem = &o->memory[m];
      if (!mem->mem_gone && mem->mem_base == at->at_base && mem->mem_offset == at->at_offset
            && (mem->mem_size == at->at_size || (less && mem->mem_size > at->at_size)) && opt_since(o->written, mem))
         return m;
   }
   return CG_NO;
}

static uint32_t opt_load(struct opt *o, uint32_t v)
{
   struct cg_ins *ins = &o->f->ins[v];
   struct opt_place at;
   uint32_t m;

   opt_place(o, v, &at);
   if (at.at_base != CG_NO - 1 && o->f->ins[at.at_base].ins_op == CG_DATA)
      /* (nothing writes there) */
      at.at_kind = OPT_KINDS - 1;
   if (ins->ins_flags & CG_MEM_VOLATILE)
   {
      opt_touch(o, &at, 0, 0);
      opt_note_all(o->read, ++o->time);
      return v;
   }
   if ((m = opt_known(o, &at, ins->ins_type <= CG_I64)) != CG_NO)
   {
      const uint32_t value = opt_same(o, o->memory[m].mem_value);
      const int      type  = o->f->ins[value].ins_type;
      int            aux   = -1;

      if (type == ins->ins_type)
         return value;
      if (type <= CG_I64 && ins->ins_type < type)
      {
         ins->ins_op    = CG_TRUNC;
         ins->ins_a     = value;
         ins->ins_flags = 0;
         return v;
      }
      if (type == CG_I64 && ins->ins_type == CG_F64)
         aux = CG_BITS_I64_F64;
      else if (type == CG_F64 && ins->ins_type == CG_I64)
         aux = CG_BITS_F64_I64;
      else if (type == CG_I32 && ins->ins_type == CG_F32)
         aux = CG_BITS_I32_F32;
      else if (type == CG_F32 && ins->ins_type == CG_I32)
         aux = CG_BITS_F32_I32;
      if (aux >= 0)
      {
         ins->ins_op    = CG_V1;
         ins->ins_aux   = (uint8_t)aux;
         ins->ins_a     = value;
         ins->ins_flags = 0;
         return v;
      }
   }
   opt_touch(o, &at, 0, 0);
   opt_note_kind(o->read, at.at_base, at.at_kind, ++o->time);
   opt_know(o, &at, v, CG_NO);
   return v;
}

static void opt_store(struct opt *o, uint32_t v)
{
   struct cg_ins *ins   = &o->f->ins[v];
   const uint32_t value = opt_same(o, ins->ins_b);
   const int      plain = !(ins->ins_flags & CG_MEM_VOLATILE);
   struct opt_place at;
   uint32_t m;

   opt_place(o, v, &at);
   if (plain && (m = opt_known(o, &at, 0)) != CG_NO && opt_same(o, o->memory[m].mem_value) == value)
   {
      /* It is there */
      opt_remove(o, v);
      return;
   }
   opt_touch(o, &at, 1, plain);
   opt_note_kind(o->written, at.at_base, at.at_kind, ++o->time);
   if (plain)
      opt_know(o, &at, value, v);
   else
      opt_note_all(o->read, ++o->time);
}

/* -- values -------------------------------------------------------------- */

static int opt_either_way(const struct cg_ins *ins)
{
   switch (ins->ins_op)
   {
      case CG_ADD: case CG_MUL: case CG_AND: case CG_OR: case CG_XOR: case CG_UMULH:
         return 1;
      case CG_ICMP:
         return ins->ins_aux == CG_EQ || ins->ins_aux == CG_NE;
      case CG_V2:
         return ins->ins_aux <= CG_ADD_64 || ins->ins_aux == CG_MUL_16 || ins->ins_aux == CG_MUL_32
            || ins->ins_aux == CG_AND_X || ins->ins_aux == CG_OR_X || ins->ins_aux == CG_XOR_X
            || (ins->ins_aux >= CG_ADDS_S8 && ins->ins_aux <= CG_ADDS_U16)
            || (ins->ins_aux >= CG_EQ_8 && ins->ins_aux <= CG_EQ_64)
            || (ins->ins_aux >= CG_MIN_S8 && ins->ins_aux <= CG_MAX_U32)
            || (ins->ins_aux >= CG_MADD_S16 && ins->ins_aux <= CG_AVG_U16);
   }
   return 0;
}

static int opt_condition_around(int cond)
{
   /* a and b the other way */
   switch (cond)
   {
      case CG_ULT: return CG_UGT;
      case CG_UGT: return CG_ULT;
      case CG_ULE: return CG_UGE;
      case CG_UGE: return CG_ULE;
      case CG_SLT: return CG_SGT;
      case CG_SGT: return CG_SLT;
      case CG_SLE: return CG_SGE;
      case CG_SGE: return CG_SLE;
   }
   return cond;
}

static int opt_compare(int cond, uint64_t a, uint64_t b, int type)
{
   const int64_t sa = opt_signed(a, type), sb = opt_signed(b, type);
   switch (cond)
   {
      case CG_ULT: return a < b;
      case CG_UGE: return a >= b;
      case CG_EQ:  return a == b;
      case CG_NE:  return a != b;
      case CG_ULE: return a <= b;
      case CG_UGT: return a > b;
      case CG_SLT: return sa < sb;
      case CG_SGE: return sa >= sb;
      case CG_SLE: return sa <= sb;
   }
   return sa > sb;
}

/* Whether all of a vector's words are one number, 0 or all ones */
static int opt_all(const struct opt *o, uint32_t v, uint32_t word)
{
   const struct cg_ins *ins = &o->f->ins[v];
   uint32_t i;
   if (ins->ins_op != CG_VCONST)
      return 0;
   for (i = 0; i < (ins->ins_type == CG_V256 ? 8u : 4u); i++)
      if (o->f->lists[ins->ins_c + i] != word)
         return 0;
   return ins->ins_type >= CG_V128;
}

/* Two numbers, or what is a number whatever a is */
static int opt_fold(struct opt *o, uint32_t v)
{
   const struct cg_ins *ins = &o->f->ins[v];
   const int      type = ins->ins_type, from = o->f->ins[ins->ins_a].ins_type;
   const uint64_t a    = opt_number(o, ins->ins_a), b = opt_number(o, ins->ins_b);
   uint64_t n = 0;

   switch (ins->ins_op)
   {
      case CG_ADD: n = a + b; break;
      case CG_SUB: n = a - b; break;
      case CG_MUL: n = a * b; break;
      case CG_AND: n = a & b; break;
      case CG_OR:  n = a | b; break;
      case CG_XOR: n = a ^ b; break;
      case CG_SHL: case CG_LSHR: case CG_ASHR:
         if (b >= opt_bits(type))
            return 0;
         if (ins->ins_op == CG_SHL)
            n = a << b;
         else if (ins->ins_op == CG_LSHR)
            n = a >> b;
         else
         {
            n = a >> b;
            if (b && opt_signed(a, type) < 0)
               n |= ~(uint64_t)0 << (opt_bits(type) - b);
         }
         break;
      case CG_ROTL:
         n = a << (b & (opt_bits(type) - 1)) | a >> ((0 - b) & (opt_bits(type) - 1));
         break;
      case CG_ICMP:
         n = opt_compare(ins->ins_aux, a, b, from);
         break;
      default:
         return 0;
   }
   opt_put(o, v, n);
   return 1;
}

/* -- vectors that are known ---------------------------------------------- */

static uint32_t opt_lane(const uint32_t *words, uint32_t bits, uint32_t i)
{
   const uint32_t at = i * bits;
   return words[at / 32] >> at % 32 & (bits == 32 ? 0xFFFFFFFFu : (1u << bits) - 1);
}

static int64_t opt_lane_signed(uint32_t n, uint32_t bits)
{
   const int64_t top = (int64_t)1 << (bits - 1);
   return ((int64_t)n ^ top) - top;
}

/* One part of a op b, of whole numbers up to 32 bits. 0: not one of those */
static int opt_lanes(int op, uint32_t bits, uint32_t a, uint32_t b, uint32_t *out)
{
   const int64_t s = opt_lane_signed(a, bits), t = opt_lane_signed(b, bits);

   switch (op)
   {
      case CG_ADD_8: *out = a + b; return 1;
      case CG_SUB_8: *out = a - b; return 1;
      case CG_EQ_8:  *out = a == b ? 0xFFFFFFFFu : 0; return 1;
      case CG_GT_S8: *out = s > t ? 0xFFFFFFFFu : 0; return 1;
      case CG_MIN_S8: *out = s < t ? a : b; return 1;
      case CG_MAX_S8: *out = s > t ? a : b; return 1;
      case CG_MIN_U8: *out = a < b ? a : b; return 1;
      case CG_MAX_U8: *out = a > b ? a : b; return 1;
      default: return 0;
   }
}

static int opt_vector(const struct cg_function *f, const struct cg_ins *ins, uint32_t *out)
{
   /* The first of each three or four that are the same of other widths */
   static const uint8_t rows[] = { CG_ADD_8, CG_SUB_8, CG_EQ_8, CG_GT_S8, CG_MIN_S8, CG_MIN_U8, CG_MAX_S8, CG_MAX_U8 };
   const uint32_t *a = f->lists + f->ins[ins->ins_a].ins_c, *b = NULL, *c = NULL;
   const int aux = ins->ins_aux;
   uint32_t bits, i, k;

   if (ins->ins_op == CG_V2 || ins->ins_op == CG_VBLEND)
      b = f->lists + f->ins[ins->ins_b].ins_c;
   if (ins->ins_op == CG_VBLEND)
      c = f->lists + f->ins[ins->ins_c].ins_c;
   memset(out, 0, 4 * sizeof(*out));

   switch (ins->ins_op)
   {
      case CG_VBLEND:
         if (aux)
            return 0;
         for (i = 0; i < 4; i++)
            out[i] = (a[i] & b[i]) | (~a[i] & c[i]);
         return 1;
      case CG_VSHUF:
         if (ins->ins_b != CG_NO)
         {
            if (f->ins[ins->ins_b].ins_op != CG_VCONST || f->ins[ins->ins_b].ins_type != CG_V128)
               return 0;
            b = f->lists + f->ins[ins->ins_b].ins_c;
         }
         for (i = 0; i < 16; i++)
         {
            const uint32_t from = opt_lane(f->lists + ins->ins_c, 8, i);
            if (from < 16 || (from < 32 && b))
               out[i / 4] |= opt_lane(from < 16 ? a : b, 8, from & 15) << i % 4 * 8;
         }
         return 1;
      case CG_VSHIFT:
         if (aux > CG_SHL_32_ALL)
            return 0;
         bits = aux < CG_LSHR_32_ALL ? 16 : 32;
         for (i = 0; i < 128 / bits; i++)
         {
            uint32_t n = opt_lane(a, bits, i);
            n = aux % 3 == 0 ? n >> ins->ins_b : aux % 3 == 2 ? n << ins->ins_b
               : (uint32_t)(opt_lane_signed(n, bits) >= 0 ? n >> ins->ins_b : ~(~(uint32_t)opt_lane_signed(n, bits) >> ins->ins_b));
            out[i * bits / 32] |= (bits == 32 ? n : n & 0xFFFF) << i * bits % 32;
         }
         return 1;
      case CG_V2:
         for (i = 0; i < 4; i++)
            switch (aux)
            {
               case CG_AND_X:    out[i] = a[i] & b[i]; break;
               case CG_ANDNOT_X: out[i] = ~a[i] & b[i]; break;
               case CG_OR_X:     out[i] = a[i] | b[i]; break;
               case CG_XOR_X:    out[i] = a[i] ^ b[i]; break;
               default: i = 4; break;
            }
         if (i == 4)
            return 1;
         for (k = 0; k < sizeof(rows); k++)
            if (aux >= rows[k] && aux < rows[k] + 3)
            {
               bits = 8u << (aux - rows[k]);
               for (i = 0; i < 128 / bits; i++)
               {
                  uint32_t n = 0;
                  if (!opt_lanes(rows[k], bits, opt_lane(a, bits, i), opt_lane(b, bits, i), &n))
                     return 0;
                  out[i * bits / 32] |= (bits == 32 ? n : n & ((1u << bits) - 1)) << i * bits % 32;
               }
               return 1;
            }
         return 0;
   }
   return 0;
}

int cg_fold_vector(const struct cg_function *f, const struct cg_ins *ins, uint32_t *words)
{
   const unsigned int values = CG_VALUES(ins);
   uint32_t i;

   if (ins->ins_type != CG_V128)
      return 0;
   for (i = 0; i < 3; i++)
      if (values >> i & 1)
      {
         const struct cg_ins *from = &f->ins[i == 0 ? ins->ins_a : i == 1 ? ins->ins_b : ins->ins_c];
         if (from->ins_op != CG_VCONST || from->ins_type != CG_V128)
            return 0;
      }
   return opt_vector(f, ins, words);
}

/* v of what is known is known as well. 0: not that */
static int opt_vector_fold(struct opt *o, uint32_t v)
{
   struct cg_function *f       = o->f;
   struct cg_ins *ins          = &f->ins[v];
   const unsigned int values   = CG_VALUES(ins);
   uint32_t words[4], list, i;

   for (i = 0; i < 3; i++)
      if (values >> i & 1)
      {
         const struct cg_ins *from = &f->ins[i == 0 ? ins->ins_a : i == 1 ? ins->ins_b : ins->ins_c];
         if (from->ins_op != CG_VCONST || from->ins_type != CG_V128)
            return 0;
      }
   if (ins->ins_op == CG_VTEST)
   {
      const uint32_t *a = f->lists + f->ins[ins->ins_a].ins_c, all = ins->ins_aux ? 0xFFFFFFFFu : 0;
      opt_put(o, v, a[0] == all && a[1] == all && a[2] == all && a[3] == all);
      return 1;
   }
   if (ins->ins_op == CG_VPART)
   {
      const uint32_t *a = f->lists + f->ins[ins->ins_a].ins_c, aux = ins->ins_aux;
      uint64_t n;
      if (aux < CG_PART_16)
         n = opt_lane(a, 8, aux);
      else if (aux < CG_PART_32)
         n = opt_lane(a, 16, aux - CG_PART_16);
      else if (aux < CG_PART_64)
         n = a[aux - CG_PART_32];
      else
         n = a[(aux - CG_PART_64) * 2] | (uint64_t)a[(aux - CG_PART_64) * 2 + 1] << 32;
      opt_put(o, v, n);
      return 1;
   }
   if (ins->ins_type != CG_V128 || !opt_vector(f, ins, words) || (list = cg_list_room(f, 8)) == CG_NO)
      return 0;
   memset(f->lists + list, 0, 8 * sizeof(*f->lists));
   memcpy(f->lists + list, words, sizeof(words));
   ins->ins_op    = CG_VCONST;
   ins->ins_aux   = 0;
   ins->ins_a     = ins->ins_b = 0;
   ins->ins_c     = list;
   ins->ins_count = 0;
   return 1;
}

/* A shuffle of shuffles, when all it has comes from one place: of that place
 * itself, or nothing but that when each byte is where it was */
static uint32_t opt_shuffle(struct opt *o, uint32_t v)
{
   struct cg_function *f = o->f;
   struct cg_ins *ins    = &f->ins[v];
   uint32_t bytes[16], from = CG_NO, list, i, same = 1;

   for (i = 0; i < 16; i++)
   {
      uint32_t byte = opt_lane(f->lists + ins->ins_c, 8, i), of = CG_NO, deep;

      for (deep = 0; byte < 32 && deep < 4; deep++)
      {
         const struct cg_ins *at = &f->ins[deep ? of : v];
         if (deep && (at->ins_op != CG_VSHUF || at->ins_type != CG_V128))
            break;
         if (deep)
            byte = opt_lane(f->lists + at->ins_c, 8, byte);
         if (byte >= 32)
            break;
         of    = opt_same(o, byte < 16 ? at->ins_a : at->ins_b);
         byte &= 15;
      }
      bytes[i] = byte;
      if (byte >= 32)
      {
         same &= byte == CG_ANY;
         continue;
      }
      if (from != CG_NO && from != of)
         return v;
      from  = of;
      same &= byte == i;
   }
   if (from == CG_NO || f->ins[from].ins_type != CG_V128)
      return v;
   if (same)
      return from;
   if ((from == ins->ins_a && ins->ins_b == CG_NO) || (list = cg_list_room(f, 12)) == CG_NO)
      return v;
   memset(f->lists + list, 0, 12 * sizeof(*f->lists));
   for (i = 0; i < 16; i++)
   {
      f->lists[list + i / 4]     |= bytes[i] << i % 4 * 8;
      f->lists[list + 4 + i / 4] |= (bytes[i] < 16 ? bytes[i] : CG_ZERO) << i % 4 * 8;
      f->lists[list + 8 + i / 4] |= (uint32_t)CG_ZERO << i % 4 * 8;
   }
   ins->ins_a = from;
   ins->ins_b = CG_NO;
   ins->ins_c = list;
   return v;
}

/* v, the operands of which are as good as they get: v or what it is the same as */
static uint32_t opt_simple(struct opt *o, uint32_t v)
{
   struct cg_ins *all = o->f->ins, *ins = &all[v];
   const uint32_t a = ins->ins_a, b = ins->ins_b;
   int na, nb;
   uint64_t n;

   switch (ins->ins_op)
   {
      case CG_ADD: case CG_SUB: case CG_MUL: case CG_AND: case CG_OR: case CG_XOR:
      case CG_SHL: case CG_LSHR: case CG_ASHR: case CG_ROTL: case CG_ICMP:
         na = opt_is_number(o, a);
         nb = opt_is_number(o, b);
         if (na && nb)
         {
            opt_fold(o, v);
            return v;
         }
         if (na && (ins->ins_op == CG_ICMP || opt_either_way(ins)))
         {
            ins->ins_a = b;
            ins->ins_b = a;
            if (ins->ins_op == CG_ICMP)
               ins->ins_aux = (uint8_t)opt_condition_around(ins->ins_aux);
            return opt_simple(o, v);
         }
         if (a == b)
            switch (ins->ins_op)
            {
               case CG_SUB: case CG_XOR:
                  return opt_put(o, v, 0);
               case CG_AND: case CG_OR:
                  return a;
               case CG_ICMP:
                  return opt_put(o, v, opt_compare(ins->ins_aux, 0, 0, CG_I64));
            }
         if (!nb)
            break;
         n = opt_number(o, b);
         switch (ins->ins_op)
         {
            case CG_ADD: case CG_SUB: case CG_SHL: case CG_LSHR: case CG_ASHR: case CG_ROTL:
               if (!n)
                  return a;
               break;
            case CG_MUL:
               if (!n)
                  return opt_put(o, v, 0);
               if (n == 1)
                  return a;
               break;
            case CG_AND:
               if (!n)
                  return opt_put(o, v, 0);
               if (n == opt_ones(ins->ins_type))
                  return a;
               break;
            case CG_OR:
               if (!n)
                  return a;
               if (n == opt_ones(ins->ins_type))
                  return opt_put(o, v, n);
               break;
            case CG_XOR:
               if (!n)
                  return a;
               /* Turned around, and around again */
               if (all[a].ins_op == CG_XOR && opt_is_number(o, all[a].ins_b) && opt_number(o, all[a].ins_b) == n)
                  return all[a].ins_a;
               break;
            case CG_ICMP:
               /* Of what is true or false: that itself */
               if (all[a].ins_op == CG_ZEXT && all[all[a].ins_a].ins_type == CG_I1 && !n && ins->ins_aux == CG_NE)
                  return all[a].ins_a;
               if (all[a].ins_type == CG_I1 && ((ins->ins_aux == CG_NE && !n) || (ins->ins_aux == CG_EQ && n)))
                  return a;
               break;
         }
         break;
      case CG_ZEXT:
      case CG_SEXT:
      case CG_TRUNC:
      {
         const struct cg_ins *from = &all[a];
         if (opt_is_number(o, a))
            return opt_put(o, v, ins->ins_op == CG_SEXT ? (uint64_t)opt_signed(opt_number(o, a), from->ins_type) : opt_number(o, a));
         if (ins->ins_op == CG_TRUNC && (from->ins_op == CG_ZEXT || from->ins_op == CG_SEXT))
         {
            const int first = all[from->ins_a].ins_type;
            if (first == ins->ins_type)
               return from->ins_a;
            if (first < ins->ins_type)
               ins->ins_op = from->ins_op;
            ins->ins_a = from->ins_a;
         }
         else if (ins->ins_op == from->ins_op)
            ins->ins_a = from->ins_a;
         else if (ins->ins_op == CG_SEXT && from->ins_op == CG_ZEXT)
         {
            ins->ins_op = CG_ZEXT;
            ins->ins_a  = from->ins_a;
         }
         break;
      }
      case CG_BSWAP:
         if (all[a].ins_op == CG_BSWAP)
            return all[a].ins_a;
         break;
      case CG_SELECT:
         if (b == ins->ins_c)
            return b;
         if (opt_is_number(o, a))
            return opt_number(o, a) ? b : ins->ins_c;
         if (ins->ins_type == CG_I1 && opt_is_number(o, b) && opt_is_number(o, ins->ins_c) && opt_number(o, b))
            return a;
         break;
      case CG_VSHUF:
         return ins->ins_type == CG_V128 ? opt_shuffle(o, v) : v;
      case CG_VBLEND:
         if (b == ins->ins_c || opt_all(o, a, ~(uint32_t)0))
            return b;
         if (opt_all(o, a, 0))
            return ins->ins_c;
         break;
      case CG_V1:
         /* Made longer and short again: as it was, also when it is no number */
         if (all[a].ins_op == CG_V1 && all[all[a].ins_a].ins_type == ins->ins_type
               && ((ins->ins_aux == CG_F64_F32 && all[a].ins_aux == CG_F32_F64)
                  || (ins->ins_aux == CG_4F64_4F32 && all[a].ins_aux == CG_4F32_4F64)))
            return all[a].ins_a;
         break;
      case CG_V2:
         if (ins->ins_type != CG_V128 || (ins->ins_aux != CG_AND_X && ins->ins_aux != CG_OR_X && ins->ins_aux != CG_XOR_X))
            break;
         if (all[a].ins_type != CG_V128 || all[b].ins_type != CG_V128)
            break;
         if (a == b && ins->ins_aux != CG_XOR_X)
            return a;
         if (opt_all(o, a, 0))
            return ins->ins_aux == CG_AND_X ? a : b;
         if (opt_all(o, b, 0))
            return ins->ins_aux == CG_AND_X ? b : a;
         if (ins->ins_aux != CG_XOR_X && opt_all(o, a, ~(uint32_t)0))
            return ins->ins_aux == CG_AND_X ? b : a;
         if (ins->ins_aux != CG_XOR_X && opt_all(o, b, ~(uint32_t)0))
            return ins->ins_aux == CG_AND_X ? a : b;
         break;
   }
   return v;
}

/* How many words of its list an instruction is known by, whatever place that
 * has: 0 for one without */
static uint32_t opt_words(const struct cg_ins *ins)
{
   switch (ins->ins_op)
   {
      case CG_VCONST: return 8;
      case CG_VTABLE: return 32;
      case CG_VSHUF:  return 12;
      case CG_DATA:   return ins->ins_count;
   }
   return 0;
}

/* The one before that is the same, or v, which is known from now on */
static uint32_t opt_made(struct opt *o, uint32_t v)
{
   const struct cg_function *f = o->f;
   const struct cg_ins *ins    = &f->ins[v];
   const uint32_t words        = opt_words(ins);
   uint32_t a = ins->ins_a, b = ins->ins_b, c = words ? 0 : ins->ins_c, w, i;
   uint64_t hash;

   if (opt_either_way(ins) && b < a)
   {
      a = b;
      b = ins->ins_a;
   }
   hash = ins->ins_op | ins->ins_type << 8 | (uint32_t)ins->ins_aux << 16;
   hash = (hash ^ a) * 0x9E3779B97F4A7C15u;
   hash = (hash ^ hash >> 29 ^ b) * 0x9E3779B97F4A7C15u;
   hash = (hash ^ hash >> 29 ^ c ^ (uint64_t)ins->ins_count << 32) * 0x9E3779B97F4A7C15u;
   for (i = 0; i < words; i++)
      hash = (hash ^ hash >> 29 ^ f->lists[ins->ins_c + i]) * 0x9E3779B97F4A7C15u;
   hash = hash >> 32 & o->table_mask;

   for (w = o->table[hash]; w != CG_NO; w = o->next[w])
   {
      const struct cg_ins *was = &f->ins[w];
      if (was->ins_op != ins->ins_op || was->ins_type != ins->ins_type || was->ins_aux != ins->ins_aux
            || was->ins_count != ins->ins_count || (!words && was->ins_c != ins->ins_c))
         continue;
      if (!(was->ins_a == ins->ins_a && was->ins_b == ins->ins_b)
            && !(opt_either_way(ins) && was->ins_a == ins->ins_b && was->ins_b == ins->ins_a))
         continue;
      if (words && memcmp(f->lists + was->ins_c, f->lists + ins->ins_c, words * sizeof(*f->lists)))
         continue;
      return w;
   }
   o->next[v]              = o->table[hash];
   o->table[hash]          = v;
   o->made[o->made_size++] = (uint32_t)hash;
   return v;
}

static void opt_phi(struct opt *o, uint32_t v)
{
   struct cg_function *f = o->f;
   const struct cg_ins *ins = &f->ins[v];
   const struct opt_block *block = &o->blocks[o->block];
   uint32_t *pairs = f->lists + ins->ins_c, one = CG_NO, i, k, kept = 0;

   for (i = 0; i < ins->ins_count; i++)
   {
      /* (only from where there is still a way) */
      for (k = 0; k < block->blk_ways && o->ways[block->blk_first + k] != pairs[i * 2]; k++)
         ;
      if (k == block->blk_ways)
         continue;
      pairs[kept * 2]       = pairs[i * 2];
      pairs[kept++ * 2 + 1] = pairs[i * 2 + 1];
   }
   f->ins[v].ins_count = kept;
   for (i = 0; i < kept; i++)
   {
      const uint32_t from = opt_same(o, pairs[i * 2 + 1]);
      if (from == v || from == one)
         continue;
      if (one != CG_NO)
         return;
      one = from;
   }
   if (one != CG_NO && f->ins[one].ins_type == ins->ins_type)
      o->same[v] = one;
}

/* A phi of itself and one other is that, which around a loop can only be seen
 * when what comes back has been looked at: before anything else, and until
 * there is no more to find */
static int opt_phis(struct opt *o)
{
   struct cg_function *f = o->f;
   uint32_t i, v;
   int again, found = 0;

   do
   {
      again = 0;
      for (i = 0; i < f->blocks_size && o->order[i] != CG_NO; i++)
      {
         const struct cg_block *block = &f->blocks[o->order[i]];
         o->block = o->order[i];
         for (v = block->block_first; v < block->block_end; v++)
         {
            if (f->ins[v].ins_op != CG_PHI)
            {
               if (f->ins[v].ins_op == CG_CONST)
                  continue;
               break;
            }
            if (o->same[v] != v)
               continue;
            opt_phi(o, v);
            again |= o->same[v] != v;
         }
      }
      found |= again;
   } while (again);
   return found;
}

/* What a condition is where a branch on the way here was on it, or on the same
 * the other way around: 1, 0, or -1 for not known */
static int opt_sure(const struct opt *o, uint32_t v)
{
   const struct cg_ins *all = o->f->ins, *ins = &all[v];
   uint32_t i, most = o->sure_size < 32 ? o->sure_size : 32;

   for (i = 0; i < most; i++)
   {
      const uint32_t sure = o->sure[o->sure_size - 1 - i], w = sure >> 1;
      if (w == v)
         return (int)(sure & 1);
      if (ins->ins_op == CG_ICMP && all[w].ins_op == CG_ICMP && all[w].ins_a == ins->ins_a && all[w].ins_b == ins->ins_b
            && all[w].ins_aux == (ins->ins_aux ^ 1))
         return !(sure & 1);
   }
   return -1;
}

static void opt_block(struct opt *o, uint32_t b)
{
   struct cg_function *f = o->f;
   const struct opt_block *block = &o->blocks[b];
   uint32_t v, i;

   o->block = b;
   if (block->blk_ways != 1)
      opt_note_all(o->written, ++o->time);
   opt_note_all(o->read, ++o->time);
   if (b && block->blk_ways == 1)
   {
      const struct cg_ins *last = &f->ins[f->blocks[o->ways[block->blk_first]].block_end - 1];
      if (last->ins_op == CG_CONDBR && last->ins_b != last->ins_c)
         o->sure[o->sure_size++] = last->ins_a * 2 + (last->ins_b == b);
   }

   for (v = f->blocks[b].block_first; v < f->blocks[b].block_end; v++)
   {
      struct cg_ins *ins        = &f->ins[v];
      const unsigned int values = CG_VALUES(ins);

      if (values & 1)
         ins->ins_a = opt_same(o, ins->ins_a);
      if (values & 2)
         ins->ins_b = opt_same(o, ins->ins_b);
      if (values & 4)
         ins->ins_c = opt_same(o, ins->ins_c);

      switch (ins->ins_op)
      {
         case CG_ARG:
         case CG_BR:
         case CG_RET:
            break;
         case CG_PHI:
            opt_phi(o, v);
            break;
         case CG_LOAD:
            o->same[v] = opt_load(o, v);
            if (o->same[v] == v && ins->ins_op != CG_LOAD)
               o->same[v] = opt_simple(o, v);
            break;
         case CG_STORE:
            opt_store(o, v);
            break;
         case CG_CALL:
            for (i = 0; i < ins->ins_count; i++)
               f->lists[ins->ins_c + i] = opt_same(o, f->lists[ins->ins_c + i]);
            /* fallthrough */
         case CG_ATOMIC_OR:
         case CG_FENCE:
            opt_note_all(o->written, ++o->time);
            opt_note_all(o->read, o->time);
            break;
         case CG_CONDBR:
         {
            const struct cg_ins *cond = &f->ins[ins->ins_a];
            int is;
            if (cond->ins_op == CG_XOR && opt_is_number(o, cond->ins_b))
            {
               /* (of one bit: turned around) */
               const uint32_t to = ins->ins_b;
               ins->ins_a        = cond->ins_a;
               ins->ins_b        = ins->ins_c;
               ins->ins_c        = to;
               ins->ins_flags    = (uint8_t)((ins->ins_flags & CG_RARE_B ? CG_RARE_C : 0) | (ins->ins_flags & CG_RARE_C ? CG_RARE_B : 0));
            }
            is = opt_is_number(o, ins->ins_a) ? opt_number(o, ins->ins_a) != 0 : ins->ins_b == ins->ins_c ? 1 : opt_sure(o, ins->ins_a);
            if (is >= 0)
            {
               const uint32_t to = is ? ins->ins_b : ins->ins_c;
               if (ins->ins_b != ins->ins_c)
                  o->ways_change = 1;
               ins->ins_op    = CG_BR;
               ins->ins_flags = 0;
               ins->ins_a     = to;
               ins->ins_b     = ins->ins_c = 0;
            }
            break;
         }
         default:
         {
            uint32_t good;
            /* (only of vectors is there more to be known than of numbers) */
            if (values && f->ins[ins->ins_a].ins_op == CG_VCONST && ins->ins_op >= CG_V1)
               opt_vector_fold(o, v);
            good = opt_simple(o, v);
            o->same[v] = good == v ? opt_made(o, v) : good;
            break;
         }
      }
   }
}

static void opt_walk(struct opt *o)
{
   uint32_t top = 0, now = 0, i;

   for (;;)
   {
      struct opt_frame *frame = &o->frames[top];
      struct opt_block *block;

      if (now != CG_NO)
      {
         frame->frame_block  = now;
         frame->frame_made   = o->made_size;
         frame->frame_memory = o->memory_size;
         frame->frame_undo   = o->undo_size;
         frame->frame_sure   = o->sure_size;
         opt_block(o, now);
         memcpy(frame->frame_written, o->written, sizeof(o->written));
         o->blocks[now].blk_next = o->blocks[now].blk_below;
      }
      block = &o->blocks[frame->frame_block];
      if (block->blk_next != CG_NO)
      {
         now             = block->blk_next;
         block->blk_next = o->blocks[now].blk_beside;
         memcpy(o->written, frame->frame_written, sizeof(o->written));
         top++;
         continue;
      }

      /* All that came to be known here is not any more */
      o->sure_size = frame->frame_sure;
      while (o->undo_size > frame->frame_undo)
         o->memory[o->undo[--o->undo_size]].mem_gone = 0;
      while (o->memory_size > frame->frame_memory)
      {
         const struct opt_memory *mem = &o->memory[--o->memory_size];
         o->lines[opt_line(o, mem->mem_base, mem->mem_offset >> OPT_LINE)] = mem->mem_next;
      }
      while (o->made_size > frame->frame_made)
      {
         i           = o->made[--o->made_size];
         o->table[i] = o->next[o->table[i]];
      }
      if (!top--)
         break;
      now = CG_NO;
   }
}

/* Marks what is asked for by what does something, and takes out the rest */
static void opt_dead(struct opt *o)
{
   struct cg_function *f = o->f;
   uint32_t *stack = o->next, size = 0, b, v, i;

   memset(o->wanted, 0, f->ins_size);
   for (b = 0; b < f->blocks_size; b++)
      for (v = f->blocks[b].block_first; o->blocks[b].blk_number && v < f->blocks[b].block_end; v++)
         switch (f->ins[v].ins_op)
         {
            case CG_LOAD:
               if (!(f->ins[v].ins_flags & CG_MEM_VOLATILE))
                  break;
               /* fallthrough */
            case CG_STORE: case CG_ATOMIC_OR: case CG_FENCE: case CG_CALL:
            case CG_BR: case CG_CONDBR: case CG_RET:
               o->wanted[v]  = 1;
               stack[size++] = v;
         }

   while (size)
   {
      struct cg_ins *ins        = &f->ins[stack[--size]];
      const unsigned int values = CG_VALUES(ins);
      const uint32_t step = ins->ins_op == CG_PHI ? 2 : ins->ins_op == CG_CALL ? 1 : 0;
      uint32_t *at[3];
      at[0] = &ins->ins_a;
      at[1] = &ins->ins_b;
      at[2] = &ins->ins_c;
      for (i = 0; i < 3; i++)
         if (values >> i & 1)
         {
            *at[i] = v = opt_same(o, *at[i]);
            if (!o->wanted[v])
            {
               o->wanted[v]  = 1;
               stack[size++] = v;
            }
         }
      for (i = 0; step && i < ins->ins_count; i++)
      {
         uint32_t *one = &f->lists[ins->ins_c + i * step + step - 1];
         *one = v = opt_same(o, *one);
         if (!o->wanted[v])
         {
            o->wanted[v]  = 1;
            stack[size++] = v;
         }
      }
   }

   for (b = 0; b < f->blocks_size; b++)
   {
      const uint32_t end = f->blocks[b].block_end;
      for (v = f->blocks[b].block_first; v < end; v++)
         if (!o->wanted[v] && v + 1 < end)
         {
            opt_remove(o, v);
            f->ins[v].ins_aux = CG_NOTHING;
         }
      if (!o->blocks[b].blk_number)
      {
         /* (nothing leads there, and it leads nowhere now) */
         opt_remove(o, end - 1);
         f->ins[end - 1].ins_op = CG_RET;
         f->ins[end - 1].ins_a  = CG_NO;
      }
   }
}

static void *opt_room(uint8_t **at, size_t size)
{
   void *p = *at;
   *at += (size + 15) & ~(size_t)15;
   return p;
}

int cg_optimize(struct cg_function *f)
{
   const size_t n = f->ins_size, blocks = f->blocks_size;
   size_t accesses = 0, table = 64, lines = 16, need;
   struct opt o;
   uint8_t *at;
   uint32_t v;
   int round;

   if (f->failed || !n || n > 0x1000000 || !cg_check(f))
      return 0;
   for (v = 0; v < n; v++)
      accesses += f->ins[v].ins_op == CG_LOAD || f->ins[v].ins_op == CG_STORE;
   while (table < n)
      table *= 2;
   while (lines < accesses)
      lines *= 2;

   need = blocks * (sizeof(*o.blocks) + sizeof(*o.frames) + sizeof(uint32_t) * 4) + n * (sizeof(uint32_t) * 3 + 1)
      + table * sizeof(uint32_t) + accesses * (sizeof(*o.memory) + sizeof(uint32_t)) + lines * sizeof(uint32_t) + 16 * 17;
   if (need > f->work_room)
   {
      void *more = realloc(f->work, need * 2);
      if (!more)
         return 0;
      f->work      = more;
      f->work_room = need * 2;
   }
   memset(&o, 0, sizeof(o));
   at           = (uint8_t*)f->work;
   o.f          = f;
   o.blocks     = (struct opt_block*)opt_room(&at, blocks * sizeof(*o.blocks));
   o.frames     = (struct opt_frame*)opt_room(&at, blocks * sizeof(*o.frames));
   o.memory     = (struct opt_memory*)opt_room(&at, accesses * sizeof(*o.memory));
   o.ways       = (uint32_t*)opt_room(&at, blocks * 2 * sizeof(uint32_t));
   o.order      = (uint32_t*)opt_room(&at, blocks * sizeof(uint32_t));
   o.sure       = (uint32_t*)opt_room(&at, blocks * sizeof(uint32_t));
   o.same       = (uint32_t*)opt_room(&at, n * sizeof(uint32_t));
   o.next       = (uint32_t*)opt_room(&at, n * sizeof(uint32_t));
   o.made       = (uint32_t*)opt_room(&at, n * sizeof(uint32_t));
   o.table      = (uint32_t*)opt_room(&at, table * sizeof(uint32_t));
   o.lines      = (uint32_t*)opt_room(&at, lines * sizeof(uint32_t));
   o.undo       = (uint32_t*)opt_room(&at, accesses * sizeof(uint32_t));
   o.wanted     = (uint8_t*)opt_room(&at, n);
   o.table_mask = (uint32_t)table - 1;
   o.lines_mask = (uint32_t)lines - 1;
   memset(o.table, 0xFF, table * sizeof(uint32_t));
   memset(o.lines, 0xFF, lines * sizeof(uint32_t));
   for (v = 0; v < n; v++)
      o.same[v] = v;

   opt_returns(f, o.order);
   for (round = 0; round < OPT_ROUNDS; round++)
   {
      o.ways_change = 0;
      opt_ways(&o);
      opt_phis(&o);
      opt_walk(&o);
      /* (what came back around a loop can have turned out to be what it was) */
      if (!opt_phis(&o) && !o.ways_change)
         break;
   }
   if (o.ways_change)
      opt_ways(&o);
   opt_dead(&o);
   f->checked = 1;
   return 1;
}
