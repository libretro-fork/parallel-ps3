/* SPU code for the code generator: see spu_cg.h. C89.
 *
 * Registers are values: four words, the first of the SPU's the last of the
 * host's. They are stored where the thread has them as they are made, and
 * what of that nobody can see is taken out at the end (scg_stores). */

#include <stdlib.h>
#include <string.h>

#include "spu_cg.h"
#include "spu_delay_loop.h"

#define SCG_THREAD  CG_MEM_KIND_IS(1)
#define SCG_LOCAL   CG_MEM_KIND_IS(2)
#define SCG_LS_SIZE 0x40000u
#define SCG_SETS    5            /* words of a set of registers */
#define SCG_ALL     0xFFu
#define SCG_DMA     0xFEu

/* What a value is, for who can do better knowing it */
enum scg_note_kind
{
   SCG_IS_FREST = 1, SCG_IS_FRSQEST, SCG_IS_RE, SCG_IS_RSQRTE, SCG_IS_FM, SCG_IS_FNMS, SCG_IS_ORX,
   SCG_IS_PLACE,                 /* a shuffle that puts one part: a is how far into a table of them, b their size */
   SCG_IS_NEAR,                  /* 1 / a, b being 1 or the one next to it */
   SCG_IS_AROUND,                /* a phi of block a and register b; c: room for two more after it */
   SCG_IS_WIDE,                  /* the same as doubles: a, and b when a is not all of it */
   SCG_IS_ROTQBYBI, SCG_IS_MPYH, SCG_IS_MPYU, SCG_IS_MPYH_BOTH
};

struct scg_note
{
   uint32_t note_value, note_kind, note_a, note_b, note_c;
};

/* What was done to registers in memory, in its order: a store, a load, or
 * something that looks at all of them (SCG_ALL) or those of a DMA (SCG_DMA) */
struct scg_event
{
   uint32_t ev_ins;
   uint8_t  ev_reg;
   uint8_t  ev_store;
};

struct scg_block
{
   uint32_t blk_addr;
   uint32_t blk_first;           /* blocks of the function: where it begins, */
   uint32_t blk_end;             /* and where it is left */
   uint32_t blk_ways;            /* ways to it filled in */
   struct spu_cg_info blk_info;
   uint32_t blk_regs[SPU_CG_REGS];
   uint32_t blk_phis[SPU_CG_REGS];
};

enum scg_exit_kind { SCG_TO_CHUNK, SCG_TO_CHUNK_SURE, SCG_TO_ANY, SCG_TO_VALUE };

/* A way from one of them to another */
struct scg_way_on
{
   uint32_t way_own, way_to;     /* of those */
   uint32_t way_from;            /* the function's block it is from; CG_NO: blk_end */
};

/* A way out: a block that is made once the one it is left from is done */
struct scg_exit
{
   uint32_t exit_block, exit_kind, exit_to, exit_op;
   uint32_t exit_stack;          /* where the stack is, when it can be a return; or CG_NO */
};

/* What a phi of a block that is come back to is as doubles, made where they
 * are asked for. When what comes in is there as doubles they are a phi too */
struct scg_around
{
   uint32_t ar_value[2];         /* the doubles: these are what is to be changed, or CG_NO */
   uint32_t ar_phi;
};

struct scg_made
{
   struct cg_function made_code;
   uint32_t           made_symbol;
   int                made_inside;
};

/* Where the live registers of a function's blocks are worked out */
struct scg_live
{
   uint32_t live_in[SCG_SETS];
   uint32_t live_first, live_end;     /* events */
};

struct spu_cg
{
   struct cg_function        *f;
   struct cg_object          *object;
   const struct spu_cg_input *in;

   struct scg_made  *made;      uint32_t made_size, made_room, made_ready;
   struct scg_block *blocks;    uint32_t blocks_size, blocks_room;
   struct scg_note  *notes;     uint32_t notes_size, notes_room;
   struct scg_event *events;    uint32_t events_size, events_room;
   struct scg_exit  *exits;     uint32_t exits_size, exits_room;
   struct scg_way_on *ways;     uint32_t ways_size, ways_room;
   struct scg_around *arounds;  uint32_t arounds_size, arounds_room;
   uint32_t         *chunks;    uint32_t chunks_size, chunks_room;
   uint32_t         *work;      uint32_t work_room;
   struct scg_live  *live;      uint32_t live_room;

   uint32_t thread, ls, base;            /* the arguments */
   uint32_t block;                       /* where it goes now */
   uint32_t own;                         /* the SPU's block that is of, in blocks */
   uint32_t chunk;                       /* where the function begins */
   uint32_t pos;                         /* the instruction */
   uint32_t op;
   int      pattern;                     /* what the analyser found there, */
   struct spu_cg_writes writes;          /* and more of that */
   int      ended;
   int      refused;
   uint32_t patches;
   uint32_t hosts;                       /* by bits */
   uint32_t uses_check, uses_table;
   uint32_t symbol_table;                /* goes to the function of this program that is at pc */
   uint32_t symbol_check;
   uint32_t place[SPU_CG_REGS];          /* registers' addresses, made where the function begins */
};

const char *const spu_cg_host_names[SPU_CG_HOST_COUNT] =
{
   "spu_escape", "spu_dispatch", "spu_dispatcher", "spu_exec_check_state", "spu_syscall", "spu_unknown",
   "spu_read_channel", "spu_read_in_mbox", "spu_read_decrementer", "spu_read_decrementer_delay", "spu_read_events",
   "spu_read_channel_count", "spu_get_events", "spu_write_channel", "spu_list_unstall", "spu_exec_mfc_cmd",
   "spu_exec_mfc_cmd_saveable", "spu_memcpy", "get_timebased_time", "spu_check_interrupts",
   "wait_on_spu_channel", "wait_spu_inbox", "spu_putllc16", "fma",
   "spu_segment_base"
};

/* Room for one more, or count of them */
static int scg_room(struct spu_cg *p, void **data, uint32_t *room, uint32_t count, size_t each)
{
   uint32_t more;
   void *fresh;

   if (count <= *room)
      return 1;
   more  = *room ? *room : 64;
   while (more < count)
      more *= 2;
   fresh = realloc(*data, more * each);
   if (!fresh)
   {
      p->refused = 1;
      return 0;
   }
   *data = fresh;
   *room = more;
   return 1;
}

/* ---- whole numbers ---- */

static int scg_type(const struct spu_cg *p, uint32_t v)
{
   return p->f->failed ? CG_I32 : p->f->ins[v].ins_type;
}

static unsigned int scg_width(int type)
{
   static const uint8_t bits[] = { 0, 1, 8, 16, 32, 64 };
   return type <= CG_I64 ? bits[type] : 0;
}

static int scg_known(const struct spu_cg *p, uint32_t v, uint64_t *number)
{
   const struct cg_ins *ins;
   if (p->f->failed)
      return 0;
   ins = &p->f->ins[v];
   if (ins->ins_op != CG_CONST)
      return 0;
   *number = ins->ins_a | (uint64_t)ins->ins_b << 32;
   return 1;
}

static uint32_t scg_num(struct spu_cg *p, int type, uint64_t number)
{
   return cg_const(p->f, type, number);
}

static uint32_t scg_two(struct spu_cg *p, int op, uint32_t a, uint32_t b)
{
   const int type = scg_type(p, a);
   uint64_t x = 0, y = 0;
   const int known_a = scg_known(p, a, &x), known_b = scg_known(p, b, &y);

   if (known_a && known_b)
      switch (op)
      {
         case CG_ADD: return scg_num(p, type, x + y);
         case CG_SUB: return scg_num(p, type, x - y);
         case CG_AND: return scg_num(p, type, x & y);
         case CG_OR:  return scg_num(p, type, x | y);
         case CG_XOR: return scg_num(p, type, x ^ y);
         case CG_SHL:
            if (y < scg_width(type))
               return scg_num(p, type, x << y);
            break;
         case CG_LSHR:
            if (y < scg_width(type))
               return scg_num(p, type, x >> y);
            break;
         default: break;
      }
   else if (known_b && !y && op != CG_AND && op != CG_MUL)
      return a;
   return cg_add(p->f, op, type, a, b, 0);
}

static uint32_t scg_by(struct spu_cg *p, int op, uint32_t a, uint64_t number)
{
   if (!number && op != CG_AND && op != CG_MUL)
      return a;
   return scg_two(p, op, a, scg_num(p, scg_type(p, a), number));
}

static uint32_t scg_not(struct spu_cg *p, uint32_t a)
{
   return scg_by(p, CG_XOR, a, ~(uint64_t)0);
}

static uint32_t scg_zext(struct spu_cg *p, int type, uint32_t a)
{
   uint64_t x;
   if (scg_type(p, a) == type)
      return a;
   return scg_known(p, a, &x) ? scg_num(p, type, x) : cg_add(p->f, CG_ZEXT, type, a, 0, 0);
}

static uint32_t scg_trunc(struct spu_cg *p, int type, uint32_t a)
{
   uint64_t x;
   if (scg_type(p, a) == type)
      return a;
   return scg_known(p, a, &x) ? scg_num(p, type, x) : cg_add(p->f, CG_TRUNC, type, a, 0, 0);
}

static uint32_t scg_compare(struct spu_cg *p, int cond, uint32_t a, uint32_t b)
{
   return cg_add_aux(p->f, CG_ICMP, cond, CG_I1, a, b, 0);
}

static uint32_t scg_compare_to(struct spu_cg *p, int cond, uint32_t a, uint64_t number)
{
   return scg_compare(p, cond, a, scg_num(p, scg_type(p, a), number));
}

static uint32_t scg_select(struct spu_cg *p, uint32_t c, uint32_t a, uint32_t b)
{
   return cg_add(p->f, CG_SELECT, scg_type(p, a), c, a, b);
}

/* ---- memory ---- */

static uint32_t scg_load(struct spu_cg *p, int type, uint32_t from, unsigned int flags)
{
   const uint32_t v = cg_add(p->f, CG_LOAD, type, from, 0, 0);
   if (!p->f->failed)
      p->f->ins[v].ins_flags = (uint8_t)flags;
   return v;
}

static uint32_t scg_store(struct spu_cg *p, uint32_t to, uint32_t value, unsigned int flags)
{
   const uint32_t v = cg_add(p->f, CG_STORE, scg_type(p, value), to, value, 0);
   if (!p->f->failed)
      p->f->ins[v].ins_flags = (uint8_t)flags;
   return v;
}

static uint32_t scg_field(struct spu_cg *p, int field)
{
   return scg_by(p, CG_ADD, p->thread, p->in->at[field]);
}

static uint32_t scg_read(struct spu_cg *p, int type, int field)
{
   return scg_load(p, type, scg_field(p, field), SCG_THREAD);
}

/* The same where somebody else writes it */
static uint32_t scg_read_now(struct spu_cg *p, int type, int field)
{
   return scg_load(p, type, scg_field(p, field), SCG_THREAD | CG_MEM_VOLATILE);
}

static void scg_write(struct spu_cg *p, int field, uint32_t value)
{
   scg_store(p, scg_field(p, field), value, SCG_THREAD);
}

static void scg_write_now(struct spu_cg *p, int field, uint32_t value)
{
   scg_store(p, scg_field(p, field), value, SCG_THREAD | CG_MEM_VOLATILE);
}

/* ---- blocks ---- */

static uint32_t scg_block_new(struct spu_cg *p)
{
   return cg_block_new(p->f);
}

static void scg_begin(struct spu_cg *p, uint32_t block)
{
   p->block = block;
   cg_block_begin(p->f, block);
}

static void scg_finish(struct spu_cg *p)
{
   cg_block_finish(p->f, p->block);
}

static void scg_go(struct spu_cg *p, uint32_t to)
{
   cg_add(p->f, CG_BR, CG_VOID, to, 0, 0);
   scg_finish(p);
}

static void scg_branch(struct spu_cg *p, uint32_t cond, uint32_t yes, uint32_t no, unsigned int rare)
{
   const uint32_t v = cg_add(p->f, CG_CONDBR, CG_VOID, cond, yes, no);
   if (!p->f->failed)
      p->f->ins[v].ins_flags = (uint8_t)rare;
   scg_finish(p);
}

static void scg_return(struct spu_cg *p)
{
   cg_add(p->f, CG_RET, CG_VOID, CG_NO, 0, 0);
   scg_finish(p);
}

static uint32_t scg_symbol(struct spu_cg *p, const char *name, size_t length)
{
   return cg_object_name(p->object, name, length);
}

static uint32_t scg_host(struct spu_cg *p, int host)
{
   p->hosts |= 1u << host;
   return scg_symbol(p, spu_cg_host_names[host], strlen(spu_cg_host_names[host]));
}

static uint32_t scg_call(struct spu_cg *p, int type, int host, uint32_t a, uint32_t b, uint32_t c)
{
   uint32_t args[3], count = 0;
   if (a != CG_NO)
      args[count++] = a;
   if (b != CG_NO)
      args[count++] = b;
   if (c != CG_NO)
      args[count++] = c;
   return cg_call(p->f, type, CG_CALL_C, 0, scg_host(p, host), 0, args, count);
}

/* The last thing the function does: this one, which is called as it is */
static void scg_tail(struct spu_cg *p, uint32_t symbol, uint32_t third)
{
   uint32_t args[3];
   args[0] = p->thread;
   args[1] = p->ls;
   args[2] = third;
   cg_call(p->f, CG_VOID, CG_CALL_GHC, CG_TAIL, symbol, 0, args, 3);
   scg_finish(p);
}

static void scg_tail_to(struct spu_cg *p, uint32_t address, uint32_t third)
{
   uint32_t args[3];
   args[0] = p->thread;
   args[1] = p->ls;
   args[2] = third;
   cg_call(p->f, CG_VOID, CG_CALL_GHC, CG_TAIL, CG_NO, address, args, 3);
   scg_finish(p);
}

/* On to what is there as it runs, by the pc in the thread */
static void scg_tail_dispatch(struct spu_cg *p)
{
   scg_tail(p, scg_host(p, SPU_CG_DISPATCHER), scg_num(p, CG_I64, 0));
}

static void scg_tail_patched(struct spu_cg *p)
{
   char name[128], digits[12];
   size_t at = p->in->name_length, i = sizeof(digits);
   uint32_t n;

   if (p->in->flags & SPU_CG_UNCHECKED)
   {
      /* (what is put there would not find out that it is another) */
      scg_tail_dispatch(p);
      return;
   }
   n = p->patches++;

   if (at > sizeof(name) - 20)
   {
      p->refused = 1;
      at         = 0;
   }
   memcpy(name, p->in->name, at);
   memcpy(name + at, "-pp-", 4);
   do
      digits[--i] = (char)('0' + n % 10);
   while (n /= 10);
   memcpy(name + at + 4, digits + i, sizeof(digits) - i);
   scg_tail(p, scg_symbol(p, name, at + 4 + sizeof(digits) - i), scg_num(p, CG_I32, 0));
}

/* Where an address is that is a symbol's */
static uint32_t scg_symbol_address(struct spu_cg *p, uint32_t symbol)
{
   const uint32_t v = cg_data_symbols(p->f, 1);
   if (!p->f->failed)
      cg_data_symbol(p->f, v, 0, symbol);
   return v;
}

static uint32_t scg_chunk_symbol(struct spu_cg *p, uint32_t addr)
{
   char name[64];
   uint32_t i, symbol;
   const size_t rest = p->in->chunk_name_length;

   for (i = 0; i < p->chunks_size && p->chunks[i] != addr; i++)
      ;
   if (i == p->chunks_size)
   {
      void *data = p->chunks;
      if (!scg_room(p, &data, &p->chunks_room, i + 1, sizeof(*p->chunks)))
         return 0;
      p->chunks                   = (uint32_t*)data;
      p->chunks[p->chunks_size++] = addr;
   }
   if (rest > 32)
   {
      p->refused = 1;
      return 0;
   }
   memcpy(name, "__spu-cx", 8);
   for (i = 0; i < 5; i++)
      name[8 + i] = "0123456789abcdef"[addr >> (16 - i * 4) & 15];
   name[13] = '-';
   memcpy(name + 14, p->in->chunk_name, rest);
   symbol = scg_symbol(p, name, 14 + rest);
   cg_object_inside(p->object, symbol);
   return symbol;
}

/* The pc of the instruction at addr */
static uint32_t scg_pc(struct spu_cg *p, uint32_t addr)
{
   return scg_by(p, CG_ADD, p->base, (uint32_t)(addr - p->in->entry));
}

static void scg_put_pc(struct spu_cg *p, uint32_t addr)
{
   scg_write_now(p, SPU_CG_AT_PC, scg_by(p, CG_AND, scg_pc(p, addr), 0x3FFFC));
}

/* ---- registers ---- */

static int scg_reg_type(uint32_t reg)
{
   return reg < 128 ? CG_V128 : reg == SPU_CG_TAG ? CG_I8 : reg == SPU_CG_SIZE ? CG_I16 : CG_I32;
}

static uint32_t scg_reg_offset(const struct spu_cg *p, uint32_t reg)
{
   const uint32_t *at = p->in->at;
   switch (reg)
   {
      case SPU_CG_EAL:  return at[SPU_CG_AT_MFC_EAL];
      case SPU_CG_LSA:  return at[SPU_CG_AT_MFC_LSA];
      case SPU_CG_TAG:  return at[SPU_CG_AT_MFC_TAG];
      case SPU_CG_SIZE: return at[SPU_CG_AT_MFC_SIZE];
      default:          return at[SPU_CG_AT_GPR] + reg * 16;
   }
}

static uint32_t scg_reg_place(struct spu_cg *p, uint32_t reg)
{
   /* (it was left room for where the function begins, one after the other) */
   const uint32_t number = p->place[0] + reg * 2, v = number + 1;

   if (!p->f->failed && p->f->ins[v].ins_op != CG_ADD)
   {
      struct cg_ins *ins = &p->f->ins[number];
      ins[0].ins_aux = 0;
      ins[0].ins_a   = scg_reg_offset(p, reg);
      ins[1].ins_aux = 0;
      ins[1].ins_op  = CG_ADD;
      ins[1].ins_a   = p->thread;
      ins[1].ins_b   = number;
   }
   return v;
}

static void scg_event(struct spu_cg *p, uint32_t ins, uint32_t reg, int store)
{
   void *data = p->events;
   struct scg_event *ev;
   if (!scg_room(p, &data, &p->events_room, p->events_size + 1, sizeof(*p->events)))
      return;
   p->events    = (struct scg_event*)data;
   ev           = &p->events[p->events_size++];
   ev->ev_ins   = ins;
   ev->ev_reg   = (uint8_t)reg;
   ev->ev_store = (uint8_t)store;
}

static uint32_t scg_reg_load(struct spu_cg *p, uint32_t reg)
{
   const uint32_t v = scg_load(p, scg_reg_type(reg), scg_reg_place(p, reg), SCG_THREAD);
   scg_event(p, v, reg, 0);
   return v;
}

static uint32_t scg_get(struct spu_cg *p, uint32_t reg)
{
   uint32_t *v = &p->blocks[p->own].blk_regs[reg];
   if (*v == CG_NO)
      *v = scg_reg_load(p, reg);
   return *v;
}

static void scg_set(struct spu_cg *p, uint32_t reg, uint32_t value)
{
   const uint32_t v = scg_store(p, scg_reg_place(p, reg), value, SCG_THREAD);
   scg_event(p, v, reg, 1);
   p->blocks[p->own].blk_regs[reg] = value;
}

/* All registers have to be in memory from here on */
static void scg_seen(struct spu_cg *p)
{
   scg_event(p, p->f->ins_size, SCG_ALL, 0);
}

static void scg_remove(struct spu_cg *p, uint32_t v)
{
   struct cg_ins *ins = &p->f->ins[v];
   if (p->f->failed)
      return;
   memset(ins, 0, sizeof(*ins));
   ins->ins_op   = CG_CONST;
   ins->ins_type = CG_I64;
   ins->ins_aux  = CG_NOTHING;
}

/* ---- what is known of a value ---- */

static void scg_note(struct spu_cg *p, uint32_t value, int kind, uint32_t a, uint32_t b, uint32_t c)
{
   void *data = p->notes;
   struct scg_note *note;
   if (!scg_room(p, &data, &p->notes_room, p->notes_size + 1, sizeof(*p->notes)))
      return;
   p->notes         = (struct scg_note*)data;
   note             = &p->notes[p->notes_size++];
   note->note_value = value;
   note->note_kind  = (uint32_t)kind;
   note->note_a     = a;
   note->note_b     = b;
   note->note_c     = c;
}

/* (they are by rising value) */
static const struct scg_note *scg_is(const struct spu_cg *p, uint32_t value, int kind)
{
   uint32_t low = 0, high = p->notes_size;
   while (low < high)
   {
      const uint32_t mid = low + (high - low) / 2;
      if (p->notes[mid].note_value < value)
         low = mid + 1;
      else
         high = mid;
   }
   for (; low < p->notes_size && p->notes[low].note_value == value; low++)
      if (p->notes[low].note_kind == (uint32_t)kind)
         return &p->notes[low];
   return NULL;
}

/* ---- vectors ---- */

static uint32_t scg_vector(struct spu_cg *p, const uint32_t *words)
{
   return cg_vconst(p->f, CG_V128, words);
}

/* The number in each part of that many bits */
static uint32_t scg_each(struct spu_cg *p, uint32_t bits, uint32_t number)
{
   uint32_t words[4], i;
   if (bits < 32)
      number &= (1u << bits) - 1;
   for (; bits < 32; bits *= 2)
      number |= number << bits;
   for (i = 0; i < 4; i++)
      words[i] = number;
   return scg_vector(p, words);
}

static const uint32_t *scg_words(const struct spu_cg *p, uint32_t v)
{
   const struct cg_ins *ins;
   if (p->f->failed)
      return NULL;
   ins = &p->f->ins[v];
   return ins->ins_op == CG_VCONST && ins->ins_type == CG_V128 ? p->f->lists + ins->ins_c : NULL;
}

/* Whether each part of 32 bits of v is that number */
static int scg_is_each(const struct spu_cg *p, uint32_t v, uint32_t number)
{
   const uint32_t *w = scg_words(p, v);
   return w && w[0] == number && w[1] == number && w[2] == number && w[3] == number;
}

static const struct cg_ins *scg_op(const struct spu_cg *p, uint32_t v, int op, int aux)
{
   const struct cg_ins *ins;
   if (p->f->failed)
      return NULL;
   ins = &p->f->ins[v];
   return ins->ins_op == op && (aux < 0 || ins->ins_aux == aux) ? ins : NULL;
}

static uint32_t scg_v(struct spu_cg *p, int op, int aux, uint32_t a, uint32_t b, uint32_t c)
{
   struct cg_ins ins;
   uint32_t words[4];

   memset(&ins, 0, sizeof(ins));
   ins.ins_op   = (uint8_t)op;
   ins.ins_type = CG_V128;
   ins.ins_aux  = (uint8_t)aux;
   ins.ins_a    = a;
   ins.ins_b    = b;
   ins.ins_c    = c;
   if (scg_words(p, a) && cg_fold_vector(p->f, &ins, words))
      return scg_vector(p, words);
   return cg_add_aux(p->f, op, aux, CG_V128, a, b, c);
}

static uint32_t scg_v1(struct spu_cg *p, int op, uint32_t a)
{
   return cg_add_aux(p->f, CG_V1, op, CG_V128, a, 0, 0);
}

static uint32_t scg_shuffle(struct spu_cg *p, uint32_t a, uint32_t b, const uint8_t *bytes);

static uint32_t scg_v2(struct spu_cg *p, int op, uint32_t a, uint32_t b)
{
   uint32_t v, k;

   for (k = 0; k < 2; k++)
   {
      const uint32_t one = k ? b : a, other = k ? a : b;
      switch (op)
      {
         case CG_AND_X:
            if (scg_is_each(p, one, 0xFFFFFFFFu) || scg_is_each(p, other, 0))
               return other;
            break;
         case CG_OR_X: case CG_XOR_X: case CG_ADD_8: case CG_ADD_16: case CG_ADD_32:
            if (scg_is_each(p, one, 0))
               return other;
            break;
         case CG_SUB_8: case CG_SUB_16: case CG_SUB_32:
            if (k && scg_is_each(p, one, 0))
               return other;
            break;
         default: break;
      }
   }
   if (op == CG_BYTES && scg_words(p, b))
   {
      /* Which bytes is known */
      uint8_t bytes[16];
      const uint32_t *w = scg_words(p, b);
      for (k = 0; k < 16; k++)
      {
         v        = w[k / 4] >> k % 4 * 8;
         bytes[k] = (uint8_t)(v & 0x80 ? CG_ZERO : v & 15);
      }
      return scg_shuffle(p, a, CG_NO, bytes);
   }
   return scg_v(p, CG_V2, op, a, b, 0);
}

static uint32_t scg_and(struct spu_cg *p, uint32_t a, uint32_t b)
{
   return scg_v2(p, CG_AND_X, a, b);
}

static uint32_t scg_or(struct spu_cg *p, uint32_t a, uint32_t b)
{
   return scg_v2(p, CG_OR_X, a, b);
}

static uint32_t scg_xor(struct spu_cg *p, uint32_t a, uint32_t b)
{
   return scg_v2(p, CG_XOR_X, a, b);
}

static uint32_t scg_and_each(struct spu_cg *p, uint32_t a, uint32_t bits, uint32_t number)
{
   return scg_and(p, a, scg_each(p, bits, number));
}

/* What b has and a has not */
static uint32_t scg_without(struct spu_cg *p, uint32_t b, uint32_t a)
{
   return scg_v2(p, CG_ANDNOT_X, a, b);
}

static uint32_t scg_vnot(struct spu_cg *p, uint32_t a)
{
   const struct cg_ins *ins = scg_op(p, a, CG_V2, CG_XOR_X);
   if (ins && scg_is_each(p, ins->ins_b, 0xFFFFFFFFu))
      return ins->ins_a;
   return scg_xor(p, a, scg_each(p, 32, 0xFFFFFFFFu));
}

