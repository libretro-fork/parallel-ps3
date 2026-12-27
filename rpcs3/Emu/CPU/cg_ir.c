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
static uint32_t cg_list(struct cg_function *f, uint32_t count)
{
   void *data = f->lists;
   const uint32_t at = f->lists_size;
   if (!cg_grow(f, &data, &f->lists_room, at + count, sizeof(*f->lists)))
      return CG_NO;
   f->lists       = (uint32_t*)data;
   f->lists_size += count;
   return at;
}

uint32_t cg_call(struct cg_function *f, int type, int convention, unsigned int flags,
      uint32_t symbol, uint32_t address, const uint32_t *args, uint32_t count)
{
   const uint32_t list = cg_list(f, count);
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
   const uint32_t list = cg_list(f, count * 2);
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
