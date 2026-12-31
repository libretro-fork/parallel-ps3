/* Functions for the code generator: see cg_ir.h. C89. */

#include <stdlib.h>
#include <string.h>

#include "cg_ir.h"

static int cg_grow(struct cg_function *f, void **data, uint32_t *room, uint32_t need, size_t each)
{
   uint32_t now = *room ? *room : 64;
   void *more;

   if (need <= *room)
      return 1;
   while (now < need && now < 0x40000000u)
      now *= 2;
   more = now < need ? NULL : realloc(*data, now * each);
   if (!more)
   {
      f->failed = 1;
      return 0;
   }
   *data = more;
   *room = now;
   return 1;
}

void cg_init(struct cg_function *f)
{
   memset(f, 0, sizeof(*f));
}

void cg_free(struct cg_function *f)
{
   free(f->ins);
   free(f->blocks);
   free(f->lists);
   free(f->relocs);
   free(f->work);
   cg_init(f);
}

void cg_reset(struct cg_function *f, int convention)
{
   f->ins_size    = 0;
   f->blocks_size = 0;
   f->lists_size  = 0;
   f->relocs_size = 0;
   f->convention  = convention;
   f->failed      = 0;
   f->checked     = 0;
}

uint32_t cg_block_new(struct cg_function *f)
{
   void *data = f->blocks;
   if (!cg_grow(f, &data, &f->blocks_room, f->blocks_size + 1, sizeof(*f->blocks)))
      return 0;
   f->blocks = (struct cg_block*)data;
   f->blocks[f->blocks_size].block_first = 0;
   f->blocks[f->blocks_size].block_end   = 0;
   return f->blocks_size++;
}

void cg_block_begin(struct cg_function *f, uint32_t block)
{
   if (block < f->blocks_size)
      f->blocks[block].block_first = f->ins_size;
}

void cg_block_finish(struct cg_function *f, uint32_t block)
{
   if (block < f->blocks_size)
      f->blocks[block].block_end = f->ins_size;
}

uint32_t cg_add(struct cg_function *f, int op, int type, uint32_t a, uint32_t b, uint32_t c)
{
   struct cg_ins *ins;
   void *data = f->ins;
   if (!cg_grow(f, &data, &f->ins_room, f->ins_size + 1, sizeof(*f->ins)))
      return 0;
   f->ins         = (struct cg_ins*)data;
   ins            = &f->ins[f->ins_size];
   ins->ins_op    = (uint8_t)op;
   ins->ins_type  = (uint8_t)type;
   ins->ins_aux   = 0;
   ins->ins_flags = 0;
   ins->ins_a     = a;
   ins->ins_b     = b;
   ins->ins_c     = c;
   ins->ins_count = 0;
   return f->ins_size++;
}

uint32_t cg_const(struct cg_function *f, int type, uint64_t number)
{
   static const unsigned char bits[] = { 1, 1, 8, 16, 32, 64 };
   if (bits[type] < 64)
      number &= ((uint64_t)1 << bits[type]) - 1;
   return cg_add(f, CG_CONST, type, (uint32_t)number, (uint32_t)(number >> 32), 0);
}

/* count words of the lists, from where */
uint32_t cg_list_room(struct cg_function *f, uint32_t count)
{
   void *data = f->lists;
   const uint32_t at = f->lists_size;
   if (!cg_grow(f, &data, &f->lists_room, at + count, sizeof(*f->lists)))
      return CG_NO;
   f->lists       = (uint32_t*)data;
   f->lists_size += count;
   return at;
}

uint32_t cg_add_aux(struct cg_function *f, int op, int aux, int type, uint32_t a, uint32_t b, uint32_t c)
{
   const uint32_t v = cg_add(f, op, type, a, b, c);
   if (!f->failed)
      f->ins[v].ins_aux = (uint8_t)aux;
   return v;
}

uint32_t cg_vconst(struct cg_function *f, int type, const uint32_t *words)
{
   const uint32_t count = type == CG_F32 ? 1 : type == CG_F64 ? 2 : type == CG_V256 ? 8 : 4;
   const uint32_t list  = cg_list_room(f, 8);
   uint32_t i;
   if (list == CG_NO)
      return 0;
   for (i = 0; i < 8; i++)
      f->lists[list + i] = i < count ? words[i] : 0;
   return cg_add(f, CG_VCONST, type, 0, 0, list);
}