static uint32_t scg_blend(struct spu_cg *p, uint32_t mask, uint32_t yes, uint32_t no)
{
   if (scg_words(p, mask) && scg_words(p, yes) && scg_words(p, no))
      return scg_v(p, CG_VBLEND, 0, mask, yes, no);
   return cg_add(p->f, CG_VBLEND, CG_V128, mask, yes, no);
}

/* For each byte: yes where the highest bit of it in v is set */
static uint32_t scg_blend_sign(struct spu_cg *p, uint32_t v, uint32_t yes, uint32_t no)
{
   if (p->in->has & CG_HAS_AVX)
      return cg_add_aux(p->f, CG_VBLEND, 1, CG_V128, v, yes, no);
   return scg_blend(p, scg_v2(p, CG_GT_S8, scg_each(p, 32, 0), v), yes, no);
}

static uint32_t scg_shuffle(struct spu_cg *p, uint32_t a, uint32_t b, const uint8_t *bytes)
{
   uint8_t own[16];
   uint32_t i, uses = 0, same = 1;

   for (i = 0; i < 16; i++)
   {
      own[i] = bytes[i];
      if (own[i] < 32)
      {
         if (b == a)
            own[i] &= 15;
         uses |= 1u << (own[i] >> 4);
      }
   }
   if (!uses)
      return scg_each(p, 32, 0);
   if (uses == 2)
   {
      a = b;
      for (i = 0; i < 16; i++)
         if (own[i] < 32)
            own[i] &= 15;
   }
   if (uses != 3)
      b = CG_NO;
   for (i = 0; i < 16; i++)
      same &= own[i] == i;
   if (same)
      return a;
   if (scg_words(p, a) && (b == CG_NO || scg_words(p, b)))
   {
      const uint32_t *x = scg_words(p, a), *y = b == CG_NO ? NULL : scg_words(p, b);
      uint32_t words[4];
      memset(words, 0, sizeof(words));
      for (i = 0; i < 16; i++)
         if (own[i] < 32)
            words[i / 4] |= (((own[i] < 16 ? x : y)[(own[i] & 15) / 4] >> (own[i] & 3) * 8) & 0xFF) << i % 4 * 8;
      return scg_vector(p, words);
   }
   return cg_vshuf(p->f, a, b, own);
}

/* Parts of that many bytes, by their numbers in a, then b, then nothing: count of them */
static uint32_t scg_parts(struct spu_cg *p, uint32_t a, uint32_t b, uint32_t each, const uint8_t *parts)
{
   uint8_t bytes[16];
   uint32_t i;
   for (i = 0; i < 16; i++)
   {
      const uint32_t part = parts[i / each];
      bytes[i] = (uint8_t)(part * each >= (b == CG_NO ? 16u : 32u) ? CG_ZERO : part * each + i % each);
   }
   return scg_shuffle(p, a, b, bytes);
}

static const uint8_t scg_reversed[16] = { 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 };

static uint32_t scg_swap(struct spu_cg *p, uint32_t a)
{
   return scg_shuffle(p, a, CG_NO, scg_reversed);
}

/* What v is with its bytes the other way around, when that is there: 0 not */
static int scg_swapped(const struct spu_cg *p, uint32_t v, uint32_t *from)
{
   const struct cg_ins *ins = scg_op(p, v, CG_VSHUF, -1);
   const uint32_t *w;
   if (!ins || ins->ins_b != CG_NO)
      return 0;
   w = p->f->lists + ins->ins_c;
   if (w[0] != 0x0C0D0E0Fu || w[1] != 0x08090A0Bu || w[2] != 0x04050607u || w[3] != 0x00010203u)
      return 0;
   *from = ins->ins_a;
   return 1;
}

/* The preferred part of that many bytes, everywhere */
static uint32_t scg_spread(struct spu_cg *p, uint32_t a, uint32_t each)
{
   uint8_t bytes[16];
   uint32_t i;
   for (i = 0; i < 16; i++)
      bytes[i] = (uint8_t)((each == 8 ? 8 : 12) + i % each);
   return scg_shuffle(p, a, CG_NO, bytes);
}

/* A part, by its number, of that many bits */
static uint32_t scg_part(struct spu_cg *p, uint32_t v, uint32_t bits, uint32_t number)
{
   const uint32_t *w = scg_words(p, v);
   const int type    = bits == 8 ? CG_I8 : bits == 16 ? CG_I16 : bits == 32 ? CG_I32 : CG_I64;
   if (w)
   {
      const uint32_t at = number * bits;
      if (bits == 64)
         return scg_num(p, type, w[number * 2] | (uint64_t)w[number * 2 + 1] << 32);
      return scg_num(p, type, w[at / 32] >> at % 32);
   }
   return cg_add_aux(p->f, CG_VPART, (bits == 8 ? CG_PART_8 : bits == 16 ? CG_PART_16 : bits == 32 ? CG_PART_32 : CG_PART_64) + (int)number, type, v, 0, 0);
}

/* The first word of register reg, a whole number */
static uint32_t scg_word(struct spu_cg *p, uint32_t reg)
{
   return scg_part(p, scg_get(p, reg), 32, 3);
}

/* A register with a in its first word, 0 in the others */
static uint32_t scg_only(struct spu_cg *p, uint32_t a)
{
   uint64_t x;
   if (scg_known(p, a, &x))
   {
      uint32_t words[4];
      words[0] = words[1] = words[2] = 0;
      words[3] = (uint32_t)x;
      return scg_vector(p, words);
   }
   return cg_add_aux(p->f, CG_VSHIFT, CG_SHL_BYTES, CG_V128, scg_v1(p, CG_BITS_I32_F32, a), 12, 0);
}

static uint32_t scg_shift(struct spu_cg *p, int op, uint32_t a, uint32_t n)
{
   return n ? scg_v(p, CG_VSHIFT, op, a, n, 0) : a;
}

/* The shifts of parts of 16 or 32 bits */
enum scg_way { SCG_RIGHT, SCG_SIGNED, SCG_LEFT };

static uint32_t scg_shift_by(struct spu_cg *p, enum scg_way way, uint32_t bits, uint32_t a, uint32_t n)
{
   if (n >= bits)
   {
      if (way != SCG_SIGNED)
         return scg_each(p, 32, 0);
      n = bits - 1;
   }
   return scg_shift(p, (bits == 16 ? CG_LSHR_16_ALL : CG_LSHR_32_ALL) + (int)way, a, n);
}

/* Each part by its own of n, which is less than twice as much as it has: what
 * is beyond that is gone */
static uint32_t scg_shift_each(struct spu_cg *p, enum scg_way way, uint32_t bits, uint32_t a, uint32_t n)
{
   const uint32_t *w = scg_words(p, n);
   const int shift   = bits == 16 ? CG_SHL_16_ALL : CG_SHL_32_ALL;
   uint32_t by, bit;

   if (w && w[0] == w[1] && w[0] == w[2] && w[0] == w[3] && (bits == 32 || (w[0] & 0xFFFF) == w[0] >> 16))
      return scg_shift_by(p, way, bits, a, bits == 16 ? w[0] & 0xFFFF : w[0]);
   if (bits == 32 && (p->in->has & (CG_HAS_AVX2 | CG_HAS_EACH)))
      return cg_add_aux(p->f, CG_V2, way == SCG_LEFT ? CG_SHL_32 : way == SCG_SIGNED ? CG_ASHR_32 : CG_LSHR_32, CG_V128, a, n, 0);
   /* By half of it, by a quarter, down to by 1, wherever n has that bit */
   for (by = bits, bit = bits == 16 ? 4 : 5; by; by /= 2, bit--)
   {
      const uint32_t top = scg_shift(p, shift, n, bits - 1 - bit);
      a = scg_blend(p, scg_shift(p, shift - 1, top, bits - 1), scg_shift_by(p, way, bits, a, by), a);
   }
   return a;
}

static int scg_by_bits(int first, uint32_t bits)
{
   return first + (bits == 8 ? 0 : bits == 16 ? 1 : bits == 32 ? 2 : 3);
}

static uint32_t scg_equal(struct spu_cg *p, uint32_t bits, uint32_t a, uint32_t b)
{
   return scg_v2(p, scg_by_bits(CG_EQ_8, bits), a, b);
}

static uint32_t scg_more(struct spu_cg *p, uint32_t bits, uint32_t a, uint32_t b)
{
   return scg_v2(p, scg_by_bits(CG_GT_S8, bits), a, b);
}

/* a <= b, without a sign */
static uint32_t scg_not_above(struct spu_cg *p, uint32_t bits, uint32_t a, uint32_t b)
{
   return scg_equal(p, bits, scg_v2(p, scg_by_bits(CG_MIN_U8, bits), a, b), a);
}

static uint32_t scg_above(struct spu_cg *p, uint32_t bits, uint32_t a, uint32_t b)
{
   return scg_vnot(p, scg_not_above(p, bits, a, b));
}

/* The same for one number everywhere */
static uint32_t scg_above_number(struct spu_cg *p, uint32_t bits, uint32_t a, uint32_t number)
{
   const uint32_t most = bits == 32 ? 0xFFFFFFFFu : (1u << bits) - 1;
   number &= most;
   if (number == most)
      return scg_each(p, 32, 0);
   return scg_equal(p, bits, scg_v2(p, scg_by_bits(CG_MAX_U8, bits), a, scg_each(p, bits, number + 1)), a);
}

/* How wide the parts are of which v has all bits or none: 0, it is not such */
static uint32_t scg_mask_bits(const struct spu_cg *p, uint32_t v, uint32_t deep)
{
   const struct cg_ins *ins = scg_op(p, v, CG_V2, -1);
   uint32_t a, b;

   if (!ins || deep > 3)
      return 0;
   if (ins->ins_aux >= CG_EQ_8 && ins->ins_aux <= CG_EQ_64)
      return 8u << (ins->ins_aux - CG_EQ_8);
   if (ins->ins_aux >= CG_GT_S8 && ins->ins_aux <= CG_GT_S64)
      return 8u << (ins->ins_aux - CG_GT_S8);
   if (ins->ins_aux >= CG_OGT_4F32 && ins->ins_aux <= CG_UGE_4F32)
      return 32;
   if (ins->ins_aux == CG_XOR_X && scg_is_each(p, ins->ins_b, 0xFFFFFFFFu))
      return scg_mask_bits(p, ins->ins_a, deep + 1);
   if (ins->ins_aux != CG_AND_X && ins->ins_aux != CG_OR_X)
      return 0;
   a = scg_mask_bits(p, ins->ins_a, deep + 1);
   b = a ? scg_mask_bits(p, ins->ins_b, deep + 1) : 0;
   return a && b ? a < b ? a : b : 0;
}

/* Bits of v that are sure to be 0, and to be 1 */
static void scg_bits(const struct spu_cg *p, uint32_t v, uint32_t *zero, uint32_t *one, uint32_t deep)
{
   const uint32_t *w = scg_words(p, v);
   const struct cg_ins *ins;
   uint32_t za[4], oa[4], zb[4], ob[4], i;

   memset(zero, 0, 4 * sizeof(*zero));
   memset(one, 0, 4 * sizeof(*one));
   if (w)
   {
      for (i = 0; i < 4; i++)
      {
         zero[i] = ~w[i];
         one[i]  = w[i];
      }
      return;
   }
   if (p->f->failed || deep > 5)
      return;
   ins = &p->f->ins[v];
   switch (ins->ins_op)
   {
      case CG_V2:
         if (ins->ins_aux != CG_AND_X && ins->ins_aux != CG_OR_X && ins->ins_aux != CG_XOR_X && ins->ins_aux != CG_ANDNOT_X)
            return;
         scg_bits(p, ins->ins_a, za, oa, deep + 1);
         scg_bits(p, ins->ins_b, zb, ob, deep + 1);
         for (i = 0; i < 4; i++)
            switch (ins->ins_aux)
            {
               case CG_AND_X:    zero[i] = za[i] | zb[i]; one[i] = oa[i] & ob[i]; break;
               case CG_ANDNOT_X: zero[i] = oa[i] | zb[i]; one[i] = za[i] & ob[i]; break;
               case CG_OR_X:     zero[i] = za[i] & zb[i]; one[i] = oa[i] | ob[i]; break;
               default:          zero[i] = (za[i] & zb[i]) | (oa[i] & ob[i]);
                                 one[i]  = (za[i] & ob[i]) | (oa[i] & zb[i]); break;
            }
         return;
      case CG_VBLEND:
         scg_bits(p, ins->ins_b, za, oa, deep + 1);
         scg_bits(p, ins->ins_c, zb, ob, deep + 1);
         for (i = 0; i < 4; i++)
         {
            zero[i] = za[i] & zb[i];
            one[i]  = oa[i] & ob[i];
         }
         return;
      case CG_VSHIFT:
         if (ins->ins_aux > CG_SHL_32_ALL)
            return;
         scg_bits(p, ins->ins_a, za, oa, deep + 1);
         for (i = 0; i < 4; i++)
         {
            const uint32_t n = ins->ins_b, all = ins->ins_aux < CG_LSHR_32_ALL ? 0xFFFFu : 0xFFFFFFFFu;
            uint32_t in = all >> n, twice = all == 0xFFFFu ? 0x10001u : 1u;
            if (ins->ins_aux % 3 == 2)
            {
               in      = (all << n & all) * twice;
               zero[i] = (za[i] << n & in) | ~in;
               one[i]  = oa[i] << n & in;
            }
            else
            {
               in     *= twice;
               zero[i] = (za[i] >> n & in) | (ins->ins_aux % 3 ? 0 : ~in);
               one[i]  = oa[i] >> n & in;
            }
         }
         return;
      case CG_VSHUF:
         scg_bits(p, ins->ins_a, za, oa, deep + 1);
         memset(zb, 0, sizeof(zb));
         memset(ob, 0, sizeof(ob));
         if (ins->ins_b != CG_NO)
            scg_bits(p, ins->ins_b, zb, ob, deep + 1);
         for (i = 0; i < 16; i++)
         {
            const uint32_t byte = p->f->lists[ins->ins_c + i / 4] >> i % 4 * 8 & 0xFF;
            const uint32_t *z = byte < 16 ? za : zb, *o = byte < 16 ? oa : ob;
            if (byte == CG_ZERO)
               zero[i / 4] |= 0xFFu << i % 4 * 8;
            if (byte >= 32)
               continue;
            zero[i / 4] |= (z[(byte & 15) / 4] >> (byte & 3) * 8 & 0xFF) << i % 4 * 8;
            one[i / 4]  |= (o[(byte & 15) / 4] >> (byte & 3) * 8 & 0xFF) << i % 4 * 8;
         }
         return;
      default: return;
   }
}

/* The same for every byte of it alike */
static void scg_byte_bits(const struct spu_cg *p, uint32_t v, uint32_t *zero, uint32_t *one)
{
   uint32_t z[4], o[4], i;
   scg_bits(p, v, z, o, 0);
   *zero = *one = 0xFF;
   for (i = 0; i < 16; i++)
   {
      *zero &= z[i / 4] >> i % 4 * 8;
      *one  &= o[i / 4] >> i % 4 * 8;
   }
}

/* What a number of v can be */
#define SCG_NAN   1u
#define SCG_INF   2u
#define SCG_MINUS_INF 4u
#define SCG_NONE  8u          /* 0, or too close to it */
#define SCG_OTHER 16u
#define SCG_ANY   31u

static unsigned int scg_can(const struct spu_cg *p, uint32_t v, uint32_t deep)
{
   const uint32_t *w = scg_words(p, v);
   const struct cg_ins *ins;
   unsigned int a, b;
   uint32_t i;

   if (w)
   {
      for (a = 0, i = 0; i < 4; i++)
      {
         const uint32_t n = w[i] & 0x7FFFFFFFu;
         a |= n > 0x7F800000u ? SCG_NAN : n == 0x7F800000u ? w[i] >> 31 ? SCG_MINUS_INF : SCG_INF : n < 0x800000u ? SCG_NONE : SCG_OTHER;
      }
      return a;
   }
   if (p->f->failed)
      return SCG_ANY;
   ins = &p->f->ins[v];
   if (ins->ins_op == CG_V2 && ins->ins_aux == CG_OR_X)
   {
      /* An exponent put in: as numbers are made out of whole ones */
      uint32_t zero[4], one[4];
      scg_bits(p, v, zero, one, 2);
      for (a = SCG_OTHER, i = 0; i < 4; i++)
      {
         if (!(zero[i] & 0x7F800000u))
            return SCG_ANY;
         if (!(one[i] & 0x7F800000u))
            a |= SCG_NONE;
      }
      return a;
   }
   if (deep > 3)
      return SCG_ANY;
   if (ins->ins_op == CG_V1 && ins->ins_aux == CG_4I32_4F32)
      return SCG_NONE | SCG_OTHER;
   if (ins->ins_op == CG_VX && ins->ins_aux == CG_VX_4U32_4F32)
      return SCG_NONE | SCG_OTHER;
   if (ins->ins_op == CG_VBLEND && !ins->ins_aux)
      return scg_can(p, ins->ins_b, deep + 1) | scg_can(p, ins->ins_c, deep + 1);
   if (ins->ins_op == CG_VSHUF && ins->ins_b == CG_NO)
   {
      for (a = 0, i = 0; i < 4; i++)
      {
         const uint32_t from = p->f->lists[ins->ins_c + i];
         if (from == 0x80808080u)
            a |= SCG_NONE;
         else if ((from & 0xF0F0F0F3u) || from != ((from & 0xFF) * 0x01010101u + 0x03020100u))
            return SCG_ANY;
      }
      return a | scg_can(p, ins->ins_a, deep + 1);
   }
   if (ins->ins_op != CG_V2)
      return SCG_ANY;
   switch (ins->ins_aux)
   {
      case CG_FMUL_4F32:
         a = scg_can(p, ins->ins_a, deep + 1);
         b = scg_can(p, ins->ins_b, deep + 1);
         i = (a | b) & SCG_NAN;
         if (((a & (SCG_INF | SCG_MINUS_INF)) && (b & SCG_NONE)) || ((b & (SCG_INF | SCG_MINUS_INF)) && (a & SCG_NONE)))
            i = SCG_NAN;
         return i | SCG_INF | (ins->ins_a == ins->ins_b ? 0 : SCG_MINUS_INF) | SCG_NONE | SCG_OTHER;
      case CG_FADD_4F32: case CG_FSUB_4F32:
         a = scg_can(p, ins->ins_a, deep + 1);
         b = scg_can(p, ins->ins_b, deep + 1);
         i = (a | b) & SCG_NAN;
         if ((a & (SCG_INF | SCG_MINUS_INF)) && (b & (SCG_INF | SCG_MINUS_INF)))
            i = SCG_NAN;
         return i | SCG_INF | SCG_MINUS_INF | SCG_NONE | SCG_OTHER;
      case CG_AND_X:
         if (!scg_is_each(p, ins->ins_b, 0x7FFFFFFFu))
            return SCG_ANY;
         a = scg_can(p, ins->ins_a, deep + 1);
         return (a & ~SCG_MINUS_INF) | (a & SCG_MINUS_INF ? SCG_INF : 0);
      case CG_XOR_X:
         if (!scg_is_each(p, ins->ins_b, 0x80000000u))
            return SCG_ANY;
         a = scg_can(p, ins->ins_a, deep + 1);
         return (a & ~(SCG_INF | SCG_MINUS_INF)) | (a & SCG_INF ? SCG_MINUS_INF : 0) | (a & SCG_MINUS_INF ? SCG_INF : 0);
      default: return SCG_ANY;
   }
}

/* ---- single precision ---- */

#define SCG_SMAX 0x7F7FFFFFu

static uint32_t scg_clamp(struct spu_cg *p, uint32_t v, unsigned int can)
{
   const int none = !(can & SCG_NAN);

   /* (when all of it is not needed two others are as good) */
   if ((p->in->flags & SPU_CG_AVX512) && !(none && (!(can & SCG_INF) || !(can & SCG_MINUS_INF))))
      return cg_vx(p->f, CG_VX_RANGE_4F32, CG_V128, v, scg_each(p, 32, SCG_SMAX), CG_NO, 2);
   if (can & (SCG_NAN | SCG_MINUS_INF))
      v = scg_v2(p, CG_MIN_U32, v, scg_each(p, 32, 0x80000000u | SCG_SMAX));
   if (can & (SCG_NAN | SCG_INF))
      v = scg_v2(p, CG_MIN_S32, v, scg_each(p, 32, SCG_SMAX));
   return v;
}

/* a * b + c, rounded once */
static uint32_t scg_fma(struct spu_cg *p, uint32_t a, uint32_t b, uint32_t c, unsigned int can_a, unsigned int can_b)
{
   static const uint8_t upper[16] = { 8, 9, 10, 11, 12, 13, 14, 15, CG_ANY, CG_ANY, CG_ANY, CG_ANY, CG_ANY, CG_ANY, CG_ANY, CG_ANY };
   static const uint8_t join[16]  = { 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23 };
   uint32_t half[2], i;

   if (scg_can(p, c, 2) == SCG_NONE)
      return scg_v2(p, CG_FMUL_4F32, a, b);
   if (can_a == SCG_NONE || can_b == SCG_NONE)
      return c;
   if (p->in->flags & SPU_CG_FMA)
      return cg_add_aux(p->f, CG_FMA, 1, CG_V128, a, b, c);
   if (p->in->has & CG_HAS_AVX)
   {
      uint32_t of[3];
      of[0] = a;
      of[1] = b;
      of[2] = c;
      for (i = 0; i < 3; i++)
         of[i] = cg_add_aux(p->f, CG_V1, CG_4F32_4F64, CG_V256, of[i], 0, 0);
      i = cg_add_aux(p->f, CG_V2, CG_FMUL_4F64, CG_V256, of[0], of[1], 0);
      return cg_add_aux(p->f, CG_V1, CG_4F64_4F32, CG_V128, cg_add_aux(p->f, CG_V2, CG_FADD_4F64, CG_V256, i, of[2], 0), 0, 0);
   }
   for (i = 0; i < 2; i++)
   {
      if (i)
      {
         a = cg_vshuf(p->f, a, CG_NO, upper);
         b = cg_vshuf(p->f, b, CG_NO, upper);
         c = cg_vshuf(p->f, c, CG_NO, upper);
      }
      half[i] = scg_v2(p, CG_FMUL_2F64, scg_v1(p, CG_2F32_2F64, a), scg_v1(p, CG_2F32_2F64, b));
      half[i] = scg_v1(p, CG_2F64_2F32, scg_v2(p, CG_FADD_2F64, half[i], scg_v1(p, CG_2F32_2F64, c)));
   }
   return cg_vshuf(p->f, half[0], half[1], join);
}

/* Words of a table, by the parts of index */
static uint32_t scg_table(struct spu_cg *p, uint32_t index, const uint32_t *table, uint32_t count)
{
   uint32_t v, data, i;

   if (count == 32 && (p->in->flags & SPU_CG_AVX512))
      return cg_vtable(p->f, index, table);
   data = cg_data(p->f, table, count * sizeof(*table));
   v    = scg_each(p, 32, 0);
   for (i = 0; i < 4; i++)
   {
      const uint32_t at = scg_by(p, CG_SHL, scg_zext(p, CG_I64, scg_part(p, index, 32, i)), 2);
      const uint32_t n  = scg_load(p, CG_I32, scg_two(p, CG_ADD, data, at), 0);
      v = i ? cg_add_aux(p->f, CG_VINSERT, CG_PART_32 + (int)i, CG_V128, v, n, 0) : scg_v1(p, CG_BITS_I32_F32, n);
   }
   return v;
}

/* The two parts FREST and FRSQEST are made of: the fraction, and the exponent
 * with the sign */
static uint32_t scg_estimate(struct spu_cg *p, uint32_t a, int root, uint32_t *rest)
{
   const uint32_t exponent = scg_and_each(p, a, 32, 0x7F800000u), none = scg_equal(p, 32, exponent, scg_each(p, 32, 0));
   uint32_t part, e;

   if (root)
   {
      part = scg_and_each(p, scg_shift(p, CG_LSHR_32_ALL, a, 18), 32, 0x3F);
      e    = scg_v2(p, CG_ADD_32, exponent, scg_and_each(p, exponent, 32, 0x800000u));
      e    = scg_v2(p, CG_SUB_32, scg_each(p, 32, 190u << 23), scg_shift(p, CG_LSHR_32_ALL, e, 1));
      *rest = scg_blend(p, none, scg_each(p, 32, 0x7F800000u), e);
      return scg_table(p, part, p->in->lut_frsqest, 64);
   }
   part  = scg_and_each(p, scg_shift(p, CG_LSHR_32_ALL, a, 18), 32, 0x1F);
   e     = scg_v2(p, CG_SUBS_U16, scg_each(p, 32, 0x7E800000u), exponent);
   e     = scg_blend(p, none, scg_each(p, 32, 0x7F800000u), e);
   *rest = scg_or(p, e, scg_and_each(p, a, 32, 0x80000000u));
   return scg_table(p, part, p->in->lut_frest, 32);
}

/* What FI makes of a and an estimate: its base and step b, and its exponent
 * and sign */
static uint32_t scg_interpolate(struct spu_cg *p, uint32_t a, uint32_t b, uint32_t rest, int minus)
{
   const uint32_t base = scg_shift(p, CG_SHL_32_ALL, scg_and_each(p, b, 32, 0x7FFC00u), 9);
   const uint32_t step = scg_v2(p, CG_MUL_32, scg_and_each(p, b, 32, 0x3FF), scg_and_each(p, a, 32, 0x7FFFF));
   const uint32_t over = scg_above(p, 32, step, base);
   uint32_t left       = scg_v2(p, CG_SUB_32, base, step), e;

   if (p->in->has & (CG_HAS_AVX2 | CG_HAS_EACH))
      left = scg_shift_each(p, SCG_RIGHT, 32, left, scg_v2(p, CG_ADD_32, over, scg_each(p, 32, 9)));
   else
      left = scg_blend(p, over, scg_shift(p, CG_LSHR_32_ALL, left, 8), scg_shift(p, CG_LSHR_32_ALL, left, 9));
   e = scg_v2(p, CG_SUB_32, rest, scg_and_each(p, over, 32, 0x800000u));
   if (minus)
      e = scg_clamp(p, e, SCG_ANY);
   else
      e = scg_v2(p, CG_MIN_S32, e, scg_each(p, 32, SCG_SMAX));
   return scg_or(p, e, scg_and_each(p, left, 32, 0x7FFFFFu));
}

