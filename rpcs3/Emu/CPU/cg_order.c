/* The order blocks come in: see cg_ir.h. C89.
 *
 * A loop's blocks one after the other, what is rare after what is not, and
 * the ends of a function last, so that what goes on in between is not in
 * the way of what lives through a loop. A block comes after all that lead
 * to it, but for the ways back and the rare ones, and so after what gives
 * the values it uses. Blocks nothing leads to are left out.
 *
 * What is the same each time a loop goes around is worked out once, at the
 * end of the last block that is sure to come before it, and what is only
 * asked for after a loop once as well, where that is. */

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
   uint8_t  blk_head;        /* a loop begins here */
};

/* What is moved: the block each value is in, and at the end of a block, in front of
 * what leaves it, those that came to it */
struct cgo_moves
{
   uint32_t *mov_home;
   uint32_t *mov_next;
   uint32_t *mov_first;
   uint32_t *mov_last;
   uint32_t *mov_later;      /* those that came to the start of a block, after its phis */
   uint32_t *mov_mark;       /* the last loop a block was found to be in */
   uint32_t *mov_above;      /* the last block that is sure to come before each */
   uint32_t *mov_number;     /* the later a block is left the lower */
   uint32_t *mov_done;       /* blocks, those first that are left first */
   uint32_t  mov_done_size;
};

static int cgo_can_move(const struct cg_ins *ins)
{
   switch (ins->ins_op)
   {
      case CG_ADD: case CG_SUB: case CG_MUL: case CG_AND: case CG_OR: case CG_XOR:
      case CG_SHL: case CG_LSHR: case CG_ASHR: case CG_ROTL: case CG_UMULH: case CG_ZEXT: case CG_SEXT: case CG_TRUNC:
      case CG_BSWAP: case CG_CTLZ: case CG_SELECT:
      case CG_V1: case CG_V2: case CG_VSHIFT: case CG_VINSERT: case CG_VPART: case CG_VX: case CG_VTABLE:
      case CG_FMA: case CG_VBLEND: case CG_VSHUF:
         return 1;
      case CG_LOAD:
         return !(ins->ins_flags & CG_MEM_VOLATILE);
   }
   /* (a number is better made where it is used, and what is compared next to
    * where that is asked for) */
   return 0;
}

/* v to the end of what came to a block before, from where it was made or came to */
static void cgo_move(const struct cg_function *f, struct cgo_moves *m, uint32_t v, uint32_t to)
{
   const uint32_t home = m->mov_home[v];

   if (v < f->blocks[home].block_first || v >= f->blocks[home].block_end)
   {
      uint32_t prior = CG_NO, at = m->mov_first[home];
      for (; at != v; at = m->mov_next[at])
         prior = at;
      if (prior == CG_NO)
         m->mov_first[home] = m->mov_next[v];
      else
         m->mov_next[prior] = m->mov_next[v];
      if (m->mov_last[home] == v)
         m->mov_last[home] = prior;
   }
   if (m->mov_last[to] == CG_NO)
      m->mov_first[to] = v;
   else
      m->mov_next[m->mov_last[to]] = v;
   m->mov_last[to] = v;
   m->mov_next[v]  = CG_NO;
   m->mov_home[v]  = to;
}

/* Whether v, in the loop at head, can be in front of it, where the numbers it
 * is of then are as well */
static int cgo_same_each_time(const struct cg_function *f, const struct cgo_block *blocks, struct cgo_moves *m,
      uint32_t v, uint32_t head, uint32_t front, unsigned int written)
{
   const struct cg_ins *ins  = &f->ins[v];
   const unsigned int values = CG_VALUES(ins), kind = CG_MEM_KIND(ins->ins_flags);
   uint32_t of[3], i;

   if (!cgo_can_move(ins))
      return 0;
   /* (nothing can have been written there. Memory of kinds 1 and 2 is there
    * to be read; for others the loop has to be sure to get to it) */
   if (ins->ins_op == CG_LOAD && ((written & (1u | 1u << kind)) || (!kind && written)
         || (kind != 1 && kind != 2 && (m->mov_home[v] != head || blocks[front].blk_to[1] != CG_NO))))
      return 0;
   of[0] = ins->ins_a;
   of[1] = ins->ins_b;
   of[2] = ins->ins_c;
   for (i = 0; i < 3; i++)
      if ((values >> i & 1) && m->mov_mark[m->mov_home[of[i]]] == head)
      {
         const int op = f->ins[of[i]].ins_op;
         if (op != CG_CONST && op != CG_VCONST && op != CG_DATA)
            return 0;
      }
   for (i = 0; i < 3; i++)
      if ((values >> i & 1) && m->mov_mark[m->mov_home[of[i]]] == head)
         cgo_move(f, m, of[i], front);
   return 1;
}

/* The loop that begins at head. ways and counts say from where each block is
 * come to */