uint32_t cg_vx(struct cg_function *f, int op, int type, uint32_t a, uint32_t b, uint32_t c, uint32_t number)
{
   const uint32_t v = cg_add_aux(f, CG_VX, op, type, a, b, c);
   if (!f->failed)
      f->ins[v].ins_count = number;
   return v;
}

uint32_t cg_vtable(struct cg_function *f, uint32_t a, const uint32_t *words)
{
   const uint32_t list = cg_list_room(f, 32);
   if (list == CG_NO)
      return 0;
   memcpy(f->lists + list, words, 32 * sizeof(*words));
   return cg_add(f, CG_VTABLE, CG_V128, a, 0, list);
}

uint32_t cg_data(struct cg_function *f, const void *bytes, size_t size)
{
   const uint32_t count = (uint32_t)((size + 15) / 16) * 4;
   const uint32_t list  = !size || size > 0x1000000 ? CG_NO : cg_list_room(f, count);
   uint32_t v;
   if (list == CG_NO)
      return 0;
   memset(f->lists + list, 0, count * sizeof(*f->lists));
   memcpy(f->lists + list, bytes, size);
   v = cg_add(f, CG_DATA, CG_I64, 0, 0, list);
   if (!f->failed)
      f->ins[v].ins_count = count;
   return v;
}

uint32_t cg_data_symbols(struct cg_function *f, uint32_t count)
{
   const uint32_t list = !count || count > 0x200000 ? CG_NO : cg_list_room(f, count * 2);
   uint32_t v;
   if (list == CG_NO)
      return 0;
   memset(f->lists + list, 0, count * 2 * sizeof(*f->lists));
   v = cg_add_aux(f, CG_DATA, 1, CG_I64, 0, 0, list);
   if (!f->failed)
      f->ins[v].ins_count = count * 2;
   return v;
}

void cg_data_symbol(struct cg_function *f, uint32_t data, uint32_t at, uint32_t symbol)
{
   if (!f->failed)
      f->lists[f->ins[data].ins_c + at * 2] = symbol;
}

uint32_t cg_vshuf(struct cg_function *f, uint32_t a, uint32_t b, const uint8_t *bytes)
{
   /* The bytes; and what of them is of a, and of b, when they come from both */
   const uint32_t list = cg_list_room(f, 12);
   uint32_t i;
   if (list == CG_NO)
      return 0;
   memset(f->lists + list, 0, 12 * sizeof(*f->lists));
   for (i = 0; i < 16; i++)
   {
      const uint32_t byte = bytes[i], at = i % 4 * 8;
      f->lists[list + i / 4]     |= byte << at;
      f->lists[list + 4 + i / 4] |= (byte < 16 ? byte : CG_ZERO) << at;
      f->lists[list + 8 + i / 4] |= (byte >= 16 && byte < 32 ? byte - 16 : CG_ZERO) << at;
   }
   return cg_add(f, CG_VSHUF, CG_V128, a, b, list);
}

uint32_t cg_call(struct cg_function *f, int type, int convention, unsigned int flags,
      uint32_t symbol, uint32_t address, const uint32_t *args, uint32_t count)
{
   const uint32_t list = cg_list_room(f, count);
   uint32_t v;
   if (list == CG_NO)
      return 0;
   if (count)
      memcpy(f->lists + list, args, count * sizeof(*args));
   v = cg_add(f, CG_CALL, type, symbol, address, list);
   if (!f->failed)
   {
      f->ins[v].ins_aux   = (uint8_t)convention;
      f->ins[v].ins_flags = (uint8_t)flags;
      f->ins[v].ins_count = count;
   }
   return v;
}