/* ---- instructions ---- */

#define SCG_RT(op)   ((op) & 127)
#define SCG_RA(op)   ((op) >> 7 & 127)
#define SCG_RB(op)   ((op) >> 14 & 127)
#define SCG_RT4(op)  ((op) >> 21 & 127)
#define SCG_I7(op)   ((op) >> 14 & 127)
#define SCG_I8(op)   ((op) >> 14 & 255)
#define SCG_I16(op)  ((op) >> 7 & 0xFFFF)
#define SCG_I18(op)  ((op) >> 7 & 0x3FFFF)
#define SCG_SI10(op) ((uint32_t)((int32_t)(((op) >> 14 & 0x3FF) ^ 0x200) - 0x200))
#define SCG_E(op)    ((op) >> 18 & 1)
#define SCG_D(op)    ((op) >> 19 & 1)

static void scg_ls_store(struct spu_cg *p, uint32_t addr, uint32_t value)
{
   scg_store(p, scg_two(p, CG_ADD, p->ls, addr), scg_swap(p, value), SCG_LOCAL);
}

static uint32_t scg_ls_load(struct spu_cg *p, uint32_t addr)
{
   return scg_swap(p, scg_load(p, CG_V128, scg_two(p, CG_ADD, p->ls, addr), SCG_LOCAL));
}

/* Where the quad is that a register, and a number, or two registers say */
static uint32_t scg_ls_place(struct spu_cg *p, uint32_t word, uint64_t add)
{
   return scg_by(p, CG_ADD, scg_zext(p, CG_I64, scg_by(p, CG_AND, word, 0x3FFF0)), add);
}

static uint32_t scg_ls_place_x(struct spu_cg *p, uint32_t a, uint32_t b)
{
   uint32_t k;
   for (k = 0; k < 2; k++)
   {
      const uint32_t *w = scg_words(p, scg_get(p, k ? b : a));
      /* (what is beyond it is below its start: the fewer names a place has the better) */
      if (w && !(w[3] & 15))
      {
         const uint64_t add = w[3] < SCG_LS_SIZE ? w[3] : w[3] | ~(uint64_t)(SCG_LS_SIZE - 1);
         return scg_ls_place(p, scg_word(p, k ? a : b), add);
      }
   }
   return scg_ls_place(p, scg_two(p, CG_ADD, scg_word(p, a), scg_word(p, b)), 0);
}

static uint32_t scg_ls_place_pc(struct spu_cg *p)
{
   const uint32_t here = scg_by(p, CG_ADD, scg_zext(p, CG_I64, p->base), (uint64_t)((int64_t)p->pos - (int64_t)p->in->entry));
   return scg_by(p, CG_AND, scg_by(p, CG_ADD, here, (uint64_t)SCG_I16(p->op) << 2), ~(uint64_t)15);
}

/* A shuffle that puts one part, 1 << size bytes, where s says */
static uint32_t scg_place_mask(struct spu_cg *p, uint32_t s, uint32_t size)
{
   static const uint8_t part[8] = { 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0x00 };
   const uint32_t each = 1u << size, count = 16u >> size;
   uint8_t rows[256];
   uint32_t i, k, v, in;
   uint64_t x;

   for (i = 0; i < count; i++)
   {
      for (k = 0; k < 16; k++)
         rows[i * 16 + k] = (uint8_t)(0x1F - k);
      for (k = 0; k < each; k++)
         rows[i * 16 + i * each + k] = size == 3 ? part[k] : (uint8_t)(3 - k);
   }
   s = scg_not(p, s);
   if (scg_known(p, s, &x))
   {
      uint32_t words[4];
      memcpy(words, rows + (x >> size & (count - 1)) * 16, 16);
      return scg_vector(p, words);
   }
   in = scg_by(p, CG_SHL, scg_zext(p, CG_I64, scg_by(p, CG_AND, s, (uint64_t)(count - 1) << size)), 4 - size);
   v  = cg_data(p->f, rows, count * 16);
   v  = scg_load(p, CG_V128, scg_two(p, CG_ADD, v, in), 0);
   scg_note(p, v, SCG_IS_PLACE, in, size, 0);
   return v;
}

/* That done: b, with a's preferred part where it says */
static uint32_t scg_put_part(struct spu_cg *p, const struct scg_note *place, uint32_t a, uint32_t b)
{
   const uint32_t each = 1u << place->note_b, count = 16u >> place->note_b, in = place->note_a;
   uint8_t rows[256];
   uint32_t i, mask;

   memset(rows, 0, sizeof(rows));
   for (i = 0; i < count; i++)
      memset(rows + i * 16 + i * each, 0xFF, each);
   mask = cg_data(p->f, rows, count * 16);
   mask = scg_load(p, CG_V128, scg_two(p, CG_ADD, mask, in), 0);
   return scg_blend(p, mask, scg_spread(p, a, each), b);
}

static uint32_t scg_shufb_known(struct spu_cg *p, const uint32_t *w, uint32_t a, uint32_t b)
{
   uint8_t bytes[16], in[16], fixed[16];
   uint32_t words[4], i, first = 16, count = 0, any = 0, constants = 0, numbers = 0;

   for (i = 0; i < 16; i++)
   {
      in[i]    = (uint8_t)(w[i / 4] >> i % 4 * 8);
      fixed[i] = (uint8_t)(in[i] >= 0xE0 ? 0x80 : in[i] >= 0xC0 ? 0xFF : 0);
      if (in[i] & 0x80)
      {
         bytes[i]   = CG_ZERO;
         constants |= fixed[i];
         numbers++;
         continue;
      }
      any      = 1;
      bytes[i] = (uint8_t)((in[i] & 0x10 ? 0 : 16) + (~in[i] & 15));
      if ((in[i] & 0x1F) != 0x1F - i)
      {
         if (first == 16)
            first = i;
         count++;
      }
   }
   memcpy(words, fixed, 16);
   if (!any)
      return scg_vector(p, words);
   /* b as it is, but for one part, which is a's preferred one */
   if (!numbers && a != b && (count == 1 || count == 2 || count == 4 || count == 8) && first % count == 0)
   {
      const uint32_t from = 16 + (count == 8 ? 8 : 12);
      for (i = 0; i < count && bytes[first + i] == from + i; i++)
         ;
      if (i == count)
      {
         const uint32_t part = scg_part(p, a, count * 8, count == 1 ? 12 : count == 2 ? 6 : count == 4 ? 3 : 1);
         if (!scg_words(p, a) || !scg_words(p, b))
            return cg_add_aux(p->f, CG_VINSERT, (count == 1 ? CG_PART_8 : count == 2 ? CG_PART_16 : count == 4 ? CG_PART_32 : CG_PART_64) + (int)(first / count),
                  CG_V128, b, part, 0);
      }
   }
   i = scg_shuffle(p, b, a, bytes);
   return constants ? scg_or(p, i, scg_vector(p, words)) : i;
}

static uint32_t scg_shufb(struct spu_cg *p, uint32_t ra, uint32_t rb, uint32_t rc)
{
   const uint32_t c = scg_get(p, rc), *w = scg_words(p, c);
   const uint32_t a = scg_get(p, ra), b = scg_get(p, rb);
   const struct scg_note *place;
   const uint32_t *wa, *wb;
   uint32_t zero, one, av = 0, bv = 0, cv, v, fixed, words[4];
   uint32_t splat_a = 256, splat_b = 256, single = CG_NO;
   int perm_only, or_safe = 0, consts_only, swapped_a, swapped_b;

   if (w)
      return scg_shufb_known(p, w, a, b);
   if ((place = scg_is(p, c, SCG_IS_PLACE)) != NULL)
      return scg_put_part(p, place, a, b);
   if (scg_mask_bits(p, c, 0))
      /* From a compare: the first byte of a, or 0x80 */
      return scg_blend(p, c, scg_each(p, 8, 0x80), scg_shuffle(p, a, CG_NO, (const uint8_t*)"\17\17\17\17\17\17\17\17\17\17\17\17\17\17\17\17"));

   scg_byte_bits(p, c, &zero, &one);
   perm_only   = (zero & 0x80) != 0;
   consts_only = (one & 0x80) != 0;
   wa          = scg_words(p, a);
   wb          = scg_words(p, b);
   if (wa && scg_is_each(p, a, (wa[0] & 0xFF) * 0x01010101u))
      splat_a = wa[0] & 0xFF;
   wa = scg_words(p, a);
   if (wb && scg_is_each(p, b, (wb[0] & 0xFF) * 0x01010101u))
      splat_b = wb[0] & 0xFF;

   /* The bytes' numbers the other way around are as good as the bytes that way */
   swapped_a = scg_swapped(p, a, &av);
   swapped_b = scg_swapped(p, b, &bv);
   if ((swapped_a || wa) && (swapped_b || wb))
   {
      if (!swapped_a)
         av = scg_swap(p, a);
      if (!swapped_b)
         bv = scg_swap(p, b);
      cv = c;
   }
   else
   {
      av = a;
      bv = b;
      cv = consts_only ? c : scg_xor(p, c, scg_each(p, 8, 15));
   }

   if (ra == rb || (zero & 0x10) || (one & 0x10))
      single = one & 0x10 ? bv : av;
   v = 0;
   if (consts_only)
      ;
   else if (single != CG_NO)
   {
      if ((one & 0x10 ? splat_b : splat_a) < 256)
         v = single;
      else
      {
         v       = scg_v2(p, CG_BYTES, single, cv);
         or_safe = 1;
      }
   }
   else if (splat_a < 256 && splat_b < 256)
   {
      uint32_t lut;
      if (perm_only)
         return scg_blend_sign(p, scg_shift(p, CG_SHL_16_ALL, c, 3), bv, av);
      /* The constants and those two are all there is */
      words[0] = words[1] = (splat_a | splat_b << 8) * 0x10001u;
      words[2] = 0;
      words[3] = 0x8080FFFFu;
      lut = scg_vector(p, words);
      if (p->in->flags & SPU_CG_AVX512_ICL)
         return cg_vx(p->f, CG_VX_PERMB, CG_V128, scg_shift(p, CG_LSHR_16_ALL, c, 4), lut, CG_NO, 0);
      return scg_v2(p, CG_BYTES, lut, scg_and_each(p, scg_shift(p, CG_LSHR_16_ALL, c, 4), 8, 15));
   }
   else if (p->in->flags & SPU_CG_AVX512_ICL)
   {
      if (p->in->flags & SPU_CG_FAST_PERMB2)
         v = cg_vx(p->f, CG_VX_PERMB2, CG_V128, cv, av, bv, 0);
      else
         v = cg_vx(p->f, CG_VX_PERMB_LOW, CG_V128, cv, cg_add_aux(p->f, CG_V2, CG_JOIN_V256, CG_V256, av, bv, 0), CG_NO, 0);
   }
   else
   {
      const uint32_t from_a = splat_a < 256 ? av : scg_v2(p, CG_BYTES, av, cv);
      const uint32_t from_b = splat_b < 256 ? bv : scg_v2(p, CG_BYTES, bv, cv);
      v       = scg_blend_sign(p, scg_shift(p, CG_SHL_16_ALL, c, 3), from_b, from_a);
      or_safe = splat_a == 256 && splat_b == 256;
   }
   if (perm_only)
      return v;

   /* What the numbers from 0x80 on stand for */
   if (zero & 0x40)
      fixed = scg_each(p, 32, 0);
   else if (zero & 0x20)
      fixed = or_safe ? scg_equal(p, 8, scg_v2(p, CG_MAX_U8, c, scg_each(p, 8, 0xC0)), c)
         : scg_more(p, 8, scg_each(p, 32, 0), scg_v2(p, CG_ADD_8, c, c));
   else if (one & 0x20)
      fixed = scg_and_each(p, scg_v2(p, CG_SUBS_U8, c, scg_each(p, 8, 0x60)), 8, 0x80);
   else if ((p->in->flags & SPU_CG_GFNI) && !(or_safe && !(p->in->flags & SPU_CG_AVX512)))
   {
      uint32_t bits;
      words[0] = words[2] = 0x20202040u;
      words[1] = words[3] = 0x20202020u;
      bits     = cg_vx(p->f, CG_VX_AFFINE, CG_V128, c, scg_vector(p, words), CG_NO, 0x7F);
      fixed    = scg_blend_sign(p, bits, bits, scg_each(p, 32, 0));
      or_safe  = 0;
   }
   else
   {
      words[0] = words[1] = words[2] = 0;
      words[3] = 0x8080FFFFu;
      fixed    = scg_v2(p, CG_BYTES, scg_vector(p, words), scg_and_each(p, scg_shift(p, CG_LSHR_16_ALL, c, 4), 8, 15));
   }
   if (consts_only)
      return fixed;
   return or_safe ? scg_or(p, v, fixed) : scg_blend_sign(p, c, fixed, v);
}

static uint32_t scg_selb(struct spu_cg *p, uint32_t a, uint32_t b, uint32_t c)
{
   const uint32_t *w = scg_words(p, c);
   uint32_t i;

   if (scg_mask_bits(p, c, 0))
      return scg_blend(p, c, b, a);
   if (w)
   {
      for (i = 0; i < 16 && ((w[i / 4] >> i % 4 * 8 & 0xFF) == 0 || (w[i / 4] >> i % 4 * 8 & 0xFF) == 0xFF); i++)
         ;
      if (i == 16)
      {
         const int low_a = scg_is_each(p, c, 0xFF00FF00u);
         if (low_a || scg_is_each(p, c, 0x00FF00FFu))
         {
            /* 16 bits of sums, the other 8 of sums without what comes from below: sums of 8 bits */
            const uint32_t low = low_a ? a : b, high = low_a ? b : a;
            for (i = 0; i < 2; i++)
            {
               const struct cg_ins *x = scg_op(p, low, CG_V2, i ? CG_SUB_16 : CG_ADD_16), *y = scg_op(p, high, CG_V2, i ? CG_SUB_16 : CG_ADD_16);
               if (x && y)
               {
                  const uint32_t xa = x->ins_a, xb = x->ins_b;
                  const struct cg_ins *m = scg_op(p, y->ins_b, CG_V2, CG_AND_X);
                  if (m && scg_is_each(p, m->ins_b, 0xFF00FF00u)
                        && ((y->ins_a == xa && m->ins_a == xb) || (!i && y->ins_a == xb && m->ins_a == xa)))
                     return scg_v2(p, i ? CG_SUB_8 : CG_ADD_8, xa, xb);
               }
            }
         }
         return scg_blend(p, c, b, a);
      }
   }
   return scg_or(p, scg_and(p, b, c), scg_without(p, a, c));
}

/* From one bit for each part of 1 << size bytes */
static uint32_t scg_spread_bits(struct spu_cg *p, uint32_t word, uint32_t size)
{
   uint8_t spread[16], only[16];
   uint32_t words[4], i, all, v;
   const uint32_t each = 1u << size;

   memset(only, 0, sizeof(only));
   for (i = 0; i < 16; i++)
      spread[i] = (uint8_t)(size == 0 ? i / 8 : size == 1 ? i % 2 ? CG_ZERO : 0 : i % 4);
   for (i = 0; i < 16u >> size; i++)
      only[i * each] = (uint8_t)(1u << i % 8);
   memcpy(words, only, 16);
   all = scg_v1(p, CG_BITS_I32_F32, word);
   v   = scg_vector(p, words);
   return scg_equal(p, 8 * each, scg_and(p, cg_vshuf(p->f, all, CG_NO, spread), v), v);
}