static void cgo_loop(struct cg_function *f, const struct cgo_block *blocks, struct cgo_moves *m,
      const uint32_t *ways, const uint32_t *counts, uint32_t *stack, uint32_t head)
{
   uint32_t top = 0, i, k, d, front;
   unsigned int written = 0;

   m->mov_mark[head] = head;
   for (i = 0; i < counts[head]; i++)
   {
      const uint32_t from = ways[blocks[head].blk_first + i];
      for (k = 0; k < 2; k++)
         if (blocks[from].blk_to[k] == head && (blocks[from].blk_flags[k] & CGO_BACK) && m->mov_mark[from] != head)
         {
            m->mov_mark[from] = head;
            stack[top++]      = from;
         }
   }
   while (top)
   {
      const uint32_t now = stack[--top];
      for (i = 0; i < counts[now]; i++)
      {
         const uint32_t from = ways[blocks[now].blk_first + i];
         if (m->mov_mark[from] == head)
            continue;
         m->mov_mark[from] = head;
         stack[top++]      = from;
      }
   }
   /* (what can be come to around its first block is no loop) */
   if (!head || m->mov_mark[0] == head)
      return;
   front = m->mov_above[head];
   if (blocks[front].blk_depth >= blocks[head].blk_depth)
      return;

   for (d = 0; d < m->mov_done_size; d++)
   {
      const uint32_t b = m->mov_done[d];
      uint32_t v;
      if (m->mov_mark[b] != head)
         continue;
      for (v = f->blocks[b].block_first; v < f->blocks[b].block_end; v++)
         switch (f->ins[v].ins_op)
         {
            case CG_STORE:
               written |= 1u << CG_MEM_KIND(f->ins[v].ins_flags);
               break;
            case CG_CALL:
            case CG_ATOMIC_OR:
            case CG_FENCE:
               written |= 1u;
               break;
         }
   }

   for (d = m->mov_done_size; d--; )
   {
      const uint32_t b = m->mov_done[d];
      uint32_t v, next;

      if (m->mov_mark[b] != head)
         continue;
      for (v = f->blocks[b].block_first; v < f->blocks[b].block_end; v++)
         if (m->mov_home[v] == b && cgo_same_each_time(f, blocks, m, v, head, front, written))
            cgo_move(f, m, v, front);
      /* (then those that came from loops in this one) */
      for (v = m->mov_first[b]; v != CG_NO; v = next)
      {
         next = m->mov_next[v];
         if (cgo_same_each_time(f, blocks, m, v, head, front, written))
            cgo_move(f, m, v, front);
      }
   }
}

#define CGO_MANY (CG_NO - 1u)

/* users: for each value the one block that asks for it, CG_NO or CGO_MANY */
static void cgo_use(uint32_t *users, uint32_t v, uint32_t block)
{
   users[v] = users[v] == CG_NO || users[v] == block ? block : CGO_MANY;
}

/* What asks for a value is looked at before that, so that it is known where
 * it will be. Then to the start of a block, one in front of the other */
static void cgo_later(struct cg_function *f, const struct cgo_block *blocks, struct cgo_moves *m, uint32_t *users)
{
   uint32_t d, v, i;

   memset(users, 0xFF, f->ins_size * sizeof(*users));
   /* (one that goes around a loop is asked for where that begins) */
   for (d = 0; d < m->mov_done_size; d++)
      for (v = f->blocks[m->mov_done[d]].block_first; v < f->blocks[m->mov_done[d]].block_end; v++)
         if (f->ins[v].ins_op == CG_PHI)
            for (i = 0; i < f->ins[v].ins_count; i++)
               users[f->lists[f->ins[v].ins_c + i * 2 + 1]] = CGO_MANY;
   for (d = 0; d < m->mov_done_size; d++)
   {
      const uint32_t b = m->mov_done[d];
      for (v = f->blocks[b].block_end; v-- > f->blocks[b].block_first; )
      {
         const struct cg_ins *ins = &f->ins[v];
         const unsigned int values = CG_VALUES(ins);
         const uint32_t to = users[v];

         if (m->mov_home[v] == b && to < CGO_MANY && to != b && ins->ins_op != CG_LOAD && cgo_can_move(ins)
               && blocks[to].blk_depth < blocks[b].blk_depth)
         {
            m->mov_home[v]   = to;
            m->mov_next[v]   = m->mov_later[to];
            m->mov_later[to] = v;
         }
         if (values & 1)
            cgo_use(users, ins->ins_a, m->mov_home[v]);
         if (values & 2)
            cgo_use(users, ins->ins_b, m->mov_home[v]);
         if (values & 4)
            cgo_use(users, ins->ins_c, m->mov_home[v]);
         if (ins->ins_op == CG_CALL)
            for (i = 0; i < ins->ins_count; i++)
               cgo_use(users, f->lists[ins->ins_c + i], b);
      }
   }
}

