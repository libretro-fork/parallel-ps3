/* The order blocks come in: see cg_ir.h. C89.
 *
 * A loop's blocks one after the other, what is rare after what is not, and
 * the ends of a function last, so that what goes on in between is not in
 * the way of what lives through a loop. A block comes after all that lead
 * to it, but for the ways back and the rare ones, and so after what gives
 * the values it uses. Blocks nothing leads to are left out. */

#include <stdlib.h>
#include <string.h>

#include "cg_ir.h"

#define CGO_BACK  1u         /* flags of a way: back to where a loop begins */
#define CGO_RARE  2u

struct cgo_block
{
   uint32_t blk_to[2];       /* CG_NO: none */
   uint32_t blk_depth;       /* how many loops it is in */
   uint32_t blk_wait;        /* how many are to come before it */
   uint32_t blk_loop;        /* the last loop it was counted for */
   uint32_t blk_at;          /* its new number, CG_NO: none yet */
   uint32_t blk_first;       /* its first way in, in the list of them */
   uint8_t  blk_flags[2];
   uint8_t  blk_state;       /* 0: not seen, 1: on the way, 2: done */
   uint8_t  blk_rare;        /* nothing leads to it but what is rare */
   uint8_t  blk_ready;       /* it is in the list of those that can be next */
   uint8_t  blk_next;        /* which way is to be looked at */
};

/* Of two that can be next, whether a is the better one */
static int cgo_better(const struct cgo_block *a, const struct cgo_block *b, int a_follows, int b_follows)
{
   const int a_end = a->blk_to[0] == CG_NO, b_end = b->blk_to[0] == CG_NO;
   if (a_end != b_end)
      return b_end;
   if (a->blk_depth != b->blk_depth)
      return a->blk_depth > b->blk_depth;
   if (a->blk_rare != b->blk_rare)
      return b->blk_rare;
   return a_follows && !b_follows;
}