/* And back: the lowest bit of each */
static uint32_t scg_gather_bits(struct spu_cg *p, uint32_t a, uint32_t size)
{
   uint32_t words[4], v;

   if (p->in->flags & SPU_CG_GFNI)
   {
      /* What is given for the matrix is, and it is the vector's part that says which bit */
      static const uint8_t gb[16]  = { 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 12, 8, 4, 0 };
      static const uint8_t gbh[16] = { 128, 128, 128, 128, 128, 128, 128, 128, 14, 12, 10, 8, 6, 4, 2, 0 };
      static const uint8_t gbb[16] = { 7, 6, 5, 4, 3, 2, 1, 0, 15, 14, 13, 12, 11, 10, 9, 8 };
      static const uint8_t up[16]  = { 128, 128, 128, 128, 128, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
      memset(words, 0, sizeof(words));
      if (size)
         words[1] = words[3] = 1;
      else
      {
         words[1] = 0x01000000u;
         words[2] = 1;
      }
      a = scg_shuffle(p, a, CG_NO, size == 2 ? gb : size == 1 ? gbh : gbb);
      v = cg_vx(p->f, CG_VX_AFFINE, CG_V128, scg_vector(p, words), a, CG_NO, 0);
      return size ? v : scg_shuffle(p, v, CG_NO, up);
   }
   if (size == 2)
      return scg_only(p, cg_add_aux(p->f, CG_V1, CG_SIGNS_4F32, CG_I32, scg_shift(p, CG_SHL_32_ALL, a, 31), 0, 0));
   if (size == 1)
   {
      a = scg_shift(p, CG_ASHR_16_ALL, scg_shift(p, CG_SHL_16_ALL, a, 15), 15);
      v = cg_add_aux(p->f, CG_V1, CG_SIGNS_16I8, CG_I32, scg_v2(p, CG_PACKS_S16, a, a), 0, 0);
      return scg_only(p, scg_by(p, CG_AND, v, 0xFF));
   }
   if (!scg_mask_bits(p, a, 0))
      a = scg_shift(p, CG_SHL_16_ALL, a, 7);
   return scg_only(p, cg_add_aux(p->f, CG_V1, CG_SIGNS_16I8, CG_I32, a, 0, 0));
}

/* All of a by n bits, 0 to 7, which is a number or in the preferred word of a
 * vector: what comes in at the end is 0, or what went out */
enum scg_quad { SCG_QUAD_ROTATE, SCG_QUAD_LEFT, SCG_QUAD_RIGHT };

static uint32_t scg_quad_bits(struct spu_cg *p, enum scg_quad way, uint32_t a, uint32_t n)
{
   static const uint8_t from[3][4] = { { 3, 0, 1, 2 }, { 4, 0, 1, 2 }, { 1, 2, 3, 4 } };
   const uint32_t next  = scg_parts(p, a, CG_NO, 4, from[way]);
   const enum scg_way one = way == SCG_QUAD_RIGHT ? SCG_RIGHT : SCG_LEFT;
   uint32_t rest;

   n    = scg_and_each(p, scg_spread(p, n, 4), 32, 7);
   rest = scg_v2(p, CG_SUB_32, scg_each(p, 32, 32), n);
   return scg_or(p, scg_shift_each(p, one, 32, a, n), scg_shift_each(p, one == SCG_LEFT ? SCG_RIGHT : SCG_LEFT, 32, next, rest));
}

/* By n bytes, in every byte of a vector: which are 0 to 31, or 0 to 15 of what
 * counts for SCG_QUAD_ROTATE */
static uint32_t scg_quad_bytes(struct spu_cg *p, enum scg_quad way, uint32_t a, uint32_t n)
{
   uint32_t words[4], from, i, sh;
   uint8_t base[16];
   const int swapped = scg_swapped(p, a, &from);

   for (i = 0; i < 16; i++)
      base[i] = (uint8_t)(way == SCG_QUAD_LEFT ? swapped ? 127 - i : i : way == SCG_QUAD_RIGHT ? swapped ? 15 - i : 112 + i : swapped ? 15 - i : i);
   memcpy(words, base, 16);
   if (swapped)
      a = from;
   sh = scg_v2(p, (way == SCG_QUAD_RIGHT) != swapped ? CG_ADD_8 : CG_SUB_8, scg_vector(p, words), n);
   if (way == SCG_QUAD_ROTATE)
   {
      if ((p->in->flags & SPU_CG_AVX512_ICL) && !scg_words(p, sh))
         return cg_vx(p->f, CG_VX_PERMB, CG_V128, sh, a, CG_NO, 0);
      sh = scg_and_each(p, sh, 8, 15);
   }
   return scg_v2(p, CG_BYTES, a, sh);
}

static uint32_t scg_minus(struct spu_cg *p, uint32_t bits, uint32_t a)
{
   const struct cg_ins *ins = scg_op(p, a, CG_V2, scg_by_bits(CG_SUB_8, bits));
   if (ins && scg_is_each(p, ins->ins_a, 0))
      return ins->ins_b;
   return scg_v2(p, scg_by_bits(CG_SUB_8, bits), scg_each(p, 32, 0), a);
}

static uint32_t scg_half(struct spu_cg *p, uint32_t a, int sign)
{
   return scg_shift(p, sign ? CG_ASHR_32_ALL : CG_LSHR_32_ALL, scg_shift(p, CG_SHL_32_ALL, a, 16), 16);
}

static uint32_t scg_times(struct spu_cg *p, uint32_t a, uint32_t b)
{
   return scg_v2(p, CG_MUL_32, a, b);
}

/* A number, everywhere, as a float: 2 to the n */
static uint32_t scg_power(struct spu_cg *p, int n)
{
   return scg_each(p, 32, n < -149 ? 0 : n < -126 ? 1u << (n + 149) : n > 127 ? 0x7F800000u : (uint32_t)(n + 127) << 23);
}

static uint32_t scg_fcgt(struct spu_cg *p, uint32_t a, uint32_t b)
{
   uint32_t of[2], i, k;
   int whole[2], finite[2];
   uint32_t less, more;

   of[0] = a;
   of[1] = b;
   for (i = 0; i < 2; i++)
   {
      const uint32_t *w = scg_words(p, of[i]);
      whole[i] = finite[i] = w != NULL;
      for (k = 0; w && k < 4; k++)
         if (w[k] >= SCG_SMAX || !(w[k] >> 23 & 0xFF))
         {
            whole[i] = 0;
            if ((w[k] & 0x7FFFFFFFu) >= SCG_SMAX - 1)
               finite[i] = 0;
         }
   }
   if (whole[0] || whole[1])
      return scg_more(p, 32, a, b);
   if (finite[1])
   {
      const unsigned int can = scg_can(p, a, 0);
      if (can & (SCG_NAN | SCG_MINUS_INF))
         a = scg_v2(p, CG_MIN_U32, a, scg_each(p, 32, 0x80000000u | SCG_SMAX));
      return scg_v2(p, CG_UGT_4F32, a, b);
   }
   if (finite[0])
      return scg_v2(p, CG_OGT_4F32, a, scg_clamp(p, b, scg_can(p, b, 0)));
   more = scg_more(p, 32, a, b);
   less = scg_more(p, 32, b, a);
   return scg_and(p, scg_v2(p, CG_UNE_4F32, a, b), scg_blend(p, scg_more(p, 32, scg_and(p, a, b), scg_each(p, 32, 0xFFFFFFFFu)), more, less));
}

static uint32_t scg_fcmgt(struct spu_cg *p, uint32_t a, uint32_t b)
{
   const uint32_t ma = scg_and_each(p, a, 32, 0x7FFFFFFFu), mb = scg_and_each(p, b, 32, 0x7FFFFFFFu);
   uint32_t i, k, whole = 0;

   for (i = 0; i < 2; i++)
   {
      const uint32_t *w = scg_words(p, i ? b : a);
      for (k = 0; w && k < 4 && (w[k] & 0x7FFFFFFFu) < SCG_SMAX && (w[k] >> 23 & 0xFF); k++)
         ;
      whole |= w && k == 4;
   }
   if (whole)
      return scg_more(p, 32, ma, mb);
   if (p->in->flags & SPU_CG_LOOSE)
      return scg_v2(p, CG_OGT_4F32, ma, mb);
   return scg_and(p, scg_v2(p, CG_UGT_4F32, ma, mb), scg_more(p, 32, ma, mb));
}

static uint32_t scg_fceq(struct spu_cg *p, uint32_t a, uint32_t b, int magnitude)
{
   const unsigned int can = scg_can(p, a, 2) | scg_can(p, b, 2);

   if (magnitude)
   {
      a = scg_and_each(p, a, 32, 0x7FFFFFFFu);
      b = scg_and_each(p, b, 32, 0x7FFFFFFFu);
   }
   if (!(can & SCG_NAN))
      return scg_v2(p, CG_OEQ_4F32, a, b);
   if (!(can & SCG_NONE))
      return scg_equal(p, 32, a, b);
   if (p->in->flags & SPU_CG_LOOSE)
      return scg_v2(p, CG_OEQ_4F32, a, b);
   return scg_or(p, scg_v2(p, CG_OEQ_4F32, a, b), scg_equal(p, 32, a, b));
}

/* All ones where v is not 0 */
static uint32_t scg_not_none(struct spu_cg *p, uint32_t v)
{
   return scg_v2(p, CG_UNE_4F32, v, scg_each(p, 32, 0));
}

/* A quotient, where what is no number is 0 and what has no end is none */
static uint32_t scg_quotient(struct spu_cg *p, uint32_t a, uint32_t b)
{
   const uint32_t v = scg_v2(p, CG_FDIV_4F32, a, b), most = scg_each(p, 32, 0x7F800000u);
   const uint32_t size = scg_and_each(p, v, 32, 0x7FFFFFFFu);
   return scg_or(p, scg_and(p, v, scg_not_above(p, 32, size, most)), scg_and_each(p, scg_equal(p, 32, size, most), 32, 0x0FFFFFFFu));
}

static uint32_t scg_fm(struct spu_cg *p, uint32_t a, uint32_t b)
{
   /* What is not a number here is one of the SPU's: times 0 it is 0 */
   const int sure_a = !(scg_can(p, a, 2) & SCG_NAN), sure_b = !(scg_can(p, b, 2) & SCG_NAN);
   uint32_t v;

   if (p->in->flags & SPU_CG_RELAXED && a != b)
   {
      /* times 1 / b is by b at once, where 1 / b alone has no number */
      const struct scg_note *near_b = scg_is(p, b, SCG_IS_NEAR), *near_a = scg_is(p, a, SCG_IS_NEAR);
      if (near_b)
         return scg_quotient(p, a, near_b->note_a);
      if (near_a)
         return scg_quotient(p, b, near_a->note_a);
   }
   v = scg_v2(p, CG_FMUL_4F32, a, b);
   if (a != b && !(sure_a && sure_b) && !(p->in->flags & SPU_CG_LOOSE))
   {
      if (sure_a)
         v = scg_and(p, v, scg_not_none(p, a));
      else if (sure_b)
         v = scg_and(p, v, scg_not_none(p, b));
      else
         v = scg_and(p, v, scg_and(p, scg_not_none(p, a), scg_not_none(p, b)));
   }
   scg_note(p, v, SCG_IS_FM, a, b, 0);
   return v;
}

/* Whether v is a times something: that */
static int scg_is_times(const struct spu_cg *p, uint32_t v, uint32_t number, uint32_t *other)
{
   const struct scg_note *fm = scg_is(p, v, SCG_IS_FM);
   if (!fm)
      return 0;
   if (scg_is_each(p, fm->note_b, number))
      *other = fm->note_a;
   else if (scg_is_each(p, fm->note_a, number))
      *other = fm->note_b;
   else
      return 0;
   return 1;
}

/* One step of Newton's after an estimate, for a square root or a quotient:
 * what the processor works out at once is nearer to it. CG_NO: not that */
static uint32_t scg_better(struct spu_cg *p, uint32_t a, uint32_t b, uint32_t c)
{
   uint32_t k, i, half, v;

   for (i = 0; i < 2; i++)
   {
      const uint32_t number = 0x3F800000u + i;
      const struct scg_note *step = NULL, *fm, *re;

      /* (x * s) * 0.5 * (1 - (x * s) * s) + x * s, where s is RSQRTE of x */
      for (k = 0; k < 2 && !step; k++)
      {
         step = scg_is(p, k ? b : a, SCG_IS_FNMS);
         if (step && !scg_is_each(p, step->note_c, number))
            step = NULL;
      }
      if (step && (scg_is_times(p, a, 0x3F000000u, &half) || scg_is_times(p, b, 0x3F000000u, &half)) && half == c
            && (fm = scg_is(p, c, SCG_IS_FM)) != NULL)
         for (k = 0; k < 2; k++)
         {
            const uint32_t s = k ? fm->note_b : fm->note_a, x = k ? fm->note_a : fm->note_b;
            if (((s == step->note_a && c == step->note_b) || (s == step->note_b && c == step->note_a)) && (re = scg_is(p, s, SCG_IS_RSQRTE)) != NULL && re->note_a == x)
            {
               return scg_v1(p, CG_SQRT_4F32, scg_and_each(p, x, 32, 0x7FFFFFFFu));
            }
         }
   }
   for (i = 0; i < 2; i++)
      for (k = 0; k < 2; k++)
      {
         /* r * (1 - d * r) + r, where r is RE of d */
         const uint32_t r = k ? a : b;
         const struct scg_note *step = scg_is(p, k ? b : a, SCG_IS_FNMS), *re = scg_is(p, r, SCG_IS_RE);
         if (!step || !re || r != c || !scg_is_each(p, step->note_c, 0x3F800000u + i)
               || !((step->note_b == r && step->note_a == re->note_a) || (step->note_a == r && step->note_b == re->note_a)))
            continue;
         half = re->note_a;
         if (p->in->flags & SPU_CG_AVX512)
         {
            v = scg_v2(p, CG_FDIV_4F32, scg_each(p, 32, 0x3F800000u + i), half);
            v = cg_vx(p->f, CG_VX_FIXUP_4F32, CG_V128, v, v, scg_each(p, 32, 0x00220088u), 0);
         }
         else
            v = scg_quotient(p, scg_each(p, 32, 0x3F800000u + i), half);
         scg_note(p, v, SCG_IS_NEAR, half, 0, 0);
         return v;
      }
   for (k = 0; k < 2 && (p->in->flags & SPU_CG_RELAXED); k++)
   {
      /* r * (n - q * d) + q, where r is RE of d and q is n * r */
      const uint32_t r = k ? a : b;
      const struct scg_note *step = scg_is(p, k ? b : a, SCG_IS_FNMS), *re = scg_is(p, r, SCG_IS_RE), *fm = scg_is(p, c, SCG_IS_FM);
      uint32_t d;
      if (!step || !re || !fm || (step->note_a != c && step->note_b != c))
         continue;
      d = step->note_a == c ? step->note_b : step->note_a;
      if (d == re->note_a && ((fm->note_a == step->note_c && fm->note_b == r) || (fm->note_a == r && fm->note_b == step->note_c)))
         return scg_v2(p, CG_FDIV_4F32, step->note_c, d);
   }
   return CG_NO;
}

static uint32_t scg_fma_of(struct spu_cg *p, uint32_t a, uint32_t b, uint32_t c)
{
   const uint32_t better = scg_better(p, a, b, c);
   unsigned int can_a, can_b;
   uint32_t v;

   if (better != CG_NO)
      return better;
   can_a = scg_can(p, a, 2);
   can_b = scg_can(p, b, 2);
   if (a == b || !((can_a | can_b) & SCG_NAN) || (p->in->flags & SPU_CG_LOOSE))
      return scg_fma(p, a, b, c, can_a, can_b);
   if (!(can_a & SCG_NAN) || !(can_b & SCG_NAN))
   {
      v = scg_fma(p, a, b, c, can_a, can_b);
      return v == c ? c : scg_blend(p, scg_not_none(p, can_a & SCG_NAN ? b : a), v, c);
   }
   if (p->in->flags & SPU_CG_AVX512)
   {
      /* Each is 0 where the other is */
      const uint32_t none = scg_each(p, 32, 0x800);
      const uint32_t x = cg_vx(p->f, CG_VX_FIXUP_4F32, CG_V128, a, b, none, 0);
      const uint32_t y = cg_vx(p->f, CG_VX_FIXUP_4F32, CG_V128, b, a, none, 0);
      return scg_fma(p, x, y, c, can_a, can_b);
   }
   v = scg_fma(p, a, b, c, can_a, can_b);
   return v == c ? c : scg_blend(p, scg_and(p, scg_not_none(p, a), scg_not_none(p, b)), v, c);
}

static uint32_t scg_fi(struct spu_cg *p, uint32_t a, uint32_t b)
{
   int root;
   for (root = 0; root < 2; root++)
   {
      const struct scg_note *is = scg_is(p, b, root ? SCG_IS_FRSQEST : SCG_IS_FREST);
      if (is && is->note_a == a && !(p->in->flags & SPU_CG_ACCURATE) && (p->in->flags & (SPU_CG_LOOSE | SPU_CG_RELAXED)) != SPU_CG_LOOSE)
      {
         uint32_t rest, v;
         if (p->in->flags & SPU_CG_RELAXED)
            v = scg_v1(p, root ? CG_NEAR_INV_SQRT_4F32 : CG_NEAR_INV_4F32, a);
         else
         {
            v = scg_estimate(p, a, root, &rest);
            v = scg_interpolate(p, a, v, rest, !root);
         }
         scg_note(p, v, root ? SCG_IS_RSQRTE : SCG_IS_RE, a, 0, 0);
         return v;
      }
   }
   return scg_interpolate(p, a, b, scg_and_each(p, b, 32, 0xFF800000u), 1);
}

/* ---- single precision as an SPU has it ----
 * Its numbers go on where a processor's end: with the largest exponent they
 * are twice as large, and there is neither an end nor something that is no
 * number. Such ones are worked with as doubles, in which all of them are,
 * and what comes out is one again: cut off after its 24 bits, no larger than
 * the largest, and 0 when it is too small. (An SPU's thread rounds towards 0
 * and has no denormals: a conversion does most of that) */

struct scg_wide
{
   uint32_t wide_part[2];        /* two and two, or all four and nothing */
};

#define SCG_WIDE_TYPE(p) ((p)->in->has & CG_HAS_AVX2 ? CG_V256 : CG_V128)

/* The same 64 bits in each part */
static uint32_t scg_wide_each(struct spu_cg *p, uint32_t high, uint32_t low)
{
   uint32_t words[8], i;
   for (i = 0; i < 8; i++)
      words[i] = i & 1 ? high : low;
   return cg_vconst(p->f, SCG_WIDE_TYPE(p), words);
}

static uint32_t scg_wide_v2(struct spu_cg *p, int op, uint32_t a, uint32_t b)
{
   return cg_add_aux(p->f, CG_V2, op, SCG_WIDE_TYPE(p), a, b, 0);
}

static struct scg_wide scg_widen(struct spu_cg *p, uint32_t v)
{
   static const uint8_t uppers[4] = { 2, 3, 4, 4 }, raise[2][4] = { { 4, 0, 4, 1 }, { 4, 2, 4, 3 } };
   const struct scg_note *wide = scg_is(p, v, SCG_IS_WIDE);
   const int all     = SCG_WIDE_TYPE(p) == CG_V256;
   const uint32_t *w = scg_words(p, v);
   struct scg_wide to;
   uint32_t i, large, less;

   to.wide_part[1] = CG_NO;
   if (wide)
   {
      to.wide_part[0] = wide->note_a;
      to.wide_part[1] = wide->note_b;
      return to;
   }
   if (w)
   {
      uint32_t words[8];
      for (i = 0; i < 4; i++)
      {
         const uint32_t size  = w[i] & 0x7FFFFFFFu;
         words[i * 2]     = size < 0x800000u ? 0 : size << 29;
         words[i * 2 + 1] = (w[i] & 0x80000000u) | (size < 0x800000u ? 0 : (size >> 3) + 0x38000000u);
      }
      to.wide_part[0] = cg_vconst(p->f, all ? CG_V256 : CG_V128, words);
      if (!all)
         to.wide_part[1] = cg_vconst(p->f, CG_V128, words + 4);
      return to;
   }
   /* Those from 2 on as half of what they are, and then twice that */
   large = scg_and_each(p, scg_shift(p, CG_LSHR_32_ALL, v, 7), 32, 0x800000u);
   less  = scg_v2(p, CG_SUB_32, v, large);
   if (all)
   {
      large           = cg_add_aux(p->f, CG_V1, CG_I32_I64, CG_V256, large, 0, 0);
      large           = cg_add_aux(p->f, CG_VSHIFT, CG_SHL_64_ALL, CG_V256, large, 29, 0);
      to.wide_part[0] = scg_wide_v2(p, CG_ADD_64, cg_add_aux(p->f, CG_V1, CG_4F32_4F64, CG_V256, less, 0, 0), large);
   }
   else
   {
      large = scg_shift(p, CG_LSHR_32_ALL, large, 3);
      for (i = 0; i < 2; i++)
         to.wide_part[i] = scg_v2(p, CG_ADD_64, scg_v1(p, CG_2F32_2F64, i ? scg_parts(p, less, CG_NO, 4, uppers) : less),
               scg_parts(p, large, CG_NO, 4, raise[i]));
   }
   if (scg_is(p, v, SCG_IS_AROUND))
   {
      void *data = p->arounds;
      struct scg_around *around;
      if (!scg_room(p, &data, &p->arounds_room, p->arounds_size + 1, sizeof(*p->arounds)))
         return to;
      p->arounds      = (struct scg_around*)data;
      around          = &p->arounds[p->arounds_size++];
      around->ar_phi  = v;
      /* (one of two that are the same: that one) */
      for (i = 0; i < 2; i++)
      {
         if (to.wide_part[i] != CG_NO)
            to.wide_part[i] = cg_add(p->f, CG_VBLEND, SCG_WIDE_TYPE(p), to.wide_part[i], to.wide_part[i], to.wide_part[i]);
         around->ar_value[i] = to.wide_part[i];
      }
   }
   return to;
}

static uint32_t scg_narrow(struct spu_cg *p, const struct scg_wide *from)
{
   static const uint8_t high[4] = { 1, 3, 5, 7 }, both[4] = { 0, 1, 4, 5 }, twice[2][4] = { { 0, 0, 1, 1 }, { 2, 2, 3, 3 } };
   const int all        = SCG_WIDE_TYPE(p) == CG_V256;
   const uint32_t parts = all ? 1 : 2;
   const uint32_t most  = scg_wide_each(p, 0x47FFFFFFu, 0xE0000000u), least = scg_wide_each(p, 0x380FFFFFu, 0xFFFFFFFFu);
   uint32_t large[2], half[2], fine[2], i, v;

   for (i = 0; i < parts; i++)
   {
      const uint32_t d = from->wide_part[i];
      large[i] = cg_add_aux(p->f, CG_VSHIFT, CG_LSHR_64_ALL, SCG_WIDE_TYPE(p), scg_wide_v2(p, CG_AND_X, d, scg_wide_each(p, 0x40000000u, 0)), 10, 0);
      half[i]  = scg_wide_v2(p, CG_SUB_64, d, large[i]);
      half[i]  = all ? cg_add_aux(p->f, CG_V1, CG_4F64_4F32, CG_V128, half[i], 0, 0) : scg_v1(p, CG_2F64_2F32, half[i]);
   }
   if (all)
   {
      large[1] = scg_v1(p, CG_UPPER_V256, large[0]);
      large[0] = scg_v1(p, CG_LOWER_V256, large[0]);
      v        = half[0];
   }
   else
      v = scg_parts(p, half[0], half[1], 4, both);
   v = scg_v2(p, CG_ADD_32, v, scg_shift(p, CG_SHL_32_ALL, scg_parts(p, large[0], large[1], 4, high), 3));
   v = scg_and(p, v, scg_not_none(p, v));

   /* And the same as doubles, for who goes on with it (nobody else has it made) */
   fine[1] = CG_NO;
   for (i = 0; i < parts; i++)
   {
      const uint32_t d    = from->wide_part[i];
      const uint32_t size = scg_wide_v2(p, CG_AND_X, d, scg_wide_each(p, 0x7FFFFFFFu, 0xE0000000u));
      const uint32_t sign = scg_wide_v2(p, CG_AND_X, d, scg_wide_each(p, 0x80000000u, 0));
      uint32_t enough;
      if (all)
         enough = scg_wide_v2(p, CG_GT_S64, size, least);
      else
         enough = scg_parts(p, scg_not_none(p, v), CG_NO, 4, twice[i]);
      fine[i] = scg_wide_v2(p, CG_AND_X, scg_wide_v2(p, CG_OR_X, scg_wide_v2(p, CG_FMIN_2F64, size, most), sign), enough);
   }
   scg_note(p, v, SCG_IS_WIDE, fine[0], fine[1], 0);
   return v;
}

/* op: a CG_FADD_2F64 and such */
static uint32_t scg_wide_two(struct spu_cg *p, int op, uint32_t a, uint32_t b)
{
   const struct scg_wide x = scg_widen(p, a), y = scg_widen(p, b);
   struct scg_wide to;
   uint32_t i;
   to.wide_part[1] = CG_NO;
   for (i = 0; i < 2 && x.wide_part[i] != CG_NO; i++)
      to.wide_part[i] = scg_wide_v2(p, op, x.wide_part[i], y.wide_part[i]);
   return scg_narrow(p, &to);
}

/* a * b + c, and with minus_ab -(a * b) + c, with minus_c a * b - c. (Nothing
 * of the product is lost in a double, so it is rounded once each way) */
static uint32_t scg_wide_fma(struct spu_cg *p, uint32_t a, uint32_t b, uint32_t c, int minus_ab, int minus_c)
{
   const struct scg_wide x = scg_widen(p, a), y = scg_widen(p, b), z = scg_widen(p, c);
   const int fused      = (p->in->flags & SPU_CG_FMA) != 0;
   struct scg_wide to;
   uint32_t i;
   to.wide_part[1] = CG_NO;
   for (i = 0; i < 2 && x.wide_part[i] != CG_NO; i++)
   {
      const uint32_t minus = scg_wide_each(p, 0x80000000u, 0);
      uint32_t of = x.wide_part[i], more = z.wide_part[i];
      if (fused)
      {
         if (minus_ab)
            of = scg_wide_v2(p, CG_XOR_X, of, minus);
         if (minus_c)
            more = scg_wide_v2(p, CG_XOR_X, more, minus);
         to.wide_part[i] = cg_add_aux(p->f, CG_FMA, 0, SCG_WIDE_TYPE(p), of, y.wide_part[i], more);
         continue;
      }
      of = scg_wide_v2(p, CG_FMUL_2F64, of, y.wide_part[i]);
      to.wide_part[i] = minus_ab ? scg_wide_v2(p, CG_FSUB_2F64, more, of) : scg_wide_v2(p, minus_c ? CG_FSUB_2F64 : CG_FADD_2F64, of, more);
   }
   return scg_narrow(p, &to);
}

/* FESD: what has the largest exponent is no end or no number here too */
static uint32_t scg_wide_fesd(struct spu_cg *p, uint32_t a)
{
   static const uint8_t odds[4] = { 1, 1, 3, 3 }, from[4] = { 1, 3, 4, 4 };
   static const uint32_t none[4] = { 0, 0x7FF80000u, 0, 0x7FF80000u };
   const uint32_t is = scg_parts(p, scg_v2(p, CG_UNO_4F32, a, a), CG_NO, 4, odds);
   return scg_blend(p, is, scg_vector(p, none), scg_v1(p, CG_2F32_2F64, scg_parts(p, a, CG_NO, 4, from)));
}

/* FRDS: cut off, and without an end from 2 to the 128 on */
static uint32_t scg_wide_frds(struct spu_cg *p, uint32_t a)
{
   static const uint8_t apart[4] = { 4, 0, 4, 1 }, high[4] = { 4, 1, 4, 3 };
   const uint32_t v    = scg_parts(p, scg_v1(p, CG_2F64_2F32, a), CG_NO, 4, apart);
   const uint32_t size = scg_and_each(p, scg_parts(p, a, CG_NO, 4, high), 32, 0x7FFFFFFFu);
   const uint32_t end  = scg_or(p, scg_and_each(p, v, 32, 0x80000000u), scg_each(p, 32, 0x7F800000u));
   const uint32_t to   = scg_blend(p, scg_more(p, 32, size, scg_each(p, 32, 0x47EFFFFFu)), end, v);
   return scg_blend(p, scg_v2(p, CG_UNO_4F32, v, v), scg_each(p, 32, 0x7FC00000u), to);
}

static uint32_t scg_to_unsigned(struct spu_cg *p, uint32_t a)
{
   uint32_t less, over;
   if (p->in->flags & SPU_CG_AVX512)
      return cg_vx(p->f, CG_VX_4F32_4U32, CG_V128, scg_v2(p, CG_MAX_S32, a, scg_each(p, 32, 0)), CG_NO, CG_NO, 0);
   /* From 2 to the 31 on: what is over it, and it */
   less = scg_v1(p, CG_4F32_4I32, a);
   over = scg_v1(p, CG_4F32_4I32, scg_v2(p, CG_FSUB_4F32, a, scg_each(p, 32, 0x4F000000u)));
   less = scg_or(p, less, scg_and(p, over, scg_shift(p, CG_ASHR_32_ALL, less, 31)));
   less = scg_without(p, less, scg_shift(p, CG_ASHR_32_ALL, a, 31));
   return scg_blend(p, scg_more(p, 32, a, scg_each(p, 32, 0x4F7FFFFFu)), scg_each(p, 32, 0xFFFFFFFFu), less);
}

static uint32_t scg_from_unsigned(struct spu_cg *p, uint32_t a)
{
   uint32_t low, high;
   if (p->in->flags & SPU_CG_AVX512)
      return cg_vx(p->f, CG_VX_4U32_4F32, CG_V128, a, CG_NO, CG_NO, 0);
   low  = scg_or(p, scg_and_each(p, a, 32, 0xFFFF), scg_each(p, 32, 0x4B000000u));
   high = scg_or(p, scg_shift(p, CG_LSHR_32_ALL, a, 16), scg_each(p, 32, 0x53000000u));
   return scg_v2(p, CG_FADD_4F32, scg_v2(p, CG_FSUB_4F32, high, scg_each(p, 32, 0x53000080u)), low);
}

static uint32_t scg_leading(struct spu_cg *p, uint32_t a)
{
   uint32_t v;
   if (p->in->flags & SPU_CG_AVX512)
      return cg_vx(p->f, CG_VX_LZCNT_32, CG_V128, a, CG_NO, CG_NO, 0);
   /* (an SPU's thread rounds towards 0, never up to the next; with a sign it is as large as can be) */
   v = scg_shift(p, CG_LSHR_32_ALL, scg_v1(p, CG_4I32_4F32, a), 23);
   return scg_v2(p, CG_SUBS_U16, scg_blend(p, scg_equal(p, 32, a, scg_each(p, 32, 0)), scg_each(p, 32, 32), scg_each(p, 32, 158)), v);
}

static uint32_t scg_sums(struct spu_cg *p, uint32_t a, uint32_t b)
{
   static const uint8_t both[8] = { 0, 9, 2, 11, 4, 13, 6, 15 }, turned[8] = { 1, 8, 3, 10, 5, 12, 7, 14 }, even[8] = { 0, 8, 2, 10, 4, 12, 6, 14 };
   uint32_t x, y;

   if (p->in->flags & SPU_CG_AVX512)
   {
      x = cg_vx(p->f, CG_VX_SAD_U8, CG_V128, a, scg_each(p, 32, 0), CG_NO, 0);
      if (a == b)
         return x;
      return scg_parts(p, x, cg_vx(p->f, CG_VX_SAD_U8, CG_V128, b, scg_each(p, 32, 0), CG_NO, 0), 2, both);
   }
   if (p->in->flags & SPU_CG_VNNI)
   {
      const uint32_t one = scg_each(p, 8, 1), zero = scg_each(p, 32, 0);
      x = cg_vx(p->f, CG_VX_DOT_U8S8, CG_V128, zero, a, one, 0);
      return scg_parts(p, x, a == b ? x : cg_vx(p->f, CG_VX_DOT_U8S8, CG_V128, zero, b, one, 0), 2, even);
   }
   x = scg_v2(p, CG_ADD_16, scg_shift(p, CG_LSHR_16_ALL, a, 8), scg_and_each(p, a, 16, 0xFF));
   y = scg_v2(p, CG_ADD_16, scg_shift(p, CG_LSHR_16_ALL, b, 8), scg_and_each(p, b, 16, 0xFF));
   return scg_v2(p, CG_ADD_16, scg_parts(p, x, y, 2, both), scg_parts(p, x, y, 2, turned));
}

/* a * b + c of double precision; minus: 1 for the product, 2 for c, 4 for all of it */
static uint32_t scg_double(struct spu_cg *p, uint32_t a, uint32_t b, uint32_t c, int minus)
{
   static const uint32_t signs[4] = { 0, 0x80000000u, 0, 0x80000000u };
   uint32_t v;

   if (minus & 1)
      a = scg_xor(p, a, scg_vector(p, signs));
   if (minus & 2)
      c = scg_xor(p, c, scg_vector(p, signs));
   if (!(p->in->flags & SPU_CG_EXACT_DFMA))
      v = scg_v2(p, CG_FADD_2F64, scg_v2(p, CG_FMUL_2F64, a, b), c);
   else if (p->in->has & CG_HAS_FMA)
      v = cg_add_aux(p->f, CG_FMA, 0, CG_V128, a, b, c);
   else
   {
      uint32_t half[2], args[3], i;
      for (i = 0; i < 2; i++)
      {
         args[0] = cg_add_aux(p->f, CG_V1, CG_BITS_I64_F64, CG_F64, scg_part(p, a, 64, i), 0, 0);
         args[1] = cg_add_aux(p->f, CG_V1, CG_BITS_I64_F64, CG_F64, scg_part(p, b, 64, i), 0, 0);
         args[2] = cg_add_aux(p->f, CG_V1, CG_BITS_I64_F64, CG_F64, scg_part(p, c, 64, i), 0, 0);
         half[i] = cg_call(p->f, CG_F64, CG_CALL_C, 0, scg_host(p, SPU_CG_FMA_F64), 0, args, 3);
         half[i] = cg_add_aux(p->f, CG_V1, CG_BITS_F64_I64, CG_I64, half[i], 0, 0);
      }
      v = scg_v1(p, CG_BITS_I64_F64, half[0]);
      v = cg_add_aux(p->f, CG_VINSERT, CG_PART_64 + 1, CG_V128, v, half[1], 0);
   }
   return minus & 4 ? scg_xor(p, v, scg_vector(p, signs)) : v;
}

/* ---- leaving, and waiting ---- */

/* A look at the thread's state, which stops it when it has to. The registers
 * are not all in memory, which is said (unless sure) */
static void scg_check_state(struct spu_cg *p, uint32_t addr, int sure)
{
   const uint32_t on = scg_block_new(p), check = scg_block_new(p);

   scg_branch(p, scg_compare_to(p, CG_EQ, scg_read_now(p, CG_I32, SPU_CG_AT_STATE), 0), on, check, CG_RARE_C);
   scg_begin(p, check);
   scg_put_pc(p, addr);
   if (!sure)
      scg_write_now(p, SPU_CG_AT_UNSAVABLE, scg_num(p, CG_I8, 1));
   p->uses_check = 1;
   cg_call(p->f, CG_VOID, CG_CALL_KEEPS, 0, p->symbol_check, 0, &p->thread, 1);
   if (!sure)
      scg_write_now(p, SPU_CG_AT_UNSAVABLE, scg_num(p, CG_I8, 0));
   scg_go(p, on);
   scg_begin(p, on);
}

static uint32_t scg_exit(struct spu_cg *p, enum scg_exit_kind kind, uint32_t to, uint32_t op)
{
   void *data = p->exits;
   struct scg_exit *way;

   if (!scg_room(p, &data, &p->exits_room, p->exits_size + 1, sizeof(*p->exits)))
      return 0;
   p->exits        = (struct scg_exit*)data;
   way             = &p->exits[p->exits_size++];
   way->exit_block = scg_block_new(p);
   way->exit_kind  = (uint32_t)kind;
   way->exit_to    = to;
   way->exit_op    = op;
   way->exit_stack = CG_NO;
   return way->exit_block;
}

/* To an address that is only known then, maybe back from a call */
static uint32_t scg_exit_back(struct spu_cg *p, uint32_t to, uint32_t op)
{
   uint32_t stack = CG_NO, block;
   uint64_t n;

   if ((p->in->flags & SPU_CG_WHOLE) && !scg_known(p, to, &n))
      stack = scg_by(p, CG_AND, scg_word(p, 1), 0x3FFF0);
   block = scg_exit(p, SCG_TO_VALUE, to, op);
   if (p->exits_size)
      p->exits[p->exits_size - 1].exit_stack = stack;
   return block;
}

/* What the thread keeps for a place of the stack: which code a call from
 * there comes back to, and whether that is what is still there */
static uint32_t scg_mirror(struct spu_cg *p, uint32_t stack)
{
   return scg_two(p, CG_ADD, scg_field(p, SPU_CG_AT_MIRROR), scg_zext(p, CG_I64, stack));
}

/* A way out of a program of more than one function: back to where the call
 * was, or to another function, without looking for it outside */
static void scg_leave_whole(struct spu_cg *p, uint32_t to, uint32_t stack)
{
   const uint32_t inside = scg_block_new(p), outside = scg_block_new(p);

   if (stack != CG_NO)
   {
      const uint32_t place = scg_mirror(p, stack), next = scg_block_new(p), back = scg_block_new(p), fail = scg_block_new(p);
      const uint32_t what  = scg_load(p, CG_I64, place, SCG_THREAD);
      const uint32_t link  = scg_load(p, CG_I64, scg_by(p, CG_ADD, place, 8), SCG_THREAD);
      const uint32_t none[4] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
      uint32_t v;

      scg_branch(p, scg_compare(p, CG_EQ, to, scg_trunc(p, CG_I32, link)), next, fail, CG_RARE_C);
      scg_begin(p, next);
      v = scg_load(p, CG_I32, scg_two(p, CG_ADD, p->ls, scg_zext(p, CG_I64, to)), SCG_LOCAL);
      scg_branch(p, scg_compare(p, CG_EQ, v, scg_trunc(p, CG_I32, what)), back, fail, CG_RARE_C);
      scg_begin(p, back);
      scg_store(p, place, scg_vector(p, none), SCG_THREAD);
      v = scg_load(p, CG_I64, scg_symbol_address(p, scg_host(p, SPU_CG_CODE_BASE)), 0);
      v = scg_two(p, CG_ADD, v, scg_by(p, CG_LSHR, what, 32));
      scg_tail_to(p, v, scg_trunc(p, CG_I32, scg_by(p, CG_LSHR, link, 32)));
      scg_begin(p, fail);
   }
   scg_branch(p, scg_compare_to(p, CG_ULT, scg_two(p, CG_SUB, to, p->base), p->in->code_count * 4), inside, outside, CG_RARE_C);
   scg_begin(p, inside);
   p->uses_table = 1;
   scg_tail(p, p->symbol_table, p->base);
   scg_begin(p, outside);
   scg_tail_patched(p);
}

/* The ways out of the block that is done now */
static void scg_exits(struct spu_cg *p)
{
   uint32_t i;

   for (i = 0; i < p->exits_size; i++)
   {
      const struct scg_exit way = p->exits[i];
      uint32_t to               = way.exit_to;

      scg_begin(p, way.exit_block);
      switch (way.exit_kind)
      {
         case SCG_TO_CHUNK:
            scg_put_pc(p, to);
            scg_tail(p, scg_chunk_symbol(p, to), p->base);
            break;
         case SCG_TO_CHUNK_SURE:
         {
            /* (an address is one: only where the program is where it was) */
            const uint32_t same = scg_block_new(p), other = scg_block_new(p);
            scg_branch(p, scg_compare_to(p, CG_EQ, p->base, p->in->entry), same, other, 0);
            scg_begin(p, other);
            scg_write(p, SPU_CG_AT_PC, scg_num(p, CG_I32, to));
            scg_tail_patched(p);
            scg_begin(p, same);
            scg_put_pc(p, to);
            scg_tail(p, scg_chunk_symbol(p, to), p->base);
            break;
         }
         case SCG_TO_ANY:
            scg_put_pc(p, to);
            scg_tail_patched(p);
            break;
         default:
            if (SCG_E(way.exit_op))
               to = scg_call(p, CG_I32, SPU_CG_CHECK_INTERRUPTS, p->thread, to, CG_NO);
            if (SCG_D(way.exit_op))
               scg_write(p, SPU_CG_AT_INTERRUPTS, scg_num(p, CG_I8, 0));
            scg_write(p, SPU_CG_AT_PC, to);
            if (p->in->flags & SPU_CG_WHOLE)
               scg_leave_whole(p, to, way.exit_stack);
            else
               scg_tail_patched(p);
            break;
      }
   }
   p->exits_size = 0;
}

static uint32_t scg_find(const struct spu_cg *p, uint32_t addr)
{
   uint32_t i;
   for (i = 0; i < p->blocks_size; i++)
      if (p->blocks[i].blk_addr == addr)
         return i;
   return CG_NO;
}

static uint32_t scg_add_block(struct spu_cg *p, uint32_t addr)
{
   void *data = p->blocks;
   struct scg_block *block;

   if (!scg_room(p, &data, &p->blocks_room, p->blocks_size + 1, sizeof(*p->blocks)))
      return 0;
   p->blocks         = (struct scg_block*)data;
   block             = &p->blocks[p->blocks_size];
   block->blk_addr   = addr;
   block->blk_first  = scg_block_new(p);
   block->blk_end    = CG_NO;
   block->blk_ways   = 0;
   memset(block->blk_regs, 0xFF, sizeof(block->blk_regs) + sizeof(block->blk_phis));
   if (!p->in->block(p->in->user, addr, &block->blk_info))
      p->refused = 1;
   return p->blocks_size++;
}

/* The way to the code at addr, from here */
static uint32_t scg_way(struct spu_cg *p, uint32_t addr, int is_address)
{
   const int begins = p->in->begins(p->in->user, addr), leads = (begins & 1) && p->in->leads(p->in->user, addr, p->pos);
   uint32_t to, i;

   if ((begins & 1) && (begins & 2) && !(leads && p->chunk == addr))
      return scg_exit(p, is_address ? SCG_TO_CHUNK_SURE : SCG_TO_CHUNK, addr, 0);
   if (!leads)
      return is_address ? scg_exit(p, SCG_TO_VALUE, scg_num(p, CG_I32, addr), 0) : scg_exit(p, SCG_TO_ANY, addr, 0);

   to = scg_find(p, addr);
   if (to == CG_NO)
      to = scg_add_block(p, addr);
   if (p->refused)
      return 0;
   {
      void *data = p->ways;
      struct scg_way_on *way;
      if (!scg_room(p, &data, &p->ways_room, p->ways_size + 1, sizeof(*p->ways)))
         return 0;
      p->ways       = (struct scg_way_on*)data;
      way           = &p->ways[p->ways_size++];
      way->way_own  = p->own;
      way->way_to   = to;
      way->way_from = CG_NO;
   }
   /* What can come from more than one place there has to be a value here */
   for (i = 0; i < SPU_CG_REGS; i++)
      if (p->blocks[to].blk_info.inf_origin[i] > SPU_CG_BEFORE)
         scg_get(p, i);
   return p->blocks[to].blk_first;
}

/* The end of the SPU's block */
static void scg_leave(struct spu_cg *p, uint32_t cond, uint32_t yes, uint32_t no)
{
   p->blocks[p->own].blk_end = p->block;
   if (cond == CG_NO)
      scg_go(p, yes);
   else
      scg_branch(p, cond, yes, no, 0);
   scg_exits(p);
   p->ended = 1;
}

static void scg_leave_for(struct spu_cg *p, uint32_t addr)
{
   scg_leave(p, CG_NO, scg_way(p, addr, 0), 0);
}

/* The same, but for a call that nothing comes back from */
static void scg_stop_here(struct spu_cg *p)
{
   p->blocks[p->own].blk_end = p->block;
   scg_put_pc(p, p->pos + 4);
   scg_tail_dispatch(p);
   p->ended = 1;
}

/* Whether register reg is 0 in its first word, or (half) in the second half of that */
static uint32_t scg_is_zero(struct spu_cg *p, uint32_t reg, int half, int not)
{
   const uint32_t v           = scg_get(p, reg);
   const struct scg_note *orx = scg_is(p, v, SCG_IS_ORX);
   const uint32_t bits        = scg_mask_bits(p, v, 0);
   uint32_t from, signs;

   if (orx && !half)
   {
      const uint32_t none = cg_add_aux(p->f, CG_VTEST, 0, CG_I1, orx->note_a, 0, 0);
      return not ? scg_not(p, none) : none;
   }
   if (bits && (half || bits >= 32))
   {
      signs = scg_trunc(p, CG_I16, cg_add_aux(p->f, CG_V1, CG_SIGNS_16I8, CG_I32, v, 0, 0));
      if (half)
         return scg_compare_to(p, not ? CG_NE : CG_EQ, scg_by(p, CG_AND, signs, 0x3000), 0);
      return scg_compare_to(p, not ? CG_SLT : CG_SGE, signs, 0);
   }
   if (!half && scg_swapped(p, v, &from))
      return scg_compare_to(p, not ? CG_NE : CG_EQ, scg_part(p, from, 32, 0), 0);
   return scg_compare_to(p, not ? CG_NE : CG_EQ, scg_part(p, v, half ? 16 : 32, half ? 6 : 3), 0);
}

static void scg_branch_if(struct spu_cg *p, int half, int not)
{
   const uint32_t to = (p->pos + (SCG_I16(p->op) << 2)) & 0x3FFFC;
   uint32_t cond, yes, no;

   if (to == p->pos + 4)
      return;
   cond = scg_is_zero(p, SCG_RT(p->op), half, not);
   yes  = scg_way(p, to, 0);
   no   = scg_way(p, p->pos + 4, 0);
   scg_leave(p, cond, yes, no);
}

static uint32_t scg_target(struct spu_cg *p)
{
   return scg_by(p, CG_AND, scg_word(p, SCG_RA(p->op)), 0x3FFFC);
}

static void scg_branch_to_if(struct spu_cg *p, int half, int not)
{
   const uint32_t cond = scg_is_zero(p, SCG_RT(p->op), half, not);
   const uint32_t yes  = scg_exit_back(p, scg_target(p), p->op);
   scg_leave(p, cond, yes, scg_way(p, p->pos + 4, 0));
}

/* By what offset is, to one of the ways from first to before end, which are
 * by rising offset (pairs of it and a block, in work); else to other. Those
 * blocks that are the SPU's are also told where they are come to from */
static void scg_sort_out(struct spu_cg *p, uint32_t offset, uint32_t first, uint32_t end, uint32_t other)
{
   while (end - first > 1)
   {
      const uint32_t mid = first + (end - first) / 2, low = scg_block_new(p), high = scg_block_new(p);
      scg_branch(p, scg_compare_to(p, CG_ULT, offset, p->work[mid * 3]), low, high, 0);
      scg_begin(p, low);
      scg_sort_out(p, offset, first, mid, other);
      scg_begin(p, high);
      first = mid;
   }
   if (p->work[first * 3 + 2] != CG_NO)
      p->ways[p->work[first * 3 + 2]].way_from = p->block;
   scg_branch(p, scg_compare_to(p, CG_EQ, offset, p->work[first * 3]), p->work[first * 3 + 1], other, CG_RARE_C);
}

/* To one of the places of a jump table. 0: there are none */
static int scg_branch_table(struct spu_cg *p, uint32_t to, const uint32_t *places, uint32_t count)
{
   uint32_t i, k, n = 0, other;
   void *data = p->work;

   if (!scg_room(p, &data, &p->work_room, count * 3, sizeof(*p->work)))
      return 1;
   p->work = (uint32_t*)data;
   for (i = 0; i < count; i++)
   {
      const uint32_t by = places[i] - p->in->entry;
      if (!(p->in->begins(p->in->user, places[i]) & 1))
         continue;
      for (k = 0; k < n && p->work[k * 3] < by; k++)
         ;
      if (k < n && p->work[k * 3] == by)
         continue;
      memmove(p->work + k * 3 + 3, p->work + k * 3, (n - k) * 3 * sizeof(*p->work));
      p->work[k * 3] = by;
      n++;
   }
   if (!n)
      return 0;
   /* (all of a register's values are asked for here, in front of the first branch) */
   for (i = 0; i < n; i++)
   {
      const uint32_t ways = p->ways_size, way = scg_way(p, p->work[i * 3] + p->in->entry, 0);
      if (p->refused || p->f->failed)
         return 1;
      p->work[i * 3 + 1] = way;
      p->work[i * 3 + 2] = p->ways_size > ways ? ways : CG_NO;
   }
   other                     = scg_block_new(p);
   p->blocks[p->own].blk_end = p->block;
   scg_sort_out(p, scg_two(p, CG_SUB, to, p->base), 0, n, other);
   /* None of them: out of here */
   scg_begin(p, other);
   scg_write(p, SPU_CG_AT_PC, to);
   scg_tail_dispatch(p);
   scg_exits(p);
   p->ended = 1;
   return 1;
}

static uint32_t scg_code_word(const struct spu_cg_input *in, uint32_t addr)
{
   return addr < in->lower || addr >= in->lower + in->code_count * 4 ? 0 : in->code[(addr - in->lower) / 4];
}

static void scg_link(struct spu_cg *p)
{
   const uint32_t next = p->pos + 4;

   scg_set(p, SCG_RT(p->op), scg_only(p, scg_by(p, CG_AND, scg_pc(p, next), 0x3FFFC)));
   if ((p->in->flags & SPU_CG_WHOLE) && p->in->begins(p->in->user, next) == 3)
   {
      /* Where to come back to, for who returns: scg_leave_whole */
      const uint32_t place = scg_mirror(p, scg_by(p, CG_AND, scg_word(p, 1), 0x3FFF0));
      const uint32_t code  = scg_load(p, CG_I64, scg_symbol_address(p, scg_chunk_symbol(p, next)), 0);
      const uint32_t start = scg_load(p, CG_I64, scg_symbol_address(p, scg_host(p, SPU_CG_CODE_BASE)), 0);
      uint32_t v = scg_by(p, CG_SHL, scg_two(p, CG_SUB, code, start), 32);
      scg_store(p, place, scg_by(p, CG_OR, v, scg_code_word(p->in, next)), SCG_THREAD);
      v = scg_by(p, CG_SHL, scg_zext(p, CG_I64, p->base), 32);
      scg_store(p, scg_by(p, CG_ADD, place, 8), scg_by(p, CG_OR, v, next), SCG_THREAD);
   }
}

static void scg_go_address(struct spu_cg *p)
{
   const uint32_t to = SCG_I16(p->op) << 2 & 0x3FFFC;
   const uint32_t cond = scg_compare_to(p, CG_EQ, scg_pc(p, p->pos), p->pos);
   const uint32_t yes  = scg_way(p, to, 1);
   scg_leave(p, cond, yes, scg_exit(p, SCG_TO_VALUE, scg_num(p, CG_I32, to), 0));
}

static uint32_t scg_base_memory(struct spu_cg *p)
{
   return scg_read(p, CG_I64, SPU_CG_AT_MEMORY);
}

/* A place there is nothing at: what is written there stops it */
static void scg_trap(struct spu_cg *p, uint32_t at, uint32_t word)
{
   scg_store(p, scg_by(p, CG_ADD, scg_base_memory(p), at), scg_num(p, CG_I32, word), 0);
}

static void scg_halt(struct spu_cg *p, uint32_t cond)
{
   const uint32_t halt = scg_block_new(p), on = scg_block_new(p);
   scg_branch(p, cond, halt, on, CG_RARE_B);
   scg_begin(p, halt);
   scg_put_pc(p, p->pos);
   scg_trap(p, 0xFFDEAD00u, 0x544C4148u);
   scg_go(p, on);
   scg_begin(p, on);
}

/* ---- channels ---- */

/* What is there to be taken at once, or waited for */
static uint32_t scg_take(struct spu_cg *p, int field, uint32_t channel)
{
   const uint32_t done = scg_block_new(p), wait = scg_block_new(p);
   const uint32_t place = scg_field(p, field), from = p->block;
   const uint32_t now   = scg_load(p, CG_I64, place, SCG_THREAD | CG_MEM_VOLATILE);
   uint32_t v, later, low;

   scg_store(p, place, scg_num(p, CG_I64, 0), SCG_THREAD | CG_MEM_VOLATILE);
   v   = scg_compare_to(p, CG_SLT, now, 0);
   low = scg_trunc(p, CG_I32, now);
   scg_branch(p, v, done, wait, 0);
   scg_begin(p, wait);
   scg_put_pc(p, p->pos);
   later = scg_call(p, CG_I32, SPU_CG_READ_CHANNEL, p->thread, scg_num(p, CG_I32, channel), CG_NO);
   scg_go(p, done);
   scg_begin(p, done);
   v = cg_phi(p->f, CG_I32, 2);
   cg_phi_set(p->f, v, 0, from, low);
   cg_phi_set(p->f, v, 1, wait, later);
   return v;
}

static uint32_t scg_dec(struct spu_cg *p)
{
   uint32_t code[20], i, first, count, enough;
   const uint32_t at = (p->pos - p->in->lower) / 4;
   struct spu_delay_loop loop;

   first = at < 4 ? 0 : at - 4;
   count = p->in->code_count - first < 20 ? p->in->code_count - first : 20;
   for (i = 0; i < count; i++)
   {
      const uint32_t w = p->in->code[first + i];
      code[i] = w << 24 | (w & 0xFF00) << 8 | (w >> 8 & 0xFF00) | w >> 24;
   }
   if (!spu_delay_loop_at(code, count, at - first, &loop))
      return scg_call(p, CG_I32, SPU_CG_READ_DEC, p->thread, CG_NO, CG_NO);
   scg_put_pc(p, p->pos);
   scg_seen(p);
   i      = scg_word(p, loop.delay_base);
   enough = loop.delay_limit < 128 ? scg_word(p, loop.delay_limit) : scg_num(p, CG_I32, loop.delay_value);
   if (loop.delay_past)
      enough = scg_by(p, CG_ADD, enough, 1);
   return scg_call(p, CG_I32, SPU_CG_READ_DEC_DELAY, p->thread, i, enough);
}

static uint32_t scg_read_channel(struct spu_cg *p, uint32_t channel)
{
   uint32_t v;

   switch (channel)
   {
      case 15: return scg_read(p, CG_I32, SPU_CG_AT_SRR0);
      case 12: return scg_read(p, CG_I32, SPU_CG_AT_TAG_MASK);
      case 24: return scg_take(p, SPU_CG_AT_TAG_STAT, channel);
      case 27: return scg_take(p, SPU_CG_AT_ATOMIC_STAT, channel);
      case 25: return scg_take(p, SPU_CG_AT_STALL_STAT, channel);
      case 8:  return scg_dec(p);
      case 29:
         scg_put_pc(p, p->pos);
         scg_seen(p);
         return scg_call(p, CG_I32, SPU_CG_READ_IN_MBOX, p->thread, CG_NO, CG_NO);
      case 11: return scg_trunc(p, CG_I32, scg_by(p, CG_LSHR, scg_read_now(p, CG_I64, SPU_CG_AT_EVENTS), 32));
      case 13:
         v = scg_zext(p, CG_I32, scg_read(p, CG_I8, SPU_CG_AT_INTERRUPTS));
         return scg_two(p, CG_OR, v, scg_by(p, CG_AND, scg_read(p, CG_I32, SPU_CG_AT_THREAD_TYPE), 2));
      case 0:
         scg_put_pc(p, p->pos);
         if (p->in->flags & SPU_CG_SAVE_ANYWHERE)
         {
            scg_seen(p);
            return scg_call(p, CG_I32, SPU_CG_READ_EVENTS, p->thread, CG_NO, CG_NO);
         }
         scg_write(p, SPU_CG_AT_UNSAVABLE, scg_num(p, CG_I8, 1));
         v = scg_call(p, CG_I32, SPU_CG_READ_EVENTS, p->thread, CG_NO, CG_NO);
         scg_write(p, SPU_CG_AT_UNSAVABLE, scg_num(p, CG_I8, 0));
         return v;
      default:
         /* (a signal is taken away from who sends it, which is not done here) */
         scg_put_pc(p, p->pos);
         scg_seen(p);
         return scg_call(p, CG_I32, SPU_CG_READ_CHANNEL, p->thread, scg_num(p, CG_I32, channel), CG_NO);
   }
}

static uint32_t scg_full(struct spu_cg *p, int field, uint32_t turned)
{
   /* (its count is at the top: spu_channel) */
   return scg_trunc(p, CG_I32, scg_by(p, CG_XOR, scg_by(p, CG_LSHR, scg_read_now(p, CG_I64, field), 63), turned));
}

static uint32_t scg_count_channel(struct spu_cg *p, uint32_t channel)
{
   uint32_t v, i;

   switch (channel)
   {
      case 28: case 30: case 3: case 4: case 29: case 0:
      {
         int likely                      = channel == 3 || channel == 4;
         const struct spu_cg_info *info  = &p->blocks[p->own].blk_info;
         for (i = 0; i < info->preds_count; i++)
            likely |= info->inf_preds[i] >= p->pos;
         if (likely || (p->in->flags & SPU_CG_SAVE_ANYWHERE))
         {
            scg_seen(p);
            scg_check_state(p, p->pos, 1);
         }
         break;
      }
      default: break;
   }
   if (p->pattern == SPU_CG_WAITS)
   {
      const int field = channel == 28 ? SPU_CG_AT_OUT_MBOX : channel == 30 ? SPU_CG_AT_OUT_INTR_MBOX : channel == 3 ? SPU_CG_AT_SNR1 : SPU_CG_AT_SNR2;
      if (channel == 28 || channel == 30 || channel == 3 || channel == 4 || channel == 29)
      {
         scg_put_pc(p, p->pos);
         scg_seen(p);
      }
      if (channel == 29)
         return scg_call(p, CG_I32, SPU_CG_WAIT_IN_MBOX, p->thread, scg_field(p, SPU_CG_AT_IN_MBOX), CG_NO);
      if (channel == 28 || channel == 30)
         return scg_by(p, CG_XOR, scg_call(p, CG_I32, SPU_CG_WAIT_CHANNEL, p->thread, scg_field(p, field), scg_num(p, CG_I32, 0)), 1);
      if (channel == 3 || channel == 4)
         return scg_call(p, CG_I32, SPU_CG_WAIT_CHANNEL, p->thread, scg_field(p, field), scg_num(p, CG_I32, 1));
   }
   switch (channel)
   {
      case 28: return scg_full(p, SPU_CG_AT_OUT_MBOX, 1);
      case 30: return scg_full(p, SPU_CG_AT_OUT_INTR_MBOX, 1);
      case 24: return scg_full(p, SPU_CG_AT_TAG_STAT, 0);
      case 25: return scg_full(p, SPU_CG_AT_STALL_STAT, 0);
      case 3:  return scg_full(p, SPU_CG_AT_SNR1, 0);
      case 4:  return scg_full(p, SPU_CG_AT_SNR2, 0);
      case 27: return scg_full(p, SPU_CG_AT_ATOMIC_STAT, 0);
      case 21: return scg_two(p, CG_SUB, scg_num(p, CG_I32, 16), scg_read(p, CG_I32, SPU_CG_AT_QUEUED));
      case 29: return scg_by(p, CG_AND, scg_by(p, CG_LSHR, scg_read_now(p, CG_I32, SPU_CG_AT_IN_MBOX), 8), 7);
      case 0:
         v = scg_trunc(p, CG_I32, scg_by(p, CG_LSHR, scg_read(p, CG_I64, SPU_CG_AT_EVENTS), 32));
         return scg_call(p, CG_I32, SPU_CG_GET_EVENTS, p->thread, v, CG_NO);
      case 23: case 1: case 2: case 7: case 8: case 11: case 13: case 14: case 15: case 69: case 70: case 71:
      case 12: case 16: case 17: case 18: case 19: case 20: case 22: case 26:
         return scg_num(p, CG_I32, 1);
      default: return scg_call(p, CG_I32, SPU_CG_READ_COUNT, p->thread, scg_num(p, CG_I32, channel), CG_NO);
   }
}

/* size bytes from one place to the other, where nobody waits for it */
static void scg_copy(struct spu_cg *p, uint32_t to, uint32_t from, uint32_t size, uint32_t known, int line)
{
   const uint32_t step = line && (p->in->has & CG_HAS_AVX2) ? 32 : 16;
   uint32_t i;

   if (known == 0)
      return;
   if (known <= 16)
   {
      const int type = known == 1 ? CG_I8 : known == 2 ? CG_I16 : known == 4 ? CG_I32 : known == 8 ? CG_I64 : CG_V128;
      scg_store(p, to, scg_load(p, type, from, 0), 0);
      return;
   }
   if (known <= (line ? 512u : 256u) && known % 32 == 0)
   {
      for (i = 0; i < known; i += step)
         scg_store(p, scg_by(p, CG_ADD, to, i), scg_load(p, step == 32 ? CG_V256 : CG_V128, scg_by(p, CG_ADD, from, i), 0), 0);
      return;
   }
   scg_call(p, CG_VOID, SPU_CG_MEMCPY, to, from, scg_zext(p, CG_I32, size));
}

static uint32_t scg_number_in(struct spu_cg *p, uint32_t reg)
{
   return reg < 128 ? scg_word(p, reg) : scg_get(p, reg);
}

/* A PUTLLC of which 16 bytes matter, as the analyser found */
static void scg_put_16(struct spu_cg *p)
{
   const struct spu_cg_writes *w = &p->writes;
   uint32_t done = CG_NO, at;

   scg_event(p, p->f->ins_size, SCG_DMA, 0);
   scg_put_pc(p, p->pos);
   if (w->wr_only_at)
   {
      const uint32_t all = scg_block_new(p), one = scg_block_new(p);
      done = scg_block_new(p);
      scg_branch(p, scg_compare_to(p, CG_NE, p->base, w->wr_only_at), all, one, CG_RARE_B);
      scg_begin(p, all);
      scg_write(p, SPU_CG_AT_MFC_CMD, scg_num(p, CG_I8, 0xB4));
      scg_call(p, CG_VOID, SPU_CG_MFC_CMD, p->thread, CG_NO, CG_NO);
      scg_go(p, done);
      scg_begin(p, one);
   }
   switch (w->wr_where)
   {
      case SPU_CG_THERE:    at = scg_num(p, CG_I32, w->wr_offset); break;
      case SPU_CG_FROM_PC:  at = scg_pc(p, (w->wr_offset + p->in->entry) & 0x3FFFC); break;
      case SPU_CG_FROM_REG: at = scg_by(p, CG_ADD, scg_number_in(p, w->wr_reg), w->wr_offset); break;
      default:
         at = scg_number_in(p, w->wr_reg);
         at = scg_two(p, CG_ADD, at, scg_number_in(p, w->wr_reg2));
         break;
   }
   scg_call(p, CG_VOID, SPU_CG_PUTLLC16, p->thread, scg_by(p, CG_AND, at, 0x3FFF0), scg_num(p, CG_I32, w->wr_info));
   if (done == CG_NO)
      return;
   scg_go(p, done);
   scg_begin(p, done);
}

/* 0: not one that is known here */
static int scg_dma(struct spu_cg *p, uint32_t cmd)
{
   const uint32_t kind = cmd & ~3u;
   uint32_t eal, lsa, tag, size, mask, wait, done, fail, copy, v, slot, to;
   uint64_t n;

   scg_event(p, p->f->ins_size, SCG_DMA, 0);
   if (cmd == 0x80 || cmd == 0x81)
      return 1;
   if ((kind == 0x24 || kind == 0x34 || kind == 0x44) && (cmd & 3) != 3)
   {
      scg_write(p, SPU_CG_AT_MFC_CMD, scg_num(p, CG_I8, cmd));
      scg_put_pc(p, p->pos);
      scg_seen(p);
      scg_call(p, CG_VOID, SPU_CG_MFC_CMD_SAVEABLE, p->thread, CG_NO, CG_NO);
      return 1;
   }
   if (cmd == 0x89 || cmd == 0xD0 || cmd == 0xB4 || cmd == 0xB0 || cmd == 0xB8)
   {
      scg_write(p, SPU_CG_AT_MFC_CMD, scg_num(p, CG_I8, cmd));
      scg_put_pc(p, p->pos);
      scg_call(p, CG_VOID, SPU_CG_MFC_CMD, p->thread, CG_NO, CG_NO);
      return 1;
   }
   if (cmd != 0xC0 && cmd != 0xC8 && cmd != 0xCC && !((kind == 0x20 || kind == 0x30 || kind == 0x40 || kind == 0xA0) && (cmd & 3) != 3))
      return 0;

   eal  = scg_get(p, SPU_CG_EAL);
   lsa  = scg_get(p, SPU_CG_LSA);
   tag  = scg_get(p, SPU_CG_TAG);
   size = scg_get(p, SPU_CG_SIZE);
   mask = scg_two(p, CG_SHL, scg_num(p, CG_I32, 1), scg_zext(p, CG_I32, tag));
   copy = scg_block_new(p);
   fail = scg_block_new(p);
   done = scg_block_new(p);
   if (cmd >= 0xC0)
   {
      scg_branch(p, scg_compare_to(p, CG_EQ, scg_read(p, CG_I32, SPU_CG_AT_QUEUED), 0), copy, fail, CG_RARE_C);
      scg_begin(p, copy);
      cg_add(p->f, CG_FENCE, CG_VOID, 0, 0, 0);
      scg_go(p, done);
   }
   else
   {
      wait = scg_read(p, CG_I32, SPU_CG_AT_BARRIER);
      if (cmd & 3)
         wait = scg_two(p, CG_OR, wait, scg_read(p, CG_I32, SPU_CG_AT_FENCE));
      scg_branch(p, scg_compare_to(p, CG_EQ, scg_two(p, CG_AND, mask, wait), 0), copy, fail, CG_RARE_C);
      scg_begin(p, copy);
      if ((p->in->flags & SPU_CG_EXACT_DMA) || cmd == 0x20 || cmd == 0x30 || cmd == 0xA0 || kind != 0x40)
      {
         /* (what puts has to see who has reserved it) */
         scg_write(p, SPU_CG_AT_MFC_CMD, scg_num(p, CG_I8, cmd));
         scg_call(p, CG_VOID, SPU_CG_MFC_CMD, p->thread, CG_NO, CG_NO);
         scg_go(p, done);
      }
      else
      {
         const uint32_t device = scg_block_new(p), plain = scg_block_new(p);
         uint32_t known = CG_NO, line = 0;

         scg_branch(p, scg_compare_to(p, CG_UGE, eal, 0xE0000000u), device, plain, CG_RARE_B);
         scg_begin(p, device);
         scg_write(p, SPU_CG_AT_MFC_CMD, scg_num(p, CG_I8, cmd));
         scg_call(p, CG_VOID, SPU_CG_MFC_CMD, p->thread, CG_NO, CG_NO);
         scg_go(p, done);
         scg_begin(p, plain);
         if (scg_known(p, size, &n))
            known = (uint32_t)n;
         if (scg_known(p, lsa, &n))
            line = (p->in->flags & SPU_CG_AVX) && known != CG_NO && known >= 32 && n % 32 == 0;
         else
            line = 0;
         to = scg_two(p, CG_ADD, p->ls, scg_zext(p, CG_I64, lsa));
         v  = scg_two(p, CG_ADD, scg_base_memory(p), scg_zext(p, CG_I64, eal));
         scg_copy(p, to, v, size, known, (int)line);
         scg_write(p, SPU_CG_AT_LAST_FADDR, scg_num(p, CG_I32, 0));
         scg_go(p, done);
      }
   }

   /* It has to wait: into the queue, or where there is nothing */
   scg_begin(p, fail);
   slot = scg_read(p, CG_I32, SPU_CG_AT_QUEUED);
   v    = scg_by(p, CG_ADD, scg_two(p, CG_MUL, slot, scg_num(p, CG_I32, p->in->command_size)), p->in->at[SPU_CG_AT_QUEUE]);
   v    = scg_two(p, CG_ADD, p->thread, scg_zext(p, CG_I64, v));
   to   = scg_by(p, CG_ADD, scg_base_memory(p), 0xFFDEADF0u);
   to   = scg_select(p, scg_compare_to(p, CG_ULT, slot, 16), v, to);
   scg_store(p, to, scg_num(p, CG_I8, cmd), 0);
   if (cmd >= 0xC0)
      scg_write(p, SPU_CG_AT_BARRIER, scg_num(p, CG_I32, 0xFFFFFFFFu));
   else
   {
      scg_store(p, scg_by(p, CG_ADD, to, p->in->cmd_tag), tag, 0);
      scg_store(p, scg_by(p, CG_ADD, to, p->in->cmd_size), size, 0);
      scg_store(p, scg_by(p, CG_ADD, to, p->in->cmd_lsa), lsa, 0);
      scg_store(p, scg_by(p, CG_ADD, to, p->in->cmd_eal), eal, 0);
   }
   scg_write(p, SPU_CG_AT_FENCE, scg_two(p, CG_OR, scg_read(p, CG_I32, SPU_CG_AT_FENCE), mask));
   if (cmd < 0xC0 && (cmd & 1))
      scg_write(p, SPU_CG_AT_BARRIER, scg_two(p, CG_OR, scg_read(p, CG_I32, SPU_CG_AT_BARRIER), mask));
   scg_write(p, SPU_CG_AT_QUEUED, scg_by(p, CG_ADD, slot, 1));
   scg_go(p, done);
   scg_begin(p, done);
   return 1;
}

static void scg_tag_update(struct spu_cg *p, uint32_t val)
{
   const uint32_t mask = scg_read(p, CG_I32, SPU_CG_AT_TAG_MASK);
   const uint32_t completed = scg_two(p, CG_AND, mask, scg_not(p, scg_read(p, CG_I32, SPU_CG_AT_FENCE)));
   const uint32_t stat = scg_by(p, CG_OR, scg_zext(p, CG_I64, completed), (uint64_t)1 << 63);
   const uint32_t now = scg_block_new(p), other = scg_block_new(p), some = scg_block_new(p), fail = scg_block_new(p),
         update = scg_block_new(p), on = scg_block_new(p);
   uint32_t cond;

   scg_branch(p, scg_compare_to(p, CG_EQ, val, 0), now, other, 0);
   scg_begin(p, now);
   scg_write(p, SPU_CG_AT_TAG_UPD, val);
   scg_write(p, SPU_CG_AT_TAG_STAT, stat);
   scg_go(p, on);
   scg_begin(p, other);
   scg_branch(p, scg_compare_to(p, CG_ULE, val, 2), some, fail, CG_RARE_C);
   scg_begin(p, fail);
   scg_trap(p, 0xFFDEAD04u, 0x00474154u);
   scg_go(p, on);
   scg_begin(p, some);
   cond = scg_select(p, scg_compare_to(p, CG_EQ, val, 1), scg_compare_to(p, CG_NE, completed, 0), scg_compare(p, CG_EQ, completed, mask));
   scg_write(p, SPU_CG_AT_TAG_UPD, scg_select(p, cond, scg_num(p, CG_I32, 0), val));
   scg_branch(p, cond, update, on, CG_RARE_C);
   scg_begin(p, update);
   scg_write(p, SPU_CG_AT_TAG_STAT, stat);
   scg_go(p, on);
   scg_begin(p, on);
}

static void scg_write_channel(struct spu_cg *p, uint32_t channel, uint32_t val)
{
   uint32_t yes, on, old, v;
   uint64_t n;

   switch (channel)
   {
      case 14: scg_write(p, SPU_CG_AT_SRR0, scg_by(p, CG_AND, val, 0x3FFFC)); return;
      case 16: scg_set(p, SPU_CG_LSA, val); return;
      case 17: return;
      case 18: scg_set(p, SPU_CG_EAL, val); return;
      case 19: scg_set(p, SPU_CG_SIZE, scg_trunc(p, CG_I16, val)); return;
      case 20: scg_set(p, SPU_CG_TAG, scg_trunc(p, CG_I8, scg_by(p, CG_AND, val, 31))); return;
      case 69: case 70: case 71: return;
      case 21:
         if (scg_known(p, scg_trunc(p, CG_I8, val), &n))
         {
            if (!(p->in->flags & SPU_CG_ASKS_DMA) && scg_dma(p, (uint32_t)n))
               return;
            /* (that is said by who is asked for it) */
            break;
         }
         scg_event(p, p->f->ins_size, SCG_DMA, 0);
         break;
      case 22:
         scg_write(p, SPU_CG_AT_TAG_MASK, val);
         yes = scg_block_new(p);
         on  = scg_block_new(p);
         scg_branch(p, scg_compare_to(p, CG_NE, scg_read(p, CG_I32, SPU_CG_AT_TAG_UPD), 0), yes, on, 0);
         scg_begin(p, yes);
         scg_put_pc(p, p->pos);
         scg_call(p, CG_VOID, SPU_CG_WRITE_CHANNEL, p->thread, scg_num(p, CG_I32, channel), val);
         scg_go(p, on);
         scg_begin(p, on);
         return;
      case 23: scg_tag_update(p, val); return;
      case 26:
         /* (the registers have to be there also where it is not done) */
         scg_seen(p);
         v   = scg_by(p, CG_AND, val, 31);
         old = scg_read(p, CG_I32, SPU_CG_AT_STALL_MASK);
         yes = scg_block_new(p);
         on  = scg_block_new(p);
         val = scg_two(p, CG_AND, old, scg_not(p, scg_two(p, CG_SHL, scg_num(p, CG_I32, 1), v)));
         scg_write(p, SPU_CG_AT_STALL_MASK, val);
         scg_branch(p, scg_compare(p, CG_NE, old, val), yes, on, 0);
         scg_begin(p, yes);
         scg_put_pc(p, p->pos);
         scg_call(p, CG_VOID, SPU_CG_LIST_UNSTALL, p->thread, v, CG_NO);
         scg_go(p, on);
         scg_begin(p, on);
         return;
      case 7:
         scg_call(p, CG_I32, SPU_CG_GET_EVENTS, p->thread, scg_num(p, CG_I32, 0x20), CG_NO);
         scg_write(p, SPU_CG_AT_DEC_START, scg_call(p, CG_I64, SPU_CG_TIME, CG_NO, CG_NO, CG_NO));
         scg_write(p, SPU_CG_AT_DEC_VALUE, val);
         scg_write(p, SPU_CG_AT_DEC_FROZEN, scg_num(p, CG_I8, 0));
         return;
      default: break;
   }
   scg_put_pc(p, p->pos);
   scg_seen(p);
   scg_call(p, CG_VOID, SPU_CG_WRITE_CHANNEL, p->thread, scg_num(p, CG_I32, channel), val);
}

/* ---- one instruction ---- */

#define SET(v)  scg_set(p, SCG_RT(op), v)
#define A       scg_get(p, SCG_RA(op))
#define B       scg_get(p, SCG_RB(op))
#define T       scg_get(p, SCG_RT(op))
#define S10(n)  scg_each(p, n, SCG_SI10(op))

/* With 4 registers. 0: not one of those */
static int scg_four(struct spu_cg *p, uint32_t op)
{
   const uint32_t c = SCG_RT(op);
   uint32_t v, x, y;

   if ((p->in->flags & SPU_CG_ACCURATE) && op >> 28 >= 0xD)
   {
      x = A;
      y = B;
      scg_set(p, SCG_RT4(op), scg_wide_fma(p, x, y, scg_get(p, c), op >> 28 == 0xD, op >> 28 == 0xF));
      return 1;
   }
   switch (op >> 28)
   {
      case 0x8: v = scg_selb(p, A, B, scg_get(p, c)); break;
      case 0xB: v = scg_shufb(p, SCG_RA(op), SCG_RB(op), c); break;
      case 0xC: v = scg_v2(p, CG_ADD_32, scg_times(p, scg_half(p, A, 1), scg_half(p, B, 1)), scg_get(p, c)); break;
      case 0xD:
         x = A;
         y = B;
         {
            const unsigned int can_x = scg_can(p, x, 0), can_y = scg_can(p, y, 0);
            const uint32_t z = scg_get(p, c), sx = scg_clamp(p, x, can_x), sy = scg_clamp(p, y, can_y);
            v = scg_fma(p, scg_xor(p, sx, scg_each(p, 32, 0x80000000u)), sy, z, can_x, can_y);
            scg_note(p, v, SCG_IS_FNMS, x, y, z);
         }
         break;
      case 0xE: v = scg_fma_of(p, A, B, scg_get(p, c)); break;
      case 0xF:
         x = A;
         y = B;
         v = scg_xor(p, scg_get(p, c), scg_each(p, 32, 0x80000000u));
         if (p->in->flags & SPU_CG_LOOSE)
            v = scg_fma(p, x, y, v, scg_can(p, x, 2), scg_can(p, y, 2));
         else
         {
            const unsigned int can_x = scg_can(p, x, 0), can_y = scg_can(p, y, 0);
            x = scg_clamp(p, x, can_x);
            v = scg_fma(p, x, scg_clamp(p, y, can_y), v, can_x, can_y);
         }
         break;
      default: return 0;
   }
   scg_set(p, SCG_RT4(op), v);
   return 1;
}

/* With 10 bits of a number */
static int scg_with_10(struct spu_cg *p, uint32_t op)
{
   const uint32_t n = SCG_SI10(op);
   uint32_t a;

   switch (op >> 24)
   {
      case 0x04: SET(scg_or(p, A, S10(32))); return 1;
      case 0x05: SET(scg_or(p, A, S10(16))); return 1;
      case 0x06: SET(scg_or(p, A, S10(8))); return 1;
      case 0x0C: SET(scg_v2(p, CG_SUB_32, S10(32), A)); return 1;
      case 0x0D: SET(scg_v2(p, CG_SUB_16, S10(16), A)); return 1;
      case 0x14: SET(scg_and(p, A, S10(32))); return 1;
      case 0x15: SET(scg_and(p, A, S10(16))); return 1;
      case 0x16: SET(scg_and(p, A, S10(8))); return 1;
      case 0x1C: SET(scg_v2(p, CG_ADD_32, A, S10(32))); return 1;
      case 0x1D: SET(scg_v2(p, CG_ADD_16, A, S10(16))); return 1;
      case 0x24:
         a = scg_ls_place(p, scg_word(p, SCG_RA(op)), (uint64_t)((int64_t)(int32_t)n * 16));
         scg_ls_store(p, a, T);
         return 1;
      case 0x34: SET(scg_ls_load(p, scg_ls_place(p, scg_word(p, SCG_RA(op)), (uint64_t)((int64_t)(int32_t)n * 16)))); return 1;
      case 0x44: SET(scg_xor(p, A, S10(32))); return 1;
      case 0x45: SET(scg_xor(p, A, S10(16))); return 1;
      case 0x46: SET(scg_xor(p, A, S10(8))); return 1;
      case 0x4C: SET(scg_more(p, 32, A, S10(32))); return 1;
      case 0x4D: SET(scg_more(p, 16, A, S10(16))); return 1;
      case 0x4E: SET(scg_more(p, 8, A, S10(8))); return 1;
      case 0x4F: scg_halt(p, scg_compare_to(p, CG_SGT, scg_word(p, SCG_RA(op)), n)); return 1;
      case 0x5C: SET(scg_above_number(p, 32, A, n)); return 1;
      case 0x5D: SET(scg_above_number(p, 16, A, n)); return 1;
      case 0x5E: SET(scg_above_number(p, 8, A, n)); return 1;
      case 0x5F: scg_halt(p, scg_compare_to(p, CG_UGT, scg_word(p, SCG_RA(op)), n)); return 1;
      case 0x74: SET(scg_times(p, scg_half(p, A, 1), S10(32))); return 1;
      case 0x75: SET(scg_times(p, scg_half(p, A, 0), scg_each(p, 32, n & 0xFFFF))); return 1;
      case 0x7C: case 0x7D: case 0x7E:
      {
         const uint32_t bits = op >> 24 == 0x7C ? 32 : op >> 24 == 0x7D ? 16 : 8;
         a = A;
         /* Of a compare whether it was not so */
         SET(!n && scg_mask_bits(p, a, 0) >= bits ? scg_vnot(p, a) : scg_equal(p, bits, a, S10(bits)));
         return 1;
      }
      case 0x7F: scg_halt(p, scg_compare_to(p, CG_EQ, scg_word(p, SCG_RA(op)), n)); return 1;
      default: return 0;
   }
}

/* With 16 bits of one, or 18 */
static int scg_with_16(struct spu_cg *p, uint32_t op)
{
   const uint32_t n = SCG_I16(op);
   uint32_t words[4], i;

   switch (op >> 25)
   {
      case 0x08: case 0x09: return 1;
      case 0x21: SET(scg_each(p, 32, SCG_I18(op))); return 1;
      default: break;
   }
   switch (op >> 23)
   {
      case 0x40: scg_branch_if(p, 0, 0); return 1;
      case 0x42: scg_branch_if(p, 0, 1); return 1;
      case 0x44: scg_branch_if(p, 1, 0); return 1;
      case 0x46: scg_branch_if(p, 1, 1); return 1;
      case 0x41: scg_ls_store(p, scg_num(p, CG_I64, n << 2 & 0x3FFF0), T); return 1;
      case 0x61: SET(scg_ls_load(p, scg_num(p, CG_I64, n << 2 & 0x3FFF0))); return 1;
      case 0x47: scg_ls_store(p, scg_ls_place_pc(p), T); return 1;
      case 0x67: SET(scg_ls_load(p, scg_ls_place_pc(p))); return 1;
      case 0x62: scg_link(p); /* (and on) */
      case 0x60: scg_go_address(p); return 1;
      case 0x66: scg_link(p); /* (and on) */
      case 0x64:
      {
         const uint32_t to = (p->pos + (n << 2)) & 0x3FFFC;
         if (to != p->pos + 4)
            scg_leave_for(p, to);
         return 1;
      }
      case 0x65:
         memset(words, 0, sizeof(words));
         for (i = 0; i < 16; i++)
            if (n >> i & 1)
               words[i / 4] |= 0xFFu << i % 4 * 8;
         SET(scg_vector(p, words));
         return 1;
      case 0x81: SET(scg_each(p, 32, (n ^ 0x8000) - 0x8000)); return 1;
      case 0x82: SET(scg_each(p, 32, n << 16)); return 1;
      case 0x83: SET(scg_each(p, 16, n)); return 1;
      case 0xC1: SET(scg_or(p, T, scg_each(p, 32, n))); return 1;
      default: return 0;
   }
}

static void scg_scaled(struct spu_cg *p, uint32_t op)
{
   const uint32_t kind = op >> 22 & 3;
   uint32_t v          = A;
   const int n         = (int)SCG_I8(op);

   if (kind < 2)
   {
      if (n != 173)
         v = scg_v2(p, CG_FMUL_4F32, v, scg_power(p, 173 - n));
      if (kind)
         v = scg_to_unsigned(p, v);
      else
         v = scg_xor(p, scg_v1(p, CG_4F32_4I32, v), scg_more(p, 32, v, scg_each(p, 32, 0x4EFFFFFFu)));
   }
   else
   {
      v = kind == 2 ? scg_v1(p, CG_4I32_4F32, v) : scg_from_unsigned(p, v);
      if (n == 28 && (p->in->flags & SPU_CG_ACCURATE))
      {
         /* (a number that small is none by itself) */
         v = scg_v2(p, CG_FMUL_4F32, scg_v2(p, CG_FMUL_4F32, v, scg_power(p, -100)), scg_power(p, -27));
         v = scg_and(p, v, scg_not_none(p, v));
      }
      else if (n != 155)
         v = scg_v2(p, CG_FMUL_4F32, v, scg_power(p, n - 155));
   }
   SET(v);
}

/* Shifts of parts: way and bits from the opcode's last 3 bits */
static uint32_t scg_shifted(struct spu_cg *p, uint32_t op, uint32_t n)
{
   const uint32_t kind = op >> 21 & 3, bits = op >> 23 & 1 ? 16 : 32, a = A;

   if (!kind)
   {
      n = scg_and_each(p, n, bits, bits - 1);
      return scg_or(p, scg_shift_each(p, SCG_LEFT, bits, a, n),
            scg_shift_each(p, SCG_RIGHT, bits, a, scg_v2(p, scg_by_bits(CG_SUB_8, bits), scg_each(p, bits, bits), n)));
   }
   if (kind != 3)
      n = scg_minus(p, bits, n);
   n = scg_and_each(p, n, bits, bits * 2 - 1);
   return scg_shift_each(p, kind == 1 ? SCG_RIGHT : kind == 2 ? SCG_SIGNED : SCG_LEFT, bits, a, n);
}

static uint32_t scg_quad_shifted(struct spu_cg *p, uint32_t op, uint32_t n)
{
   /* 0x1CC-0x1CF, 0x1D8-0x1DF, 0x1F8-0x1FF */
   const uint32_t kind = op >> 21 & 3, bytes = op >> 21 & 4, by_bits = !(op >> 21 & 0x10);
   const enum scg_quad way = kind == 0 ? SCG_QUAD_ROTATE : kind == 1 ? SCG_QUAD_RIGHT : SCG_QUAD_LEFT;
   const uint32_t a = A;
   uint32_t v;

   if (!bytes)
      return scg_quad_bits(p, way, a, way == SCG_QUAD_RIGHT ? scg_minus(p, 32, n) : n);
   v = CG_NO;
   if (by_bits && way == SCG_QUAD_RIGHT)
   {
      /* (7 - x) / 8 taken away is x / 8 */
      const struct cg_ins *ins = scg_op(p, n, CG_V2, CG_SUB_32);
      if (ins && scg_is_each(p, ins->ins_a, 7))
         v = ins->ins_b;
   }
   if (by_bits)
      n = scg_shift(p, CG_LSHR_32_ALL, v != CG_NO ? v : n, 3);
   if (way == SCG_QUAD_RIGHT && v == CG_NO)
      n = scg_minus(p, 32, n);
   n = scg_spread(p, n, 1);
   if (way != SCG_QUAD_ROTATE)
      n = scg_and_each(p, n, 8, 31);
   v = scg_quad_bytes(p, way, a, n);
   if (by_bits && kind == 0)
      scg_note(p, v, SCG_IS_ROTQBYBI, a, B, 0);
   return v;
}

/* Everything else: by the first 11 bits */
static int scg_other(struct spu_cg *p, uint32_t op)
{
   static const uint8_t swap_two[16] = { 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7 };
   static const uint8_t swap_one[16] = { 4, 5, 6, 7, 0, 1, 2, 3, 12, 13, 14, 15, 8, 9, 10, 11 };
   static const uint8_t last[16]     = { 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 12, 13, 14, 15 };
   static const uint8_t evens[4]     = { 0, 2, 4, 4 }, odds[4] = { 1, 3, 4, 4 }, apart[4] = { 4, 0, 4, 1 };
   const uint32_t kind = op >> 21;
   uint32_t v, x, y;

   switch (kind)
   {
      case 0x000: case 0x140:
         scg_put_pc(p, p->pos);
         scg_seen(p);
         scg_call(p, CG_VOID, SPU_CG_SYSCALL, p->thread, scg_num(p, CG_I32, kind ? 0x3FFF : op & 0x3FFF), CG_NO);
         if (!(p->in->flags & SPU_CG_WHOLE))
            scg_stop_here(p);
         return 1;
      case 0x001: case 0x201: case 0x10C: case 0x1AC: case 0x3BA: return 1;
      case 0x002:
         cg_add(p->f, CG_FENCE, CG_VOID, 0, 0, 0);
         if (!(p->in->flags & SPU_CG_WHOLE))
            scg_stop_here(p);
         return 1;
      case 0x003: cg_add(p->f, CG_FENCE, CG_VOID, 0, 0, 0); return 1;
      case 0x00C: case 0x398: SET(scg_each(p, 32, 0)); return 1;
      case 0x00D: SET(scg_only(p, scg_read_channel(p, SCG_RA(op)))); return 1;
      case 0x00F: SET(scg_only(p, scg_count_channel(p, SCG_RA(op)))); return 1;
      case 0x10D: scg_write_channel(p, SCG_RA(op), scg_word(p, SCG_RT(op))); return 1;

      case 0x040: x = B; SET(scg_v2(p, CG_SUB_32, x, A)); return 1;
      case 0x041: SET(scg_or(p, A, B)); return 1;
      case 0x042: SET(scg_shift(p, CG_LSHR_32_ALL, scg_not_above(p, 32, A, B), 31)); return 1;
      case 0x048: x = B; SET(scg_v2(p, CG_SUB_16, x, A)); return 1;
      case 0x049: SET(scg_vnot(p, scg_or(p, A, B))); return 1;
      case 0x053:
         x = A;
         y = B;
         if (scg_mask_bits(p, x, 0) || scg_mask_bits(p, y, 0))
            SET(scg_xor(p, x, y));
         else
         {
            v = scg_v2(p, CG_MAX_U8, x, y);
            SET(scg_v2(p, CG_SUB_8, v, scg_v2(p, CG_MIN_U8, x, y)));
         }
         return 1;
      case 0x058: case 0x059: case 0x05A: case 0x05B: case 0x05C: case 0x05D: case 0x05E: case 0x05F:
         SET(scg_shifted(p, op, B));
         return 1;
      case 0x078: case 0x079: case 0x07A: case 0x07B: case 0x07C: case 0x07D: case 0x07E: case 0x07F:
         SET(scg_shifted(p, op, scg_each(p, op >> 23 & 1 ? 16 : 32, SCG_I7(op))));
         return 1;
      case 0x0C0:
      {
         const struct scg_note *high, *low;
         x = A;
         y = B;
         high = scg_is(p, x, SCG_IS_MPYH_BOTH);
         low  = scg_is(p, y, SCG_IS_MPYU);
         if (high && low && low->note_a == high->note_a && low->note_b == high->note_b)
         {
            SET(scg_times(p, low->note_a, low->note_b));
            return 1;
         }
         v    = scg_v2(p, CG_ADD_32, x, y);
         high = scg_is(p, x, SCG_IS_MPYH);
         low  = scg_is(p, y, SCG_IS_MPYH);
         if (high && low && high->note_a == low->note_b && high->note_b == low->note_a)
            scg_note(p, v, SCG_IS_MPYH_BOTH, high->note_a, high->note_b, 0);
         SET(v);
         return 1;
      }
      case 0x0C1: SET(scg_and(p, A, B)); return 1;
      case 0x0C2:
         x = A;
         v = scg_v2(p, CG_ADD_32, x, B);
         SET(scg_v2(p, CG_ADD_32, scg_equal(p, 32, scg_v2(p, CG_MAX_U32, v, x), v), scg_each(p, 32, 1)));
         return 1;
      case 0x0C8: SET(scg_v2(p, CG_ADD_16, A, B)); return 1;
      case 0x0C9: SET(scg_vnot(p, scg_and(p, A, B))); return 1;
      case 0x0D3:
         x = A;
         y = B;
         v = scg_and_each(p, scg_shift(p, CG_LSHR_16_ALL, scg_xor(p, x, y), 1), 8, 0x7F);
         SET(scg_v2(p, CG_SUB_8, scg_or(p, x, y), v));
         return 1;

      case 0x128: scg_branch_to_if(p, 0, 0); return 1;
      case 0x129: scg_branch_to_if(p, 0, 1); return 1;
      case 0x12A: scg_branch_to_if(p, 1, 0); return 1;
      case 0x12B: scg_branch_to_if(p, 1, 1); return 1;
      case 0x144: v = scg_ls_place_x(p, SCG_RA(op), SCG_RB(op)); scg_ls_store(p, v, T); return 1;
      case 0x1C4: SET(scg_ls_load(p, scg_ls_place_x(p, SCG_RA(op), SCG_RB(op)))); return 1;
      case 0x1A8:
      {
         const uint32_t *places = NULL;
         const uint32_t count   = p->in->targets(p->in->user, p->pos, &places);
         v = scg_target(p);
         if (SCG_D(op) && count == 1 && places[0] == ((p->pos + 4) & 0x3FFFC))
         {
            /* It only goes on, and nothing interrupts it from here */
            scg_write(p, SPU_CG_AT_INTERRUPTS, scg_num(p, CG_I8, 0));
            return 1;
         }
         if (!SCG_D(op) && !SCG_E(op) && count > 1 && scg_branch_table(p, v, places, count))
            return 1;
         scg_leave(p, CG_NO, scg_exit_back(p, v, op), 0);
         return 1;
      }
      case 0x1A9:
         v = scg_target(p);
         scg_link(p);
         scg_leave(p, CG_NO, scg_exit(p, SCG_TO_VALUE, v, op), 0);
         return 1;
      case 0x1AA:
         v = scg_read(p, CG_I32, SPU_CG_AT_SRR0);
         scg_leave(p, CG_NO, scg_exit_back(p, v, op), 0);
         return 1;
      case 0x1AB:
         v = scg_target(p);
         scg_link(p);
         x = scg_trunc(p, CG_I32, scg_by(p, CG_LSHR, scg_read_now(p, CG_I64, SPU_CG_AT_EVENTS), 32));
         x = scg_compare_to(p, CG_NE, scg_call(p, CG_I32, SPU_CG_GET_EVENTS, p->thread, x, CG_NO), 0);
         v = scg_exit_back(p, v, op);
         scg_leave(p, x, v, scg_way(p, p->pos + 4, 0));
         return 1;

      case 0x1B0: case 0x1B1: case 0x1B2: SET(scg_gather_bits(p, A, 0x1B2 - kind)); return 1;
      case 0x1B4: case 0x1B5: case 0x1B6:
         x = A;
         if (kind == 0x1B4 && scg_mask_bits(p, x, 0))
            SET(scg_spread(p, x, 1));
         else
            SET(scg_spread_bits(p, scg_word(p, SCG_RA(op)), 0x1B6 - kind));
         return 1;
      case 0x1B8: case 0x1B9:
         x = A;
         v = scg_estimate(p, x, kind & 1, &y);
         v = scg_or(p, v, y);
         scg_note(p, v, kind & 1 ? SCG_IS_FRSQEST : SCG_IS_FREST, x, 0, 0);
         SET(v);
         return 1;

      case 0x1D8:
      {
         const struct scg_note *is = scg_is(p, A, SCG_IS_ROTQBYBI);
         if (is && is->note_b == B)
         {
            uint32_t zero[4], one[4];
            scg_bits(p, B, zero, one, 0);
            if ((zero[3] & 0x60) == 0x60)
            {
               /* By less than a word, both at once */
               static const uint8_t before[4] = { 3, 0, 1, 2 };
               v = scg_and_each(p, scg_spread(p, B, 4), 32, 31);
               x = scg_shift_each(p, SCG_LEFT, 32, is->note_a, v);
               y = scg_v2(p, CG_SUB_32, scg_each(p, 32, 32), v);
               SET(scg_or(p, x, scg_shift_each(p, SCG_RIGHT, 32, scg_parts(p, is->note_a, CG_NO, 4, before), y)));
               return 1;
            }
         }
      }
      /* (and on) */
      case 0x1CC: case 0x1CD: case 0x1CF: case 0x1D9: case 0x1DB: case 0x1DC: case 0x1DD: case 0x1DF:
         SET(scg_quad_shifted(p, op, B));
         return 1;
      case 0x1F8: case 0x1F9: case 0x1FB: case 0x1FC: case 0x1FD: case 0x1FF:
         SET(scg_quad_shifted(p, op, scg_each(p, 32, SCG_I7(op))));
         return 1;
      case 0x1D4: case 0x1D5: case 0x1D6: case 0x1D7:
         SET(scg_place_mask(p, scg_two(p, CG_ADD, scg_word(p, SCG_RA(op)), scg_word(p, SCG_RB(op))), kind - 0x1D4));
         return 1;
      case 0x1F4: case 0x1F5: case 0x1F6: case 0x1F7:
         SET(scg_place_mask(p, scg_by(p, CG_ADD, scg_word(p, SCG_RA(op)), SCG_I7(op)), kind - 0x1F4));
         return 1;
      case 0x1F0:
         x = A;
         v = scg_or(p, scg_shuffle(p, x, CG_NO, swap_two), x);
         v = scg_or(p, scg_shuffle(p, v, CG_NO, swap_one), v);
         v = scg_shuffle(p, v, CG_NO, last);
         scg_note(p, v, SCG_IS_ORX, x, 0, 0);
         SET(v);
         return 1;

      case 0x240: SET(scg_more(p, 32, A, B)); return 1;
      case 0x241: SET(scg_xor(p, A, B)); return 1;
      case 0x248: SET(scg_more(p, 16, A, B)); return 1;
      case 0x249: SET(scg_vnot(p, scg_xor(p, A, B))); return 1;
      case 0x250: SET(scg_more(p, 8, A, B)); return 1;
      case 0x253: SET(scg_sums(p, A, B)); return 1;
      case 0x258: x = scg_word(p, SCG_RA(op)); scg_halt(p, scg_compare(p, CG_SGT, x, scg_word(p, SCG_RB(op)))); return 1;
      case 0x2D8: x = scg_word(p, SCG_RA(op)); scg_halt(p, scg_compare(p, CG_UGT, x, scg_word(p, SCG_RB(op)))); return 1;
      case 0x3D8: x = scg_word(p, SCG_RA(op)); scg_halt(p, scg_compare(p, CG_EQ, x, scg_word(p, SCG_RB(op)))); return 1;
      case 0x2A5: SET(scg_leading(p, A)); return 1;
      case 0x2A6: SET(scg_v1(p, CG_I32_I64, scg_parts(p, A, CG_NO, 4, evens))); return 1;
      case 0x2AE: SET(scg_half(p, A, 1)); return 1;
      case 0x2B6: SET(scg_shift(p, CG_ASHR_16_ALL, scg_shift(p, CG_SHL_16_ALL, A, 8), 8)); return 1;
      case 0x2B4:
      {
         /* Of each half of a byte, from a table */
         static const uint32_t ones[4] = { 0x02010100, 0x03020201, 0x03020201, 0x04030302 };
         x = A;
         y = scg_vector(p, ones);
         v = scg_v2(p, CG_BYTES, y, scg_and_each(p, x, 8, 15));
         SET(scg_v2(p, CG_ADD_8, v, scg_v2(p, CG_BYTES, y, scg_and_each(p, scg_shift(p, CG_LSHR_16_ALL, x, 4), 8, 15))));
         return 1;
      }
      case 0x2C0: SET(scg_above(p, 32, A, B)); return 1;
      case 0x2C1: x = A; SET(scg_without(p, x, B)); return 1;
      case 0x2C8: SET(scg_above(p, 16, A, B)); return 1;
      case 0x2C9: x = A; SET(scg_or(p, x, scg_vnot(p, B))); return 1;
      case 0x2D0: SET(scg_above(p, 8, A, B)); return 1;
      case 0x3C0: SET(scg_equal(p, 32, A, B)); return 1;
      case 0x3C8: SET(scg_equal(p, 16, A, B)); return 1;
      case 0x3D0: SET(scg_equal(p, 8, A, B)); return 1;

      case 0x340:
      case 0x341:
         x = A;
         y = B;
         v = T;
         if (kind == 0x340)
            SET(scg_v2(p, CG_ADD_32, scg_v2(p, CG_ADD_32, x, y), scg_and_each(p, v, 32, 1)));
         else
            SET(scg_v2(p, CG_SUB_32, scg_v2(p, CG_SUB_32, y, x), scg_without(p, scg_each(p, 32, 1), v)));
         return 1;
      case 0x342:
      {
         uint32_t sum;
         x   = A;
         v   = scg_shift(p, CG_ASHR_32_ALL, scg_shift(p, CG_SHL_32_ALL, T, 31), 31);
         sum = scg_v2(p, CG_ADD_32, x, B);
         y   = scg_vnot(p, scg_equal(p, 32, scg_v2(p, CG_MAX_U32, sum, x), sum));
         SET(scg_shift(p, CG_LSHR_32_ALL, scg_or(p, y, scg_and(p, scg_equal(p, 32, sum, v), v)), 31));
         return 1;
      }
      case 0x343:
         x = A;
         y = B;
         v = scg_and(p, scg_equal(p, 32, x, y), scg_shift(p, CG_SHL_32_ALL, T, 31));
         SET(scg_shift(p, CG_LSHR_32_ALL, scg_or(p, scg_above(p, 32, y, x), v), 31));
         return 1;
      case 0x346: v = scg_times(p, scg_shift(p, CG_ASHR_32_ALL, A, 16), scg_shift(p, CG_ASHR_32_ALL, B, 16)); SET(scg_v2(p, CG_ADD_32, v, T)); return 1;
      case 0x34E: v = scg_times(p, scg_shift(p, CG_LSHR_32_ALL, A, 16), scg_shift(p, CG_LSHR_32_ALL, B, 16)); SET(scg_v2(p, CG_ADD_32, v, T)); return 1;
      case 0x3C4: SET(scg_times(p, scg_half(p, A, 1), scg_half(p, B, 1))); return 1;
      case 0x3C5:
         x = A;
         y = B;
         v = scg_shift(p, CG_SHL_32_ALL, scg_v2(p, CG_MUL_16, scg_shift(p, CG_LSHR_32_ALL, x, 16), y), 16);
         scg_note(p, v, SCG_IS_MPYH, x, y, 0);
         SET(v);
         return 1;
      case 0x3C6: SET(scg_times(p, scg_shift(p, CG_ASHR_32_ALL, A, 16), scg_shift(p, CG_ASHR_32_ALL, B, 16))); return 1;
      case 0x3CE: SET(scg_times(p, scg_shift(p, CG_LSHR_32_ALL, A, 16), scg_shift(p, CG_LSHR_32_ALL, B, 16))); return 1;
      case 0x3C7: SET(scg_shift(p, CG_ASHR_32_ALL, scg_times(p, scg_half(p, A, 1), scg_half(p, B, 1)), 16)); return 1;
      case 0x3CC:
         x = A;
         y = B;
         v = scg_times(p, scg_half(p, x, 0), scg_half(p, y, 0));
         scg_note(p, v, SCG_IS_MPYU, x, y, 0);
         SET(v);
         return 1;

      case 0x2C2: SET(scg_fcgt(p, A, B)); return 1;
      case 0x2CA: SET(scg_fcmgt(p, A, B)); return 1;
      case 0x3C2: SET(scg_fceq(p, A, B, 0)); return 1;
      case 0x3CA: SET(scg_fceq(p, A, B, 1)); return 1;
      case 0x2C4:
         x = A;
         y = B;
         SET(p->in->flags & SPU_CG_ACCURATE ? scg_wide_two(p, CG_FADD_2F64, x, y) : scg_v2(p, CG_FADD_4F32, x, y));
         return 1;
      case 0x2C5:
         x = A;
         y = B;
         if (p->in->flags & SPU_CG_ACCURATE)
         {
            SET(scg_wide_two(p, CG_FSUB_2F64, x, y));
            return 1;
         }
         if (!(p->in->flags & SPU_CG_LOOSE))
            y = scg_clamp(p, y, scg_can(p, y, 0));
         SET(scg_v2(p, CG_FSUB_4F32, x, y));
         return 1;
      case 0x2C6:
         x = A;
         y = B;
         SET(p->in->flags & SPU_CG_ACCURATE ? scg_wide_two(p, CG_FMUL_2F64, x, y) : scg_fm(p, x, y));
         return 1;
      case 0x3D4: SET(scg_fi(p, A, B)); return 1;
      case 0x3B0: case 0x3B1: case 0x3B2: case 0x3B3: case 0x3B4: case 0x3B5: case 0x3B6: case 0x3B7: scg_scaled(p, op); return 1;

      case 0x2CC: SET(scg_v2(p, CG_FADD_2F64, A, B)); return 1;
      case 0x2CD: x = A; SET(scg_v2(p, CG_FSUB_2F64, x, B)); return 1;
      case 0x2CE: SET(scg_v2(p, CG_FMUL_2F64, A, B)); return 1;
      case 0x35C: SET(scg_double(p, A, B, T, 0)); return 1;
      case 0x35D: SET(scg_double(p, A, B, T, 2)); return 1;
      case 0x35E: SET(scg_double(p, A, B, T, 1)); return 1;
      case 0x35F: SET(scg_double(p, A, B, T, 4)); return 1;
      case 0x3B8:
         if (p->in->flags & SPU_CG_ACCURATE)
         {
            SET(scg_wide_fesd(p, A));
            return 1;
         }
         SET(scg_v1(p, CG_2F32_2F64, scg_parts(p, A, CG_NO, 4, odds))); return 1;
      case 0x3B9:
         if (p->in->flags & SPU_CG_ACCURATE)
         {
            SET(scg_wide_frds(p, A));
            return 1;
         }
         SET(scg_parts(p, scg_v1(p, CG_2F64_2F32, A), CG_NO, 4, apart)); return 1;
      default: return 0;
   }
}

#undef SET
#undef A
#undef B
#undef T
#undef S10

/* Which part of the program it is in from here */
static void scg_say_where(struct spu_cg *p, uint32_t part)
{
   if (p->in->flags & SPU_CG_SAYS_WHERE)
      scg_write_now(p, SPU_CG_AT_WHERE, scg_num(p, CG_I64, (uint64_t)p->in->where[1] << 32 | p->in->where[0] | part));
}

/* ---- blocks of a chunk ---- */

static void scg_own_block(struct spu_cg *p, uint32_t own)
{
   const struct spu_cg_input *in = p->in;
   struct scg_block *block       = &p->blocks[own];
   const uint32_t addr           = block->blk_addr, end = in->lower + in->code_count * 4;
   uint32_t i;
   int loop = 0;

   p->own   = own;
   p->ended = 0;
   p->pos   = addr;
   scg_begin(p, block->blk_first);
   for (i = 0; i < block->blk_info.preds_count; i++)
      loop |= block->blk_info.inf_preds[i] >= addr;
   for (i = 0; block->blk_info.preds_count && i < SPU_CG_REGS; i++)
   {
      const uint32_t from = block->blk_info.inf_origin[i];
      if (from > SPU_CG_BEFORE)
         block->blk_regs[i] = block->blk_phis[i] = cg_phi(p->f, scg_reg_type(i), block->blk_info.preds_count + (addr == p->chunk));
      else if (from < SPU_CG_BEFORE)
      {
         const uint32_t other = scg_find(p, from);
         if (other == CG_NO || p->blocks[other].blk_end == CG_NO)
         {
            p->refused = 1;
            return;
         }
         block->blk_regs[i] = p->blocks[other].blk_regs[i];
      }
      if (from > SPU_CG_BEFORE && loop && (p->in->flags & SPU_CG_ACCURATE) && scg_reg_type(i) == CG_V128)
      {
         const uint32_t room = cg_add_aux(p->f, CG_CONST, CG_NOTHING, CG_I64, 0, 0, 0);
         cg_add_aux(p->f, CG_CONST, CG_NOTHING, CG_I64, 0, 0, 0);
         scg_note(p, block->blk_phis[i], SCG_IS_AROUND, own, i, room);
      }
   }
   if (loop || ((p->in->flags & SPU_CG_WHOLE) && addr == p->chunk))
      scg_check_state(p, addr, 0);

   if (block->blk_info.preds_count >= 2)
      scg_say_where(p, addr >> 2);

   for (; p->pos >= in->lower && p->pos < end && !p->ended && !p->refused && !p->f->failed; p->pos += 4)
   {
      const uint32_t w = in->code[(p->pos - in->lower) / 4];
      if (p->pos != addr && (in->begins(in->user, p->pos) & 1))
         break;
      p->pattern = in->pattern(in->user, p->pos, &p->writes);
      if (!w || p->pattern >= SPU_CG_NOT_HERE)
      {
         p->refused = 1;
         return;
      }
      p->op = w << 24 | (w & 0xFF00) << 8 | (w >> 8 & 0xFF00) | w >> 24;
      if (p->pattern == SPU_CG_WRITES_16)
         scg_put_16(p);
      else if (!scg_other(p, p->op) && !scg_with_10(p, p->op) && !scg_with_16(p, p->op) && !scg_four(p, p->op))
      {
         /* No instruction, or one nobody has seen used */
         scg_put_pc(p, p->pos);
         scg_seen(p);
         scg_call(p, CG_VOID, SPU_CG_UNKNOWN, p->thread, scg_num(p, CG_I32, p->op), CG_NO);
      }
   }
   if (p->ended || p->refused)
      return;
   /* Into the next one */
   if (p->pos == addr)
   {
      p->refused = 1;
      return;
   }
   i      = p->pos & 0x3FFFC;
   p->pos -= 4;
   scg_leave_for(p, i);
}

/* ---- what is stored for nothing ---- */

static void scg_events_of(const struct scg_event *ev, uint32_t *set, int all)
{
   if (ev->ev_reg == SCG_ALL)
      memset(set, all ? 0xFF : 0, SCG_SETS * sizeof(*set));
   else if (ev->ev_reg == SCG_DMA)
      set[4] |= 0xF;
   else if (ev->ev_store == 1)
      set[ev->ev_reg / 32] &= ~(1u << ev->ev_reg % 32);
   else if (!ev->ev_store)
      set[ev->ev_reg / 32] |= 1u << ev->ev_reg % 32;
}

/* The registers somebody can look at in memory after block b */
static void scg_live_after(const struct spu_cg *p, uint32_t b, uint32_t *set)
{
   const struct cg_ins *last = &p->f->ins[p->f->blocks[b].block_end - 1];
   uint32_t i;

   memset(set, 0xFF, SCG_SETS * sizeof(*set));
   if (last->ins_op == CG_BR || last->ins_op == CG_CONDBR)
   {
      const uint32_t *one = p->live[last->ins_op == CG_BR ? last->ins_a : last->ins_b].live_in;
      const uint32_t *other = p->live[last->ins_op == CG_BR ? last->ins_a : last->ins_c].live_in;
      for (i = 0; i < SCG_SETS; i++)
         set[i] = one[i] | other[i];
   }
}

/* A store nobody can see is none; and one that only matters on one of two
 * ways from its block is done on that. (count: the blocks there are, in the
 * order they were made) */
static void scg_stores(struct spu_cg *p)
{
   struct cg_function *f = p->f;
   const uint32_t count  = f->blocks_size;
   uint32_t b, i, e, k, set[SCG_SETS];
   void *data = p->live;
   int again;

   if (!scg_room(p, &data, &p->live_room, count, sizeof(*p->live)))
      return;
   p->live = (struct scg_live*)data;
   memset(p->live, 0, count * sizeof(*p->live));
   /* (each block's are after each other, but the blocks in no order) */
   for (b = 0; b < count; b++)
   {
      uint32_t low = 0, high = p->events_size;
      while (low < high)
      {
         const uint32_t mid = low + (high - low) / 2;
         if (p->events[mid].ev_ins < f->blocks[b].block_first)
            low = mid + 1;
         else
            high = mid;
      }
      p->live[b].live_first = low;
      while (low < p->events_size && p->events[low].ev_ins < f->blocks[b].block_end)
         low++;
      p->live[b].live_end = low;
   }
   do
   {
      again = 0;
      for (b = count; b-- > 0; )
      {
         struct scg_live *live = &p->live[b];
         scg_live_after(p, b, set);
         for (e = live->live_end; e-- > live->live_first; )
            scg_events_of(&p->events[e], set, 1);
         for (i = 0; i < SCG_SETS; i++)
         {
            again           |= set[i] != live->live_in[i];
            live->live_in[i] = set[i];
         }
      }
   } while (again);

   for (b = 0; b < count; b++)
   {
      const uint32_t end = f->blocks[b].block_end - 1;
      uint32_t to[2], gone[SCG_SETS];

      scg_live_after(p, b, set);
      memset(gone, 0, sizeof(gone));
      to[0] = f->ins[end].ins_op == CG_CONDBR ? f->ins[end].ins_b : CG_NO;
      to[1] = f->ins[end].ins_op == CG_CONDBR ? f->ins[end].ins_c : CG_NO;
      for (e = p->live[b].live_end; e-- > p->live[b].live_first; )
      {
         struct scg_event *ev = &p->events[e];
         const uint32_t reg   = ev->ev_reg;
         if (ev->ev_store == 1 && !(set[reg / 32] >> reg % 32 & 1))
         {
            scg_remove(p, ev->ev_ins);
            ev->ev_store = 2;
            continue;
         }
         if (ev->ev_store == 1 && to[0] != CG_NO && to[0] != to[1] && reg != 1 && !(gone[reg / 32] >> reg % 32 & 1)
               && ((p->live[to[0]].live_in[reg / 32] ^ p->live[to[1]].live_in[reg / 32]) >> reg % 32 & 1))
            ev->ev_store = (uint8_t)(3 + !(p->live[to[0]].live_in[reg / 32] >> reg % 32 & 1));
         if (reg == SCG_ALL)
            memset(gone, 0xFF, sizeof(gone));
         else if (reg == SCG_DMA)
            gone[4] |= 0xF;
         else
            gone[reg / 32] |= 1u << reg % 32;
         if (ev->ev_store < 3)
            scg_events_of(ev, set, 1);
         else
            set[reg / 32] &= ~(1u << reg % 32);
      }
      for (k = 0; k < 2; k++)
      {
         uint32_t edge = CG_NO;
         for (e = p->live[b].live_first; e < p->live[b].live_end; e++)
         {
            struct cg_ins store;
            if (p->events[e].ev_store != 3 + k)
               continue;
            if (edge == CG_NO)
            {
               edge = scg_block_new(p);
               scg_begin(p, edge);
            }
            store = f->ins[p->events[e].ev_ins];
            i     = cg_add(f, CG_STORE, store.ins_type, store.ins_a, store.ins_b, 0);
            if (f->failed)
               return;
            f->ins[i].ins_flags = store.ins_flags;
            scg_remove(p, p->events[e].ev_ins);
         }
         if (edge == CG_NO)
            continue;
         scg_go(p, to[k]);
         if (f->failed)
            return;
         if (k)
            f->ins[end].ins_c = edge;
         else
            f->ins[end].ins_b = edge;
         for (i = f->blocks[to[k]].block_first; f->ins[i].ins_op == CG_PHI || f->ins[i].ins_op == CG_CONST; i++)
            for (e = 0; f->ins[i].ins_op == CG_PHI && e < f->ins[i].ins_count; e++)
               if (f->lists[f->ins[i].ins_c + e * 2] == b)
                  f->lists[f->ins[i].ins_c + e * 2] = edge;
      }
   }
}

/* Blocks get their numbers by where they are */
static void scg_in_order(struct spu_cg *p)
{
   struct cg_function *f = p->f;
   const uint32_t count  = f->blocks_size;
   uint32_t *order, *number, b, i, k;
   void *data = p->work;

   if (f->failed || !scg_room(p, &data, &p->work_room, count * 4, sizeof(*p->work)))
      return;
   p->work = (uint32_t*)data;
   order   = p->work;
   number  = order + count;
   for (b = 0; b < count; b++)
   {
      /* (nearly in order already) */
      for (i = b; i && f->blocks[order[i - 1]].block_first > f->blocks[b].block_first; i--)
         order[i] = order[i - 1];
      order[i] = b;
   }
   for (b = 0; b < count; b++)
      number[order[b]] = b;
   for (i = 0; i < f->ins_size; i++)
   {
      struct cg_ins *ins = &f->ins[i];
      if (ins->ins_op == CG_BR)
         ins->ins_a = number[ins->ins_a];
      else if (ins->ins_op == CG_CONDBR)
      {
         ins->ins_b = number[ins->ins_b];
         ins->ins_c = number[ins->ins_c];
      }
      else if (ins->ins_op == CG_PHI)
         for (k = 0; k < ins->ins_count; k++)
            if (f->lists[ins->ins_c + k * 2] < count)
               f->lists[ins->ins_c + k * 2] = number[f->lists[ins->ins_c + k * 2]];
   }
   for (b = 0; b < count; b++)
   {
      order[count * 2 + b * 2]     = f->blocks[order[b]].block_first;
      order[count * 2 + b * 2 + 1] = f->blocks[order[b]].block_end;
   }
   for (b = 0; b < count; b++)
   {
      f->blocks[b].block_first = order[count * 2 + b * 2];
      f->blocks[b].block_end   = order[count * 2 + b * 2 + 1];
   }
}

/* ---- functions ---- */

static struct scg_made *scg_function(struct spu_cg *p, uint32_t symbol, int inside, int convention)
{
   void *data = p->made;
   struct scg_made *made;

   if (!scg_room(p, &data, &p->made_room, p->made_size + 1, sizeof(*p->made)))
      return NULL;
   p->made = (struct scg_made*)data;
   for (; p->made_ready <= p->made_size; p->made_ready++)
      cg_init(&p->made[p->made_ready].made_code);
   made              = &p->made[p->made_size++];
   made->made_symbol = symbol;
   made->made_inside = inside;
   p->f              = &made->made_code;
   cg_reset(p->f, convention);
   p->blocks_size = p->notes_size = p->events_size = p->exits_size = p->ways_size = p->arounds_size = 0;
   scg_begin(p, scg_block_new(p));
   p->thread = cg_add(p->f, CG_ARG, CG_I64, 0, 0, 0);
   return made;
}

/* Where a way comes from: to there by way of a new block, which begins now.
 * 0: it does not go there once */
static int scg_detour(struct spu_cg *p, uint32_t from, uint32_t to)
{
   struct cg_ins *ins = &p->f->ins[p->f->blocks[from].block_end - 1];
   uint32_t *place, block;

   if (ins->ins_op == CG_BR && ins->ins_a == to)
      place = &ins->ins_a;
   else if (ins->ins_op == CG_CONDBR && ins->ins_b != ins->ins_c && (ins->ins_b == to || ins->ins_c == to))
      place = ins->ins_b == to ? &ins->ins_b : &ins->ins_c;
   else
      return 0;
   block = p->f->blocks_size;
   *place = block;
   if (scg_block_new(p) != block)
      return 0;
   scg_begin(p, block);
   return 1;
}

/* The next way to block b, but for the one from where the function begins:
 * NULL when there are no more */
static struct scg_way_on *scg_way_at(struct spu_cg *p, uint32_t b, uint32_t *at)
{
   for (; *at < p->ways_size; ++*at)
      if (p->ways[*at].way_to == b)
         return &p->ways[(*at)++];
   return NULL;
}

/* Phis of doubles, for those of p->arounds that can be: where one that comes
 * around is there as doubles. The others that come in are made that on their
 * way. start: what the first block has from where the function begins, which
 * is the block *begins now */
static void scg_go_around(struct spu_cg *p, uint32_t first, const uint32_t *start, uint32_t *begins)
{
   struct cg_function *f = p->f;
   const uint32_t parts  = SCG_WIDE_TYPE(p) == CG_V256 ? 1 : 2;
   uint32_t n, i, k;

   for (n = 0; n < p->arounds_size && !p->refused && !f->failed; n++)
   {
      const uint32_t phi = p->arounds[n].ar_phi;
      const struct scg_note *note = scg_is(p, phi, SCG_IS_AROUND);
      const uint32_t b = note->note_a, reg = note->note_b, room = note->note_c, to = p->blocks[b].blk_first;
      struct scg_way_on *way;
      uint32_t at = 0, count = b == first, good = 1, list;

      if (!f->ins[room].ins_a)
      {
         /* Not looked at yet: 1 is no, 2 is yes */
         while (good && (way = scg_way_at(p, b, &at)) != NULL)
         {
            const struct scg_block *from = &p->blocks[way->way_own];
            const uint32_t v = from->blk_regs[reg];
            const struct cg_ins *ins = &f->ins[f->blocks[way->way_from != CG_NO ? way->way_from : from->blk_end].block_end - 1];
            count++;
            good = v != CG_NO && ((ins->ins_op == CG_BR && ins->ins_a == to)
                  || (ins->ins_op == CG_CONDBR && ins->ins_b != ins->ins_c && (ins->ins_b == to || ins->ins_c == to)));
            if (good && from->blk_addr >= p->blocks[b].blk_addr)
               good = v == phi || scg_is(p, v, SCG_IS_WIDE) || scg_is(p, v, SCG_IS_AROUND);
         }
         f->ins[room].ins_a = 1;
         list = good ? cg_list_room(f, count * 2 * parts) : CG_NO;
         if (list != CG_NO)
         {
            for (k = 0; k < parts; k++)
            {
               f->ins[room + k].ins_op    = CG_PHI;
               f->ins[room + k].ins_type  = (uint8_t)SCG_WIDE_TYPE(p);
               f->ins[room + k].ins_aux   = 0;
               f->ins[room + k].ins_a     = 2;
               f->ins[room + k].ins_c     = list + count * 2 * k;
               f->ins[room + k].ins_count = count;
            }
            at = i = 0;
            if (b == first)
            {
               struct scg_wide wide;
               if (!scg_detour(p, *begins, to))
               {
                  p->refused = 1;
                  return;
               }
               *begins = p->block;
               wide    = scg_widen(p, start[reg]);
               scg_go(p, to);
               for (k = 0; k < parts; k++)
                  f->lists[list + count * 2 * k + 1] = wide.wide_part[k];
               i = 1;
            }
            while (!p->refused && !f->failed && (way = scg_way_at(p, b, &at)) != NULL)
            {
               const struct scg_block *from = &p->blocks[way->way_own];
               const uint32_t v = from->blk_regs[reg];
               struct scg_wide wide;
               if (v == phi)
               {
                  wide.wide_part[0] = room;
                  wide.wide_part[1] = room + 1;
               }
               else if (scg_is(p, v, SCG_IS_WIDE))
                  wide = scg_widen(p, v);
               else
               {
                  if (!scg_detour(p, way->way_from != CG_NO ? way->way_from : from->blk_end, to))
                  {
                     p->refused = 1;
                     return;
                  }
                  way->way_from = p->block;
                  wide          = scg_widen(p, v);
                  scg_go(p, to);
               }
               for (k = 0; k < parts; k++)
                  f->lists[list + count * 2 * k + i * 2 + 1] = wide.wide_part[k];
               i++;
            }
         }
      }
      if (f->ins[room].ins_op == CG_PHI)
         for (k = 0; k < parts; k++)
         {
            struct cg_ins *ins = &f->ins[p->arounds[n].ar_value[k]];
            ins->ins_a = ins->ins_b = ins->ins_c = room + k;
         }
   }
   /* Which blocks those are from: nothing more comes in between */
   for (n = 0; n < p->arounds_size && !p->refused && !f->failed; n++)
   {
      const struct scg_note *note = scg_is(p, p->arounds[n].ar_phi, SCG_IS_AROUND);
      const uint32_t b = note->note_a, room = note->note_c;
      const struct scg_way_on *way;
      uint32_t at = 0;
      if (f->ins[room].ins_op != CG_PHI || !f->ins[room].ins_a)
      {
         f->ins[room].ins_a = 0;
         continue;
      }
      i = 0;
      if (b == first)
      {
         for (k = 0; k < parts; k++)
            f->lists[f->ins[room + k].ins_c] = *begins;
         i = 1;
      }
      for (; (way = scg_way_at(p, b, &at)) != NULL; i++)
         for (k = 0; k < parts; k++)
            f->lists[f->ins[room + k].ins_c + i * 2] = way->way_from != CG_NO ? way->way_from : p->blocks[way->way_own].blk_end;
      for (k = 0; k < parts; k++)
         f->ins[room + k].ins_a = 0;
   }
}

static void scg_chunk(struct spu_cg *p, uint32_t addr)
{
   struct cg_function *f;
   uint32_t i, b, first;

   if (!scg_function(p, scg_chunk_symbol(p, addr), 1, CG_CALL_GHC))
      return;
   f        = p->f;
   p->chunk = addr;
   p->ls    = cg_add(f, CG_ARG, CG_I64, 1, 0, 0);
   p->base  = cg_add(f, CG_ARG, CG_I32, 2, 0, 0);
   for (i = 0; i < SPU_CG_REGS * 2; i++)
   {
      const uint32_t v = cg_add_aux(f, CG_CONST, CG_NOTHING, CG_I64, 0, 0, 0);
      if (!i)
         p->place[0] = v;
   }
   if (f->failed)
      return;

   /* The registers its first block has from here as well as from itself */
   p->own = 0;
   first  = scg_add_block(p, addr);
   if (p->refused || f->failed)
      return;
   for (i = 0; i < SPU_CG_REGS; i++)
      if (p->blocks[first].blk_info.preds_count && p->blocks[first].blk_info.inf_origin[i] > SPU_CG_BEFORE)
         p->blocks[first].blk_regs[i] = scg_reg_load(p, i);
   {
      uint32_t start[SPU_CG_REGS], begins = 0;
      memcpy(start, p->blocks[first].blk_regs, sizeof(start));
      memset(p->blocks[first].blk_regs, 0xFF, sizeof(start));
      scg_say_where(p, addr >> 2);
      scg_go(p, p->blocks[first].blk_first);

      for (b = 0; b < p->blocks_size && !p->refused && !f->failed; b++)
         scg_own_block(p, b);
      if (p->refused || f->failed)
         return;

      /* All there is to come from where is known now */
      if (p->arounds_size)
         scg_go_around(p, first, start, &begins);
      if (p->refused || f->failed)
         return;
      for (i = 0; i < SPU_CG_REGS; i++)
         if (p->blocks[first].blk_phis[i] != CG_NO)
            cg_phi_set(f, p->blocks[first].blk_phis[i], 0, begins, start[i]);
      p->blocks[first].blk_ways = 1;
   }
   for (b = 0; b < p->ways_size; b++)
   {
      const struct scg_way_on *way = &p->ways[b];
      const struct scg_block *from = &p->blocks[way->way_own];
      struct scg_block *to         = &p->blocks[way->way_to];
      for (i = 0; i < SPU_CG_REGS; i++)
         if (to->blk_phis[i] != CG_NO)
         {
            if (to->blk_ways >= f->ins[to->blk_phis[i]].ins_count)
            {
               p->refused = 1;
               return;
            }
            cg_phi_set(f, to->blk_phis[i], to->blk_ways, way->way_from != CG_NO ? way->way_from : from->blk_end, from->blk_regs[i]);
         }
      to->blk_ways++;
   }
   for (b = 0; b < p->blocks_size; b++)
      for (i = 0; i < SPU_CG_REGS; i++)
         if (p->blocks[b].blk_phis[i] != CG_NO)
            f->ins[p->blocks[b].blk_phis[i]].ins_count = p->blocks[b].blk_ways;
   scg_stores(p);
   scg_in_order(p);
}

/* To the function at pc, all of them being known: what is no function's
 * beginning is looked for outside */
static void scg_whole_table(struct spu_cg *p)
{
   const uint32_t count = p->in->code_count, null = scg_symbol(p, "__spu-null", 10);
   uint32_t table, at, i;

   cg_object_inside(p->object, null);
   if (!scg_function(p, null, 1, CG_CALL_GHC))
      return;
   p->ls = cg_add(p->f, CG_ARG, CG_I64, 1, 0, 0);
   scg_tail_dispatch(p);

   if (!scg_function(p, p->symbol_table, 1, CG_CALL_GHC))
      return;
   p->ls   = cg_add(p->f, CG_ARG, CG_I64, 1, 0, 0);
   p->base = cg_add(p->f, CG_ARG, CG_I32, 2, 0, 0);
   table   = cg_data_symbols(p->f, count);
   if (p->f->failed)
      return;
   for (i = 0; i < count; i++)
      cg_data_symbol(p->f, table, i, null);
   for (i = 0; i < p->chunks_size; i++)
      cg_data_symbol(p->f, table, (p->chunks[i] - p->in->lower) / 4, scg_chunk_symbol(p, p->chunks[i]));
   at = scg_two(p, CG_SUB, scg_read(p, CG_I32, SPU_CG_AT_PC), p->base);
   at = scg_by(p, CG_SHL, scg_zext(p, CG_I64, at), 1);
   scg_tail_to(p, scg_load(p, CG_I64, scg_two(p, CG_ADD, table, at), 0), p->base);
}

/* Looks at the state, and does not come back when the thread is to stop */
static void scg_test_state(struct spu_cg *p)
{
   uint32_t yes, no;

   if (!scg_function(p, p->symbol_check, 1, CG_CALL_KEEPS))
      return;
   yes = scg_block_new(p);
   no  = scg_block_new(p);
   scg_branch(p, scg_call(p, CG_I1, SPU_CG_CHECK_STATE, p->thread, CG_NO, CG_NO), yes, no, 0);
   scg_begin(p, yes);
   scg_call(p, CG_VOID, SPU_CG_ESCAPE, p->thread, CG_NO, CG_NO);
   scg_return(p);
   scg_begin(p, no);
   scg_return(p);
}

static uint32_t scg_wide(struct spu_cg *p, int op, int type, uint32_t a, uint32_t b)
{
   return cg_add_aux(p->f, CG_V2, op, type, a, b, 0);
}

/* Whether the code is still what this was made of: goes to one or the other */
static uint32_t scg_check_code(struct spu_cg *p, uint32_t same, uint32_t other)
{
   const struct spu_cg_input *in = p->in;
   const uint32_t start = in->lower, end = start + in->code_count * 4;
   const int type      = in->has & CG_HAS_AVX2 ? CG_V256 : CG_V128;
   const uint32_t each = type == CG_V256 ? 32 : 16;
   uint32_t from = start, at, i, k, rounds = 0, turn = 0, sum[2][4], have[2], stride, exact, words[16], v, loop_end;

   if (in->code_count <= 2)
   {
      const uint32_t place = scg_two(p, CG_ADD, p->ls, scg_zext(p, CG_I64, p->base));
      if (in->code_count == 1)
         v = scg_compare_to(p, CG_NE, scg_load(p, CG_I32, place, SCG_LOCAL), in->code[0]);
      else
         v = scg_compare_to(p, CG_NE, scg_load(p, CG_I64, place, SCG_LOCAL), (uint64_t)in->code[1] << 32 | in->code[0]);
      scg_branch(p, v, other, same, CG_RARE_B);
      return 0;
   }
   while (from < end && !scg_code_word(in, from))
      from += 4;
   at      = scg_two(p, CG_ADD, p->ls, scg_zext(p, CG_I64, scg_by(p, CG_AND, scg_pc(p, from), 0x3FFFC)));
   exact   = end - from < 192 || (in->flags & SPU_CG_EXACT_CHECK);
   stride  = !exact || (in->flags & SPU_CG_AVX512) ? 64 : in->flags & SPU_CG_AVX ? 32 : 16;
   have[0] = have[1] = 0;
   i       = from;

   /* What is long goes around, 16 times 64 bytes at once */
   loop_end = from + (end - from) / 1024 * 1024;
   if (!exact && loop_end - from >= 2048)
   {
      for (k = from; k < loop_end && scg_code_word(in, k); k += 4)
         ;
      if (k == loop_end)
      {
         const uint32_t before = p->block, loop = scg_block_new(p), next = scg_block_new(p);
         const uint32_t zero64 = scg_num(p, CG_I64, 0), parts = 64 / each;
         uint32_t zeros[8], none, offset, phis[2][4], place;
         memset(zeros, 0, sizeof(zeros));
         none = cg_vconst(p->f, type, zeros);
         scg_go(p, loop);
         scg_begin(p, loop);
         offset = cg_phi(p->f, CG_I64, 2);
         for (turn = 0; turn < 2; turn++)
            for (k = 0; k < parts; k++)
               sum[turn][k] = phis[turn][k] = cg_phi(p->f, type, 2);
         place = scg_two(p, CG_ADD, at, offset);
         for (i = 0; i < 16; i++)
            for (k = 0; k < parts; k++)
               sum[i & 1][k] = scg_wide(p, CG_ADD_32, type, sum[i & 1][k],
                     scg_load(p, type, scg_by(p, CG_ADD, place, i * 64 + k * each), SCG_LOCAL));
         v = scg_by(p, CG_ADD, offset, 1024);
         cg_phi_set(p->f, offset, 0, before, zero64);
         cg_phi_set(p->f, offset, 1, loop, v);
         for (turn = 0; turn < 2; turn++)
            for (k = 0; k < parts; k++)
            {
               cg_phi_set(p->f, phis[turn][k], 0, before, none);
               cg_phi_set(p->f, phis[turn][k], 1, loop, sum[turn][k]);
            }
         scg_branch(p, scg_compare_to(p, CG_ULT, v, loop_end - from), loop, next, 0);
         scg_begin(p, next);
         have[0] = have[1] = 1;
         rounds  = (loop_end - from) / 64;
         turn    = 0;
         i       = loop_end;
      }
      else
         i = from;
   }

   for (; i < end; i += stride)
   {
      uint32_t parts = (stride + each - 1) / each, holes = 0, data = 0, mask[16];
      const int part_type  = stride < each ? CG_V128 : type;
      const uint32_t size  = part_type == CG_V256 ? 32 : 16;
      parts = stride / size;
      for (k = 0; k < stride / 4; k++)
      {
         words[k] = scg_code_word(in, i + k * 4);
         mask[k]  = words[k] ? 0xFFFFFFFFu : 0;
         holes   |= !words[k];
         data    |= words[k];
      }
      if (!data)
         continue;
      for (k = 0; k < parts; k++)
      {
         v = scg_load(p, part_type, scg_by(p, CG_ADD, at, i - from + k * size), SCG_LOCAL);
         if (holes)
            v = scg_wide(p, CG_AND_X, part_type, v, cg_vconst(p->f, part_type, mask + k * size / 4));
         if (exact)
            v = scg_wide(p, CG_XOR_X, part_type, v, cg_vconst(p->f, part_type, words + k * size / 4));
         sum[turn][k] = have[turn] ? scg_wide(p, exact ? CG_OR_X : CG_ADD_32, part_type, sum[turn][k], v) : v;
      }
      have[turn] = 1;
      turn      ^= 1;
      rounds++;
   }
   {
      const int part_type  = stride < each ? CG_V128 : type;
      const uint32_t size  = part_type == CG_V256 ? 32 : 16, parts = stride / size;
      uint32_t total[16], all = CG_NO;
      memset(total, 0, sizeof(total));
      for (k = 0; !exact && k < in->code_count; k++)
         total[k % 16] += in->code[k];
      if (!have[0] && !have[1])
      {
         p->refused = 1;
         return 0;
      }
      for (k = 0; k < parts; k++)
      {
         v = have[0] && have[1] ? scg_wide(p, exact ? CG_OR_X : CG_ADD_32, part_type, sum[0][k], sum[1][k]) : sum[have[0] ? 0 : 1][k];
         if (!exact)
            v = scg_wide(p, CG_XOR_X, part_type, v, cg_vconst(p->f, part_type, total + k * size / 4));
         all = all == CG_NO ? v : scg_wide(p, CG_OR_X, part_type, all, v);
      }
      v = cg_add_aux(p->f, CG_VTEST, 0, CG_I1, all, 0, 0);
   }
   scg_branch(p, v, same, other, CG_RARE_C);
   return rounds;
}

/* Where the program is begun: whether it is to run, and is this one */
static void scg_begins(struct spu_cg *p)
{
   uint32_t third, test, same, other, stop, rounds, v;

   if (!scg_function(p, scg_symbol(p, p->in->name, p->in->name_length), 0, CG_CALL_GHC))
      return;
   p->ls   = cg_add(p->f, CG_ARG, CG_I64, 1, 0, 0);
   third   = cg_add(p->f, CG_ARG, CG_I64, 2, 0, 0);
   p->base = scg_read(p, CG_I32, SPU_CG_AT_PC);
   test    = scg_block_new(p);
   same    = scg_block_new(p);
   stop    = scg_block_new(p);
   other   = p->in->flags & SPU_CG_UNCHECKED ? stop : scg_block_new(p);
   scg_branch(p, scg_compare_to(p, CG_NE, scg_read(p, CG_I32, SPU_CG_AT_STATE), 0), stop, test, CG_RARE_B);
   scg_begin(p, test);
   if (p->in->flags & SPU_CG_UNCHECKED)
   {
      scg_go(p, same);
      rounds = 0;
   }
   else
   {
      scg_say_where(p, 0);
      rounds = scg_check_code(p, same, other);
   }
   scg_begin(p, same);
   v = scg_field(p, SPU_CG_AT_COUNTER);
   scg_store(p, v, scg_by(p, CG_ADD, scg_load(p, CG_I64, v, SCG_THREAD), rounds), SCG_THREAD);
   scg_tail(p, scg_chunk_symbol(p, p->in->lower), p->base);
   scg_begin(p, stop);
   scg_call(p, CG_VOID, SPU_CG_ESCAPE, p->thread, CG_NO, CG_NO);
   scg_return(p);
   if (p->in->flags & SPU_CG_UNCHECKED)
   {
      scg_in_order(p);
      return;
   }
   scg_begin(p, other);
   v = scg_field(p, SPU_CG_AT_FAILURE);
   scg_store(p, v, scg_by(p, CG_ADD, scg_load(p, CG_I64, v, SCG_THREAD), 1), SCG_THREAD);
   scg_tail(p, scg_host(p, SPU_CG_DISPATCH), third);
   scg_in_order(p);
}

struct spu_cg *spu_cg_new(void)
{
   return (struct spu_cg*)calloc(1, sizeof(struct spu_cg));
}

void spu_cg_free(struct spu_cg *p)
{
   uint32_t i;
   if (!p)
      return;
   for (i = 0; i < p->made_ready; i++)
      cg_free(&p->made[i].made_code);
   free(p->made);
   free(p->blocks);
   free(p->notes);
   free(p->events);
   free(p->ways);
   free(p->arounds);
   free(p->exits);
   free(p->chunks);
   free(p->work);
   free(p->live);
   free(p);
}

int spu_cg_translate(struct spu_cg *p, struct cg_object *object, const struct spu_cg_input *in)
{
   uint32_t i;

   p->object      = object;
   p->in          = in;
   p->made_size   = 0;
   p->chunks_size = 0;
   p->refused     = 0;
   p->patches     = 0;
   p->hosts       = 0;
   p->uses_check  = 0;
   p->uses_table  = 0;
   if (!in->code_count || !(in->has & CG_HAS_SSE41)
         || ((in->flags & SPU_CG_FMA) && !(in->has & CG_HAS_FMA)) || ((in->flags & SPU_CG_AVX512) && !(in->has & CG_HAS_AVX512))
         || ((in->flags & SPU_CG_AVX512_ICL) && !(in->has & CG_HAS_VBMI)) || ((in->flags & SPU_CG_GFNI) && !(in->has & CG_HAS_GFNI))
         || ((in->flags & SPU_CG_VNNI) && !(in->has & (CG_HAS_VNNI | CG_HAS_AVXVNNI))))
      return 0;
   p->symbol_check = scg_symbol(p, "spu_test_state", 14);
   cg_object_inside(object, p->symbol_check);
   if (in->flags & SPU_CG_WHOLE)
   {
      p->symbol_table = scg_symbol(p, "__spu-table", 11);
      cg_object_inside(object, p->symbol_table);
   }
   scg_begins(p);
   for (i = 0; i < p->chunks_size && !p->refused && !p->f->failed; i++)
      scg_chunk(p, p->chunks[i]);
   if (!p->refused && !p->f->failed && p->uses_check)
      scg_test_state(p);
   if (!p->refused && !p->f->failed && p->uses_table)
      scg_whole_table(p);
   for (i = 0; i < p->made_size; i++)
      p->refused |= p->made[i].made_code.failed;
   return !p->refused;
}

uint32_t spu_cg_count(const struct spu_cg *p)
{
   return p->made_size;
}

struct cg_function *spu_cg_function(struct spu_cg *p, uint32_t number, uint32_t *symbol, int *inside)
{
   *symbol = p->made[number].made_symbol;
   *inside = p->made[number].made_inside;
   return &p->made[number].made_code;
}

uint32_t spu_cg_patchpoints(const struct spu_cg *p)
{
   return p->patches;
}

int spu_cg_calls(const struct spu_cg *p, int host)
{
   return (int)(p->hosts >> host & 1);
}