static void cgo_above(const struct cgo_block *blocks, struct cgo_moves *m, const uint32_t *ways, const uint32_t *counts)
{
   uint32_t d, i;
   int again;

   for (d = 0; d < m->mov_done_size; d++)
      m->mov_above[m->mov_done[d]] = CG_NO;
   m->mov_above[0] = 0;
   do
   {
      again = 0;
      for (d = m->mov_done_size - 1; d--; )
      {
         const uint32_t b = m->mov_done[d];
         uint32_t above = CG_NO;
         for (i = 0; i < counts[b]; i++)
         {
            uint32_t from = ways[blocks[b].blk_first + i];
            if (m->mov_above[from] == CG_NO)
               continue;
            if (above == CG_NO)
               above = from;
            while (above != from)
               if (m->mov_number[above] < m->mov_number[from])
                  above = m->mov_above[above];
               else
                  from = m->mov_above[from];
         }
         if (m->mov_above[b] != above)
         {
            m->mov_above[b] = above;
            again           = 1;
         }
      }
   } while (again);
}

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
   struct cgo_moves moves;
   struct cg_block *placed;
   struct cg_ins *ins;
   uint32_t b, i, k, v, top, size = 0, ready = 0, now, at = 0;
   int same = 1, loops = 0;
   size_t need;

   if (count < 3 && !f->checked)
      return 1;
   need = count * (sizeof(*blocks) + sizeof(*placed) + sizeof(uint32_t) * 11)
      + (size_t)f->ins_size * (sizeof(uint32_t) * 3 + sizeof(*ins)) + 64;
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
   moves.mov_home      = news + f->ins_size;
   moves.mov_next      = moves.mov_home + f->ins_size;
   moves.mov_first     = moves.mov_next + f->ins_size;
   moves.mov_last      = moves.mov_first + count;
   moves.mov_mark      = moves.mov_last + count;
   moves.mov_done      = moves.mov_mark + count;
   moves.mov_done_size = 0;
   moves.mov_above     = moves.mov_done + count;
   moves.mov_number    = moves.mov_above + count;
   moves.mov_later     = moves.mov_number + count;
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
         moves.mov_done[moves.mov_done_size++] = stack[top];
         if (!top--)
            break;
         continue;
      }
      if (blocks[to].blk_state == 1)
      {
         block->blk_flags[block->blk_next] |= CGO_BACK;
         loops                              = 1;
      }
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

   for (b = 0; b < moves.mov_done_size; b++)
      moves.mov_number[moves.mov_done[b]] = b;

   /* All that leads to a way back without the loop's first is in the loop,
    * but for what was left later than that: where a loop can be come to at
    * more than one place, those ways lead to where the function begins */
   for (b = 0; b < count; b++)
      for (k = 0; k < 2; k++)
      {
         uint32_t head;
         if (!(blocks[b].blk_flags[k] & CGO_BACK))
            continue;
         head = blocks[b].blk_to[k];
         blocks[head].blk_head = 1;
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
               if (blocks[from].blk_loop == head || moves.mov_number[from] > moves.mov_number[head])
                  continue;
               blocks[from].blk_loop = head;
               blocks[from].blk_depth++;
               stack[top++] = from;
            }
         }
      }

   /* The loops in others first, so that what comes out of one can go on */
   if (loops && f->checked)
   {
      memset(moves.mov_first, 0xFF, count * 3 * sizeof(uint32_t));
      memset(moves.mov_later, 0xFF, count * sizeof(uint32_t));
      for (b = 0; b < count; b++)
         for (v = f->blocks[b].block_first; v < f->blocks[b].block_end; v++)
            moves.mov_home[v] = b;
      cgo_above(blocks, &moves, ins_in, order);
      for (b = 0; b < moves.mov_done_size; b++)
         if (blocks[moves.mov_done[b]].blk_head)
            cgo_loop(f, blocks, &moves, ins_in, order, stack, moves.mov_done[b]);
      cgo_later(f, blocks, &moves, news);
   }
   else
      loops = 0;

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
      uint32_t begins = CG_NO;

      /* (what came to the start of a block is after all of its phis. Where
       * there was one that is a number now, others can follow) */
      if (loops)
         for (v = begins = from->block_first; f->ins[v].ins_op == CG_PHI || f->ins[v].ins_op == CG_CONST; v++)
            if (f->ins[v].ins_op == CG_PHI)
               begins = v + 1;
      placed[b].block_first = at;
      for (v = from->block_first; v < from->block_end; v++)
      {
         if (v == begins)
            for (i = moves.mov_later[order[b]]; i != CG_NO; i = moves.mov_next[i])
            {
               news[i]   = at;
               ins[at++] = f->ins[i];
            }
         if (loops && v == from->block_end - 1)
            for (i = moves.mov_first[order[b]]; i != CG_NO; i = moves.mov_next[i])
            {
               news[i]   = at;
               ins[at++] = f->ins[i];
            }
         if ((f->ins[v].ins_op == CG_CONST && f->ins[v].ins_aux == CG_NOTHING) || (loops && moves.mov_home[v] != order[b]))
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