int cg_order(struct cg_function *f)
{
   const uint32_t count = f->blocks_size;
   struct cgo_block *blocks;
   uint32_t *order, *stack, *ins_in, *news;
   struct cg_block *placed;
   struct cg_ins *ins;
   uint32_t b, i, k, v, top, size = 0, ready = 0, now, at = 0;
   int same = 1;
   size_t need;

   if (count < 3 && !f->checked)
      return 1;
   need = count * (sizeof(*blocks) + sizeof(*placed) + sizeof(uint32_t) * 4)
      + (size_t)f->ins_size * (sizeof(uint32_t) + sizeof(*ins)) + 64;
   if (need > f->work_room)
   {
      void *more = realloc(f->work, need * 2);
      if (!more)
         return 0;
      f->work      = more;
      f->work_room = need * 2;
   }
   blocks = (struct cgo_block*)f->work;
   ins    = (struct cg_ins*)(blocks + count);
   placed = (struct cg_block*)(ins + f->ins_size);
   order  = (uint32_t*)(placed + count);
   stack  = order + count;
   ins_in = stack + count;      /* two for each block */
   news   = ins_in + count * 2;
   memset(blocks, 0, count * sizeof(*blocks));

   for (b = 0; b < count; b++)
   {
      const struct cg_ins *last = &f->ins[f->blocks[b].block_end - 1];
      blocks[b].blk_to[0] = last->ins_op == CG_BR ? last->ins_a : last->ins_op == CG_CONDBR ? last->ins_b : CG_NO;
      blocks[b].blk_to[1] = last->ins_op == CG_CONDBR ? last->ins_c : CG_NO;
      blocks[b].blk_at    = CG_NO;
      blocks[b].blk_loop  = CG_NO;
      if (last->ins_op == CG_CONDBR)
      {
         blocks[b].blk_flags[0] = last->ins_flags & CG_RARE_B ? CGO_RARE : 0;
         blocks[b].blk_flags[1] = last->ins_flags & CG_RARE_C ? CGO_RARE : 0;
      }
   }

   /* What there is a way to, and which ways are back */
   top      = 0;
   stack[0] = 0;
   blocks[0].blk_state = 1;
   for (;;)
   {
      struct cgo_block *block = &blocks[stack[top]];
      uint32_t to;
      if (block->blk_next == 2 || (to = block->blk_to[block->blk_next]) == CG_NO)
      {
         block->blk_state = 2;
         if (!top--)
            break;
         continue;
      }
      if (blocks[to].blk_state == 1)
         block->blk_flags[block->blk_next] |= CGO_BACK;
      else if (!blocks[to].blk_state)
      {
         blocks[to].blk_state = 1;
         stack[++top]         = to;
      }
      block->blk_next++;
   }

   /* From where each is come to */
   for (i = 0; i < 2; i++)
   {
      if (i)
         for (b = 0, at = 0; b < count; b++)
         {
            const uint32_t many = blocks[b].blk_first;
            blocks[b].blk_first = at;
            at += many;
            order[b] = 0;
         }
      for (b = 0; b < count; b++)
         for (k = 0; k < 2 && blocks[b].blk_state && blocks[b].blk_to[k] != CG_NO; k++)
         {
            const uint32_t to = blocks[b].blk_to[k];
            if (i)
               ins_in[blocks[to].blk_first + order[to]++] = b;
            else
               blocks[to].blk_first++;
         }
   }

   /* All that leads to a way back without the loop's first is in the loop */
   for (b = 0; b < count; b++)
      for (k = 0; k < 2; k++)
      {
         uint32_t head;
         if (!(blocks[b].blk_flags[k] & CGO_BACK))
            continue;
         head = blocks[b].blk_to[k];
         if (blocks[head].blk_loop != head)
         {
            blocks[head].blk_loop = head;
            blocks[head].blk_depth++;
         }
         top = 0;
         if (blocks[b].blk_loop != head)
         {
            blocks[b].blk_loop = head;
            blocks[b].blk_depth++;
            stack[top++] = b;
         }
         while (top)
         {
            now = stack[--top];
            for (i = 0; i < order[now]; i++)
            {
               const uint32_t from = ins_in[blocks[now].blk_first + i];
               if (blocks[from].blk_loop == head)
                  continue;
               blocks[from].blk_loop = head;
               blocks[from].blk_depth++;
               stack[top++] = from;
            }
         }
      }

   for (b = 1; b < count; b++)
   {
      int rare = 1;
      for (i = 0; i < order[b]; i++)
      {
         const struct cgo_block *from = &blocks[ins_in[blocks[b].blk_first + i]];
         for (k = 0; k < 2; k++)
            if (from->blk_to[k] == b && !(from->blk_flags[k] & (CGO_RARE | CGO_BACK)))
               rare = 0;
      }
      blocks[b].blk_rare = (uint8_t)rare;
   }
   for (b = 0; b < count; b++)
      for (k = 0; k < 2 && blocks[b].blk_state && blocks[b].blk_to[k] != CG_NO; k++)
         if (!(blocks[b].blk_flags[k] & CGO_BACK) && !(blocks[b].blk_rare && !blocks[blocks[b].blk_to[k]].blk_rare))
            blocks[blocks[b].blk_to[k]].blk_wait++;

   /* One after the other. (order is used again: all it was for is done) */
   now = 0;
   for (;;)
   {
      uint32_t best = CG_NO, best_at = 0;
      blocks[now].blk_at = size;
      same              &= now == size;
      order[size++]      = now;
      for (k = 0; k < 2 && blocks[now].blk_to[k] != CG_NO; k++)
      {
         struct cgo_block *to = &blocks[blocks[now].blk_to[k]];
         if (!(blocks[now].blk_flags[k] & CGO_BACK) && !(blocks[now].blk_rare && !to->blk_rare))
            to->blk_wait--;
         if (to->blk_at == CG_NO && !to->blk_ready)
         {
            to->blk_ready  = 1;
            stack[ready++] = blocks[now].blk_to[k];
         }
      }
      /* The last to come first; one that waits only when there is no other */
      for (i = ready; i--; )
      {
         const struct cgo_block *block = &blocks[stack[i]];
         int better;
         if (best == CG_NO)
            better = 1;
         else if (!block->blk_wait != !blocks[best].blk_wait)
            better = !block->blk_wait;
         else
            better = cgo_better(block, &blocks[best], blocks[now].blk_to[0] == stack[i] || blocks[now].blk_to[1] == stack[i],
                  blocks[now].blk_to[0] == best || blocks[now].blk_to[1] == best);
         if (better)
         {
            best    = stack[i];
            best_at = i;
         }
      }
      if (best == CG_NO)
         break;
      memmove(stack + best_at, stack + best_at + 1, (--ready - best_at) * sizeof(*stack));
      now = best;
   }
   if (same && size == count && !f->checked)
      return 1;

   /* All of it anew, but for what is nothing */
   memset(news, 0xFF, f->ins_size * sizeof(*news));
   at = 0;
   for (b = 0; b < size; b++)
   {
      const struct cg_block *from = &f->blocks[order[b]];
      placed[b].block_first = at;
      for (v = from->block_first; v < from->block_end; v++)
      {
         if (f->ins[v].ins_op == CG_CONST && f->ins[v].ins_aux == CG_NOTHING)
            continue;
         news[v]   = at;
         ins[at++] = f->ins[v];
      }
      placed[b].block_end = at;
   }
   for (v = 0; v < at; v++)
   {
      struct cg_ins *one = &ins[v];
      const unsigned int values = CG_VALUES(one);
      if (values & 1)
         one->ins_a = news[one->ins_a];
      if (values & 2)
         one->ins_b = news[one->ins_b];
      if (values & 4)
         one->ins_c = news[one->ins_c];
      if (one->ins_op == CG_BR)
         one->ins_a = blocks[one->ins_a].blk_at;
      else if (one->ins_op == CG_CONDBR)
      {
         one->ins_b = blocks[one->ins_b].blk_at;
         one->ins_c = blocks[one->ins_c].blk_at;
      }
      else if (one->ins_op == CG_CALL)
         for (i = 0; i < one->ins_count; i++)
            f->lists[one->ins_c + i] = news[f->lists[one->ins_c + i]];
      else if (one->ins_op == CG_PHI)
      {
         uint32_t *pairs = f->lists + one->ins_c;
         for (i = 0, k = 0; i < one->ins_count; i++)
            if (blocks[pairs[i * 2]].blk_at != CG_NO)
            {
               pairs[k * 2]     = blocks[pairs[i * 2]].blk_at;
               pairs[k * 2 + 1] = news[pairs[i * 2 + 1]];
               k++;
            }
         one->ins_count = k;
      }
   }
   memcpy(f->ins, ins, at * sizeof(*ins));
   memcpy(f->blocks, placed, size * sizeof(*placed));
   f->ins_size    = at;
   f->blocks_size = size;
   return 1;
}