uint32_t cg_phi(struct cg_function *f, int type, uint32_t count)
{
   const uint32_t list = cg_list_room(f, count * 2);
   uint32_t v, i;
   if (list == CG_NO)
      return 0;
   for (i = 0; i < count * 2; i++)
      f->lists[list + i] = CG_NO;
   v = cg_add(f, CG_PHI, type, 0, 0, list);
   if (!f->failed)
      f->ins[v].ins_count = count;
   return v;
}

void cg_phi_set(struct cg_function *f, uint32_t phi, uint32_t at, uint32_t block, uint32_t value)
{
   if (f->failed)
      return;
   f->lists[f->ins[phi].ins_c + at * 2]     = block;
   f->lists[f->ins[phi].ins_c + at * 2 + 1] = value;
}

/* By enum cg_op */
const uint8_t cg_value_rows[256] =
{
   0, 0,                                  /* CG_CONST, CG_ARG */
   3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, /* CG_ADD to CG_UMULH */
   1, 1, 1, 1, 1,                         /* CG_ZEXT to CG_CTLZ */
   3, 3, 7,                               /* CG_ICMP, CG_FCMP, CG_SELECT */
   1, 3, 3, 0,                            /* CG_LOAD, CG_STORE, CG_ATOMIC_OR, CG_FENCE */
   8, 0, 0, 1, 8,                         /* CG_CALL, CG_PHI, CG_BR, CG_CONDBR, CG_RET */
   0, 1, 3, 1, 3, 1, 8, 1,                /* CG_VCONST to CG_VTABLE */
   7, 7, 8, 1, 0                          /* CG_FMA to CG_DATA */
};

unsigned int cg_values(const struct cg_ins *ins)
{
   switch (ins->ins_op)
   {
      case CG_VX:
         return 1u | (ins->ins_b == CG_NO ? 0 : 2u) | (ins->ins_c == CG_NO ? 0 : 4u);
      case CG_VSHUF:
         return ins->ins_b == CG_NO ? 1 : 3;
      case CG_RET:
         return ins->ins_a == CG_NO ? 0 : 1;
      case CG_CALL:
         return ins->ins_a == CG_NO ? 2 : 0;
   }
   return cg_value_rows[ins->ins_op];
}

int cg_check(const struct cg_function *f)
{
   uint32_t b, v, i, at = 0;

   if (!f->blocks_size || f->blocks_size > f->ins_size)
      return 0;
   for (b = 0; b < f->blocks_size; b++)
   {
      const struct cg_block *block = &f->blocks[b];
      int phis = 1;

      if (block->block_first != at || block->block_end <= at || block->block_end > f->ins_size)
         return 0;
      at = block->block_end;
      for (v = block->block_first; v < at; v++)
      {
         const struct cg_ins *ins  = &f->ins[v];
         const unsigned int values = CG_VALUES(ins);
         const int      op    = ins->ins_op;
         const int      last  = op == CG_BR || op == CG_CONDBR || op == CG_RET || (op == CG_CALL && (ins->ins_flags & CG_TAIL));
         const uint32_t words = op == CG_CALL ? ins->ins_count : op == CG_PHI ? ins->ins_count * 2 : 0;

         if (last != (v == at - 1))
            return 0;
         /* (between those numbers can be, where there was one) */
         if (op != CG_PHI && op != CG_CONST)
            phis = 0;
         else if (op == CG_PHI && (!phis || !b))
            return 0;
         if ((op == CG_ARG && b) || (op == CG_ROTL && ins->ins_type != CG_I32 && ins->ins_type != CG_I64))
            return 0;
         if (((values & 1) && ins->ins_a >= f->ins_size) || ((values & 2) && ins->ins_b >= f->ins_size)
               || ((values & 4) && ins->ins_c >= f->ins_size))
            return 0;
         if (op == CG_BR && (ins->ins_a >= f->blocks_size || !ins->ins_a))
            return 0;
         if (op == CG_CONDBR && (ins->ins_b >= f->blocks_size || !ins->ins_b || ins->ins_c >= f->blocks_size || !ins->ins_c))
            return 0;
         for (i = 0; i < words; i++)
            if (f->lists[ins->ins_c + i] >= (op == CG_PHI && !(i & 1) ? f->blocks_size : f->ins_size))
               return 0;
      }
   }
   return at == f->ins_size;
}
