/* PPU code for the code generator: see ppu_cg.h. C89.
 *
 * A function is a line of blocks. On the way are places it is left from, each
 * a block of its own that nothing comes back from; no value made in one is
 * used outside of it. */

#include <string.h>

#include "ppu_cg.h"

/* The registers in the order they are in ppu_thread, from its first GPR on */
enum
{
   PCG_GPR = 0, PCG_FPR = 32, PCG_VR = 64, PCG_CR = 96, PCG_FPSCR = 128,
   PCG_LR = 160, PCG_CTR, PCG_VRSAVE, PCG_CIA, PCG_SO, PCG_OV, PCG_CA, PCG_CNT, PCG_NJ, PCG_SAT, PCG_JM_MASK,
   PCG_REGS
};

#define PCG_THREAD CG_MEM_KIND_IS(2)
#define PCG_GUEST  CG_MEM_KIND_IS(3)

struct pcg
{
   struct cg_function        *f;
   struct cg_object          *object;
   const struct ppu_cg_input *in;

   uint32_t exec, thread, seg0, base;   /* the arguments */
   uint32_t block;                      /* where it goes now */
   uint32_t at;                         /* the instruction, from the first on */
   uint64_t addr;                       /* and where it is */
   uint32_t op;

   uint32_t rel_next;
   const struct ppu_cg_reloc *rel;      /* the instruction's, until it is done */

   int      side;                       /* in a block that is left */
   int      ended;
   int      left;                       /* something is not done here */
   int      mmio;                       /* as far as is known */
   int      calls_ctr, calls_lr;         /* somewhere */

   uint32_t jump_to;                    /* of this address, */
   uint32_t jump_code, jump_seg;        /* what is called, and its segment */

   uint32_t regs[PCG_REGS];             /* values, or CG_NO */
   uint32_t pend[PCG_REGS];             /* the store of it that another would replace */
   uint32_t place[PCG_REGS];            /* its address */
};

/* Fields, by their first bit as PowerPC counts them */
#define PCG_BITS(op, first, count) ((op) >> (32 - (first) - (count)) & ((1u << (count)) - 1))
#define PCG_RD(op)   PCG_BITS(op, 6, 5)
#define PCG_RA(op)   PCG_BITS(op, 11, 5)
#define PCG_RB(op)   PCG_BITS(op, 16, 5)
#define PCG_RC(op)   PCG_BITS(op, 21, 5)
#define PCG_REC(op)  ((op) & 1u)
#define PCG_OE(op)   PCG_BITS(op, 21, 1)
#define PCG_CRFD(op) PCG_BITS(op, 6, 3)
#define PCG_L10(op)  PCG_BITS(op, 10, 1)
#define PCG_L11(op)  PCG_BITS(op, 11, 1)
#define PCG_CRM(op)  PCG_BITS(op, 12, 8)
#define PCG_U16(op)  ((op) & 0xFFFFu)
#define PCG_S16(op)  ((uint64_t)(((int64_t)((op) & 0xFFFFu) ^ 0x8000) - 0x8000))
#define PCG_SH64(op) (PCG_BITS(op, 30, 1) << 5 | PCG_BITS(op, 16, 5))
#define PCG_MBE64(op) (PCG_BITS(op, 26, 1) << 5 | PCG_BITS(op, 21, 5))

#define PCG_ALL (~(uint64_t)0)

static uint32_t pcg_word(const struct pcg *p, uint32_t at)
{
   const uint8_t *b = p->in->code + at;
   return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

/* ---- whole numbers ---- */

static unsigned int pcg_width(int type)
{
   static const uint8_t bits[] = { 0, 1, 8, 16, 32, 64 };
   return type <= CG_I64 ? bits[type] : 0;
}

static int pcg_type(const struct pcg *p, uint32_t v)
{
   return p->f->failed ? CG_I64 : p->f->ins[v].ins_type;
}

static int pcg_known(const struct pcg *p, uint32_t v, uint64_t *number)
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

static int64_t pcg_signed(uint64_t n, unsigned int bits)
{
   const uint64_t top = (uint64_t)1 << (bits - 1);
   return (int64_t)((n ^ top) - top);
}

static uint32_t pcg_num(struct pcg *p, int type, uint64_t number)
{
   return cg_const(p->f, type, number);
}

/* a op b, or the number that is when both are */
static uint32_t pcg_two(struct pcg *p, int op, uint32_t a, uint32_t b)
{
   const int type          = pcg_type(p, a);
   const unsigned int bits = pcg_width(type);
   uint64_t x = 0, y = 0;
   const int known_a = pcg_known(p, a, &x), known_b = pcg_known(p, b, &y);

   if (known_a && known_b)
   {
      switch (op)
      {
         case CG_ADD: return pcg_num(p, type, x + y);
         case CG_SUB: return pcg_num(p, type, x - y);
         case CG_MUL: return pcg_num(p, type, x * y);
         case CG_AND: return pcg_num(p, type, x & y);
         case CG_OR:  return pcg_num(p, type, x | y);
         case CG_XOR: return pcg_num(p, type, x ^ y);
         case CG_SHL:
            if (y < bits)
               return pcg_num(p, type, x << y);
            break;
         case CG_LSHR:
            if (y < bits)
               return pcg_num(p, type, x >> y);
            break;
         case CG_ASHR:
            if (y < bits)
            {
               const int64_t s = pcg_signed(x, bits);
               return pcg_num(p, type, s < 0 ? ~(~(uint64_t)s >> y) : (uint64_t)s >> y);
            }
            break;
         default: break;
      }
   }
   else if (known_b && !y && (op == CG_ADD || op == CG_SUB || op == CG_OR || op == CG_XOR || op == CG_SHL || op == CG_LSHR || op == CG_ASHR))
      return a;
   return cg_add(p->f, op, type, a, b, 0);
}

static uint32_t pcg_by(struct pcg *p, int op, uint32_t a, uint64_t number)
{
   uint64_t x;

   /* (of the numbers that change nothing not even one is made) */
   if (!number && op != CG_AND && op != CG_MUL && !pcg_known(p, a, &x))
      return a;
   return pcg_two(p, op, a, pcg_num(p, pcg_type(p, a), number));
}

static uint32_t pcg_not(struct pcg *p, uint32_t a)
{
   return pcg_by(p, CG_XOR, a, PCG_ALL);
}

static uint32_t pcg_negative(struct pcg *p, uint32_t a)
{
   return pcg_two(p, CG_SUB, pcg_num(p, pcg_type(p, a), 0), a);
}

static uint32_t pcg_extend(struct pcg *p, int op, int type, uint32_t a)
{
   const int from = pcg_type(p, a);
   uint64_t x;

   if (from == type)
      return a;
   if (pcg_known(p, a, &x))
      return pcg_num(p, type, op == CG_SEXT ? (uint64_t)pcg_signed(x, pcg_width(from)) : x);
   return cg_add(p->f, op, type, a, 0, 0);
}

static uint32_t pcg_zext(struct pcg *p, int type, uint32_t a)
{
   return pcg_extend(p, CG_ZEXT, type, a);
}

static uint32_t pcg_sext(struct pcg *p, int type, uint32_t a)
{
   return pcg_extend(p, CG_SEXT, type, a);
}

static uint32_t pcg_trunc(struct pcg *p, int type, uint32_t a)
{
   uint64_t x;

   if (pcg_type(p, a) == type)
      return a;
   if (pcg_known(p, a, &x))
      return pcg_num(p, type, x);
   return cg_add(p->f, CG_TRUNC, type, a, 0, 0);
}

static uint32_t pcg_compare(struct pcg *p, int cond, uint32_t a, uint32_t b)
{
   uint64_t x, y;

   if (pcg_known(p, a, &x) && pcg_known(p, b, &y))
   {
      const unsigned int bits = pcg_width(pcg_type(p, a));
      const int64_t s = pcg_signed(x, bits), t = pcg_signed(y, bits);
      int is = 0;

      switch (cond)
      {
         case CG_ULT: is = x < y; break;
         case CG_UGE: is = x >= y; break;
         case CG_EQ:  is = x == y; break;
         case CG_NE:  is = x != y; break;
         case CG_ULE: is = x <= y; break;
         case CG_UGT: is = x > y; break;
         case CG_SLT: is = s < t; break;
         case CG_SGE: is = s >= t; break;
         case CG_SLE: is = s <= t; break;
         case CG_SGT: is = s > t; break;
         default: break;
      }
      return pcg_num(p, CG_I1, (uint64_t)is);
   }
   return cg_add_aux(p->f, CG_ICMP, cond, CG_I1, a, b, 0);
}

static uint32_t pcg_compare_to(struct pcg *p, int cond, uint32_t a, uint64_t number)
{
   return pcg_compare(p, cond, a, pcg_num(p, pcg_type(p, a), number));
}

static uint32_t pcg_select(struct pcg *p, uint32_t c, uint32_t a, uint32_t b)
{
   uint64_t x;

   if (pcg_known(p, c, &x))
      return x ? a : b;
   return cg_add(p->f, CG_SELECT, pcg_type(p, a), c, a, b);
}

static uint32_t pcg_rotate(struct pcg *p, uint32_t a, uint32_t n)
{
   if (!n)
      return a;
   return pcg_two(p, CG_OR, pcg_by(p, CG_SHL, a, n), pcg_by(p, CG_LSHR, a, pcg_width(pcg_type(p, a)) - n));
}

static uint32_t pcg_rotate_by(struct pcg *p, uint32_t a, uint32_t n)
{
   const uint64_t mask = pcg_width(pcg_type(p, a)) - 1;
   const uint32_t up   = pcg_two(p, CG_SHL, a, pcg_by(p, CG_AND, n, mask));

   return pcg_two(p, CG_OR, up, pcg_two(p, CG_LSHR, a, pcg_by(p, CG_AND, pcg_negative(p, n), mask)));
}

/* A number of 32 bits, twice */
static uint32_t pcg_twice(struct pcg *p, uint32_t a)
{
   const uint32_t v = pcg_zext(p, CG_I64, a);
   return pcg_two(p, CG_OR, v, pcg_by(p, CG_SHL, v, 32));
}

/* ---- memory and registers ---- */

static uint32_t pcg_load(struct pcg *p, int type, uint32_t from, unsigned int flags)
{
   const uint32_t v = cg_add(p->f, CG_LOAD, type, from, 0, 0);

   if (!p->f->failed)
      p->f->ins[v].ins_flags = (uint8_t)flags;
   return v;
}

static uint32_t pcg_store(struct pcg *p, uint32_t to, uint32_t value, unsigned int flags)
{
   int type = pcg_type(p, value);
   uint32_t v;

   if (type == CG_I1)
      value = pcg_zext(p, type = CG_I8, value);
   v = cg_add(p->f, CG_STORE, type, to, value, 0);
   if (!p->f->failed)
      p->f->ins[v].ins_flags = (uint8_t)flags;
   return v;
}

static int pcg_reg_type(uint32_t reg)
{
   if (reg < PCG_FPR)
      return CG_I64;
   if (reg < PCG_VR)
      return CG_F64;
   if (reg < PCG_CR)
      return CG_V128;
   if (reg < PCG_LR)
      return CG_I1;
   switch (reg)
   {
      case PCG_LR:
      case PCG_CTR:     return CG_I64;
      case PCG_VRSAVE:
      case PCG_CIA:
      case PCG_JM_MASK: return CG_I32;
      case PCG_CNT:     return CG_I8;
      case PCG_SAT:     return CG_V128;
      default:          return CG_I1;
   }
}

/* Where it is, from the first GPR on */
static uint32_t pcg_reg_offset(uint32_t reg)
{
   static const uint16_t rest[] = { 1088, 1096, 1104, 1108, 1112, 1113, 1114, 1115, 1116, 1120, 1136 };

   if (reg < PCG_VR)
      return reg * 8;
   if (reg < PCG_CR)
      return 512 + (reg - PCG_VR) * 16;
   if (reg < PCG_LR)
      return 1024 + (reg - PCG_CR);
   return rest[reg - PCG_LR];
}

static uint32_t pcg_reg_place(struct pcg *p, uint32_t reg)
{
   uint32_t v = p->place[reg];

   if (v == CG_NO)
   {
      v = pcg_by(p, CG_ADD, p->thread, p->in->ctx_gpr + pcg_reg_offset(reg));
      if (!p->side)
         p->place[reg] = v;
   }
   return v;
}

static uint32_t pcg_get(struct pcg *p, uint32_t reg)
{
   uint32_t v = p->regs[reg];

   if (v == CG_NO)
   {
      const int type = pcg_reg_type(reg);
      v = pcg_load(p, type == CG_I1 ? CG_I8 : type, pcg_reg_place(p, reg), PCG_THREAD);
      if (type == CG_I1)
         v = pcg_trunc(p, CG_I1, v);
      if (!p->side)
         p->regs[reg] = v;
   }
   return v;
}

/* The store of it that is there and nobody has seen goes */
static void pcg_forget(struct pcg *p, uint32_t reg)
{
   const uint32_t v = p->pend[reg];

   if (v != CG_NO && !p->f->failed)
   {
      memset(&p->f->ins[v], 0, sizeof(p->f->ins[v]));
      p->f->ins[v].ins_op   = CG_CONST;
      p->f->ins[v].ins_type = CG_I64;
      p->f->ins[v].ins_aux  = CG_NOTHING;
   }
   p->pend[reg] = CG_NO;
}

static void pcg_set(struct pcg *p, uint32_t reg, uint32_t value)
{
   pcg_forget(p, reg);
   p->pend[reg] = pcg_store(p, pcg_reg_place(p, reg), value, PCG_THREAD);
   p->regs[reg] = value;
}

/* From here on what is stored stays */
static void pcg_flush(struct pcg *p)
{
   memset(p->pend, 0xFF, sizeof(p->pend));
}

static uint32_t pcg_gpr(struct pcg *p, uint32_t reg)
{
   return pcg_get(p, PCG_GPR + reg);
}

static uint32_t pcg_gpr_low(struct pcg *p, uint32_t reg, int type)
{
   return pcg_trunc(p, type, pcg_get(p, PCG_GPR + reg));
}

static void pcg_set_gpr(struct pcg *p, uint32_t reg, uint32_t value)
{
   pcg_set(p, PCG_GPR + reg, pcg_zext(p, CG_I64, value));
}

static uint32_t pcg_call(struct pcg *p, int type, const char *name, uint32_t a, uint32_t b, uint32_t c)
{
   uint32_t args[3], count = 0;

   if (a != CG_NO)
      args[count++] = a;
   if (b != CG_NO)
      args[count++] = b;
   if (c != CG_NO)
      args[count++] = c;
   return cg_call(p->f, type, CG_CALL_C, 0, cg_object_name(p->object, name, strlen(name)), 0, args, count);
}

/* Where the instruction is, and add */
static uint32_t pcg_here(struct pcg *p, uint32_t add)
{
   const uint32_t v = pcg_num(p, CG_I64, p->addr + add);
   return p->in->relocatable ? pcg_two(p, CG_ADD, v, p->seg0) : v;
}

/* ---- ways out ---- */

/* The function is for somebody else */
static int pcg_not_done(struct pcg *p)
{
   p->left = 1;
   return 1;
}

static void pcg_return(struct pcg *p)
{
   cg_add(p->f, CG_RET, CG_VOID, CG_NO, 0, 0);
   cg_block_finish(p->f, p->block);
   if (!p->side)
      p->ended = 1;
}

/* An instruction the PPU does not have, or one that is not known */
static void pcg_unknown(struct pcg *p)
{
   pcg_flush(p);
   pcg_call(p, CG_VOID, "__error", p->thread, pcg_here(p, 0), pcg_num(p, CG_I32, p->op));
   pcg_return(p);
}

/* The function's last call, there where all of them are called the same way */
static void pcg_tail(struct pcg *p, uint32_t symbol, uint32_t address, uint32_t seg)
{
   uint32_t args[7];

   args[0] = p->exec;
   args[1] = p->thread;
   args[2] = seg;
   args[3] = p->base;
   args[4] = pcg_gpr(p, 0);
   args[5] = pcg_gpr(p, 1);
   args[6] = pcg_gpr(p, 2);
   cg_call(p->f, CG_VOID, CG_CALL_GHC, CG_TAIL, symbol, address, args, 7);
   cg_block_finish(p->f, p->block);
   if (!p->side)
      p->ended = 1;
}

/* What is at an address to be called. Asked for as soon as it is known */
static void pcg_jump_look(struct pcg *p, uint32_t to)
{
   uint32_t v;

   if (p->jump_to == to)
      return;
   p->jump_code = pcg_load(p, CG_I64, pcg_two(p, CG_ADD, p->exec, pcg_by(p, CG_SHL, to, 1)), PCG_GUEST);
   v            = pcg_by(p, CG_ADD, p->exec, p->in->exec_seg_offset);
   v            = pcg_load(p, CG_I16, pcg_two(p, CG_ADD, v, pcg_by(p, CG_LSHR, to, 1)), PCG_GUEST);
   p->jump_seg  = pcg_by(p, CG_SHL, pcg_zext(p, CG_I64, v), 13);
   p->jump_to   = to;
}

static void pcg_jump_value(struct pcg *p, uint32_t to)
{
   /* (as it is wherever it was looked for: that was not on the side) */
   const uint32_t known = p->jump_to, code = p->jump_code, seg = p->jump_seg;

   pcg_store(p, pcg_reg_place(p, PCG_CIA), pcg_trunc(p, CG_I32, to), PCG_THREAD);
   pcg_jump_look(p, to);
   pcg_tail(p, CG_NO, p->jump_code, p->jump_seg);
   if (p->side)
   {
      p->jump_to   = known;
      p->jump_code = code;
      p->jump_seg  = seg;
   }
}

static uint32_t pcg_function_symbol(struct cg_object *object, uint32_t addr)
{
   static const char digits[] = "0123456789abcdef";
   char name[16] = "__0x";
   unsigned int length = 4, shift = 28;

   while (shift && !(addr >> shift))
      shift -= 4;
   for (;; shift -= 4)
   {
      name[length++] = digits[addr >> shift & 15];
      if (!shift)
         break;
   }
   return cg_object_name(object, name, length);
}

static void pcg_jump(struct pcg *p, uint64_t target)
{
   const uint64_t whole = target + p->in->seg_base;

   if (whole >= 0xFFFFFFFFu)
   {
      pcg_call(p, CG_VOID, "__error", p->thread, pcg_here(p, 0), pcg_num(p, CG_I32, p->op));
      pcg_return(p);
   }
   else if (whole >= p->in->seg_first && whole <= p->in->seg_last)
      pcg_tail(p, pcg_function_symbol(p->object, (uint32_t)target), 0, p->seg0);
   else
   {
      const uint32_t v = pcg_num(p, CG_I64, target);
      pcg_jump_value(p, p->in->relocatable ? pcg_two(p, CG_ADD, v, p->seg0) : v);
   }
}

/* One of two blocks from here on: way when cond is, or side, which is where it
 * goes on until pcg_back */
static uint32_t pcg_part(struct pcg *p, uint32_t cond, unsigned int rare)
{
   const uint32_t side = cg_block_new(p->f), way = cg_block_new(p->f);
   const uint32_t v    = cg_add(p->f, CG_CONDBR, CG_VOID, cond, way, side);

   if (!p->f->failed)
      p->f->ins[v].ins_flags = (uint8_t)rare;
   cg_block_finish(p->f, p->block);
   cg_block_begin(p->f, side);
   p->block = side;
   p->side  = 1;
   return way;
}

static void pcg_back(struct pcg *p, uint32_t way)
{
   cg_block_begin(p->f, way);
   p->block = way;
   p->side  = 0;
}

/* Goes on when cond is, or with the next function */
static void pcg_only_if(struct pcg *p, uint32_t cond, unsigned int rare)
{
   pcg_flush(p);
   if (cond != CG_NO)
   {
      const uint32_t way = pcg_part(p, cond, rare);
      pcg_jump(p, p->addr + 4);
      pcg_back(p, way);
   }
}

static void pcg_check(struct pcg *p)
{
   uint32_t args[2], symbol;

   args[0] = p->thread;
   args[1] = pcg_here(p, 0);
   symbol  = cg_object_name(p->object, "__check", 7);
   cg_call(p->f, CG_VOID, CG_CALL_C, CG_TAIL, symbol, 0, args, 2);
   cg_block_finish(p->f, p->block);
}

/* After what can have found that the thread is to stop */
static void pcg_test_aborted(struct pcg *p)
{
   const uint32_t state = pcg_load(p, CG_I32, pcg_by(p, CG_ADD, p->thread, p->in->ctx_state), PCG_THREAD | CG_MEM_VOLATILE);
   const uint32_t way   = pcg_part(p, pcg_compare_to(p, CG_EQ, pcg_by(p, CG_AND, state, p->in->state_leave), 0), CG_RARE_C);

   pcg_check(p);
   pcg_back(p, way);
}

/* ---- the guest's memory ---- */

static uint32_t pcg_guest(struct pcg *p, uint32_t addr)
{
   return pcg_two(p, CG_ADD, p->base, addr);
}

/* As it is there, with its bytes the PPU's way around unless swapped is 0.
 * type: CG_I8 to CG_I64 */
static uint32_t pcg_read(struct pcg *p, uint32_t addr, int type, int swapped)
{
   uint32_t v;

   if (p->mmio && type == CG_I32)
      p->mmio = p->in->may_be_mmio(p->in->user, p->in->seg_base + (uint32_t)p->addr);
   if (p->mmio && type == CG_I32)
   {
      pcg_flush(p);
      pcg_set(p, PCG_CIA, pcg_trunc(p, CG_I32, pcg_here(p, 0)));
      v = pcg_call(p, CG_I32, "__read_maybe_mmio32", p->base, addr, CG_NO);
      pcg_test_aborted(p);
   }
   else
      v = pcg_load(p, type, pcg_guest(p, addr), PCG_GUEST | CG_MEM_VOLATILE);
   return swapped && type != CG_I8 ? cg_add(p->f, CG_BSWAP, type, v, 0, 0) : v;
}

static void pcg_write(struct pcg *p, uint32_t addr, uint32_t value, int swapped)
{
   const int type = pcg_type(p, value);

   if (swapped && type != CG_I8)
      value = cg_add(p->f, CG_BSWAP, type, value, 0, 0);
   if (p->mmio && type == CG_I32 && p->in->may_be_mmio(p->in->user, p->in->seg_base + (uint32_t)p->addr))
   {
      pcg_flush(p);
      pcg_set(p, PCG_CIA, pcg_trunc(p, CG_I32, pcg_here(p, 0)));
      pcg_call(p, CG_VOID, "__write_maybe_mmio32", p->base, addr, value);
      pcg_test_aborted(p);
      return;
   }
   pcg_store(p, pcg_guest(p, addr), value, PCG_GUEST | CG_MEM_VOLATILE);
}

/* ra (0 when it is none) + rb */
static uint32_t pcg_indexed(struct pcg *p)
{
   const uint32_t ra = PCG_RA(p->op), rb = PCG_RB(p->op);
   return ra ? pcg_two(p, CG_ADD, pcg_gpr(p, ra), pcg_gpr(p, rb)) : pcg_gpr(p, rb);
}

/* The instruction's 16 bits, which may be known only when it runs */
static uint32_t pcg_immediate(struct pcg *p, uint64_t number, int ds)
{
   if (p->rel && (ds ? p->rel->rel_type == 57 : p->rel->rel_type >= 4 && p->rel->rel_type <= 6))
   {
      const uint32_t v = pcg_sext(p, CG_I64, pcg_read(p, pcg_here(p, 2), CG_I16, 1));
      p->rel = NULL;
      return ds ? pcg_by(p, CG_AND, v, ~(uint64_t)3) : v;
   }
   return pcg_num(p, CG_I64, number);
}

/* ra + the immediate; always: ra is one also when it is 0 */
static uint32_t pcg_displaced(struct pcg *p, int ds, int always)
{
   const uint32_t ra  = PCG_RA(p->op);
   const uint32_t imm = pcg_immediate(p, ds ? PCG_S16(p->op) & ~(uint64_t)3 : PCG_S16(p->op), ds);
   return ra || always ? pcg_two(p, CG_ADD, pcg_gpr(p, ra), imm) : imm;
}

/* The stack's register and the one for TLS are not where devices are */
static void pcg_mmio_register(struct pcg *p, uint32_t reg)
{
   if (reg == 1 || reg == 13)
      p->mmio = 0;
}

static void pcg_mmio_offset(struct pcg *p, int write)
{
   const uint32_t offset = PCG_U16(p->op);

   if (p->mmio && offset && !p->in->mmio_offset(p->in->user, offset, write))
      p->mmio = 0;
}

/* A register used again with another offset is not for a device */
static void pcg_mmio_after(struct pcg *p, int write)
{
   uint32_t i;

   if (!p->mmio || p->in->code_size - p->at + p->in->code_after < 16)
      return;
   for (i = 1; i <= 3; i++)
   {
      const uint32_t next = pcg_word(p, p->at + i * 4);

      if (PCG_U16(next) == PCG_U16(p->op) || PCG_RA(next) != PCG_RA(p->op))
         continue;
      if (PCG_U16(p->op) && p->in->mmio_offset(p->in->user, PCG_U16(next), write))
         continue;
      if (next >> 26 == 32 || next >> 26 == 36)
         p->mmio = 0;
   }
}

/* ---- condition registers ---- */

/* so: CG_NO is XER.SO */
static void pcg_set_field(struct pcg *p, uint32_t field, uint32_t lt, uint32_t gt, uint32_t eq, uint32_t so)
{
   const uint32_t cr = PCG_CR + field * 4;

   pcg_set(p, cr, lt);
   pcg_set(p, cr + 1, gt);
   pcg_set(p, cr + 2, eq);
   pcg_set(p, cr + 3, so == CG_NO ? pcg_get(p, PCG_SO) : so);
}

static void pcg_set_compare(struct pcg *p, uint32_t field, int with_sign, uint32_t a, uint32_t b)
{
   const uint32_t lt = pcg_compare(p, with_sign ? CG_SLT : CG_ULT, a, b);
   const uint32_t gt = pcg_compare(p, with_sign ? CG_SGT : CG_UGT, a, b);
   pcg_set_field(p, field, lt, gt, pcg_compare(p, CG_EQ, a, b), CG_NO);
}

static void pcg_record(struct pcg *p, uint32_t value)
{
   if (PCG_REC(p->op))
      pcg_set_compare(p, 0, 1, value, pcg_num(p, pcg_type(p, value), 0));
}

/* value to rd, or ra, and to the first field when asked for */
static void pcg_result(struct pcg *p, uint32_t reg, uint32_t value)
{
   pcg_set_gpr(p, reg, value);
   pcg_record(p, value);
}

static void pcg_record_fpscr(struct pcg *p)
{
   if (PCG_REC(p->op))
   {
      const uint32_t lt = pcg_get(p, PCG_FPSCR + 16), gt = pcg_get(p, PCG_FPSCR + 17);
      const uint32_t eq = pcg_get(p, PCG_FPSCR + 18);
      pcg_set_field(p, 1, lt, gt, eq, pcg_get(p, PCG_FPSCR + 19));
   }
}

static void pcg_overflow(struct pcg *p, uint32_t bit)
{
   pcg_set(p, PCG_OV, bit);
   pcg_set(p, PCG_SO, pcg_two(p, CG_OR, pcg_get(p, PCG_SO), bit));
}

/* ---- branches ---- */

static uint32_t pcg_branch_condition(struct pcg *p, uint32_t bo, uint32_t bi)
{
   uint32_t with_ctr = CG_NO, with_bit = CG_NO;

   if (!(bo & 4))
   {
      const uint32_t ctr = pcg_by(p, CG_SUB, pcg_get(p, PCG_CTR), 1);
      pcg_set(p, PCG_CTR, ctr);
      with_ctr = pcg_compare_to(p, bo & 2 ? CG_EQ : CG_NE, ctr, 0);
   }
   if (!(bo & 0x10))
   {
      with_bit = pcg_get(p, PCG_CR + bi);
      if (!(bo & 8))
         with_bit = pcg_not(p, with_bit);
   }
   if (with_ctr != CG_NO && with_bit != CG_NO)
      return pcg_two(p, CG_AND, with_ctr, with_bit);
   return with_ctr != CG_NO ? with_ctr : with_bit;
}

static unsigned int pcg_branch_rare(uint32_t bo)
{
   if ((bo & 0x18) == 0x18 || (bo & 6) == 6)
      return bo & 1 ? CG_RARE_C : CG_RARE_B;
   return 0;
}

/* (not as the register is known here, which stays the one that was) */
static void pcg_link(struct pcg *p)
{
   if (p->op & 1)
      pcg_store(p, pcg_reg_place(p, PCG_LR), pcg_here(p, 4), PCG_THREAD);
}

static int pcg_branch(struct pcg *p)
{
   const uint32_t bo = PCG_RD(p->op);
   uint32_t cond;

   if ((p->op & 2) && p->in->relocatable)
      return pcg_not_done(p);
   pcg_link(p);
   cond = pcg_branch_condition(p, bo, PCG_RA(p->op));
   pcg_only_if(p, cond, pcg_branch_rare(bo));
   pcg_jump(p, (p->op & 2 ? 0 : p->addr) + (PCG_S16(p->op) & ~(uint64_t)3));
   return 1;
}

static void pcg_branch_register(struct pcg *p, uint32_t reg, uint32_t bo)
{
   const uint32_t target = pcg_get(p, reg);
   uint32_t cond;

   pcg_link(p);
   cond = pcg_branch_condition(p, bo, PCG_RA(p->op));
   pcg_only_if(p, cond, pcg_branch_rare(bo));
   pcg_jump_value(p, target);
}

static void pcg_trap(struct pcg *p, int type, uint32_t b)
{
   const uint32_t to = PCG_RD(p->op), a = pcg_gpr_low(p, PCG_RA(p->op), type);
   static const uint8_t bits[] = { 0x10, 8, 4, 2, 1 };
   static const uint8_t conds[] = { CG_SLT, CG_SGT, CG_EQ, CG_ULT, CG_UGT };
   uint32_t cond = CG_NO, i;

   if ((to & 3) == 3 || (to & 0x18) == 0x18)
      cond = to & 4 ? pcg_num(p, CG_I1, 1) : pcg_compare(p, CG_NE, a, b);
   else
   {
      for (i = 0; i < 5; i++)
         if (to & bits[i])
         {
            const uint32_t one = pcg_compare(p, conds[i], a, b);
            cond = cond == CG_NO ? one : pcg_two(p, CG_OR, cond, one);
         }
      if (cond == CG_NO)
         cond = pcg_num(p, CG_I1, 0);
   }
   pcg_only_if(p, cond, CG_RARE_B);
   pcg_call(p, CG_VOID, "__trap", p->thread, pcg_here(p, 0), CG_NO);
   pcg_return(p);
}

static int pcg_syscall(struct pcg *p)
{
   const uint32_t level = p->op >> 5 & 0x7F;
   uint32_t number;
   uint64_t known;

   if ((p->op & ~0x20u) != 0x44000002u)
      return 0;
   number = pcg_gpr(p, 11);
   pcg_set(p, PCG_CIA, pcg_trunc(p, CG_I32, pcg_here(p, 0)));
   pcg_flush(p);
   if (!level && pcg_known(p, number, &known) && known < 1024)
   {
      char name[128];
      const size_t length = p->in->syscall_name(p->in->user, (uint32_t)known, name, sizeof(name));
      if (!length || length >= sizeof(name))
         return pcg_not_done(p);
      cg_call(p->f, CG_VOID, CG_CALL_C, 0, cg_object_name(p->object, name, length), 0, &p->thread, 1);
   }
   else
      pcg_call(p, CG_VOID, level ? "__lv1call" : "__syscall", p->thread, number, CG_NO);
   pcg_return(p);
   return 1;
}

/* ---- rotates ---- */

static uint64_t pcg_mask(uint32_t mb, uint32_t me)
{
   const uint64_t mask = PCG_ALL << (~(me - mb) & 63);
   return mask >> (mb & 63) | mask << ((64 - mb) & 63);
}

static void pcg_rotate_word(struct pcg *p, int insert)
{
   const uint32_t op = p->op, sh = PCG_RB(op), mb = PCG_RC(op), me = PCG_BITS(op, 26, 5);
   const uint64_t mask = pcg_mask(32 + mb, 32 + me);
   const uint32_t rs   = pcg_gpr_low(p, PCG_RD(op), CG_I32);
   uint32_t v;

   if (mb > me)
      v = pcg_by(p, CG_AND, pcg_rotate(p, pcg_twice(p, rs), sh), mask);
   else
   {
      if (!mb && me == 31)
         v = pcg_rotate(p, rs, sh);
      else if (!mb && sh == 31 - me)
         v = pcg_by(p, CG_SHL, rs, sh);
      else if (me == 31 && sh == 32 - mb)
         v = pcg_by(p, CG_LSHR, rs, 32 - sh);
      else if (!mb && sh < 31 - me)
         v = pcg_by(p, CG_AND, pcg_by(p, CG_SHL, rs, sh), mask);
      else if (me == 31 && 32 - sh < mb)
         v = pcg_by(p, CG_AND, pcg_by(p, CG_LSHR, rs, 32 - sh), mask);
      else
         v = pcg_by(p, CG_AND, pcg_rotate(p, rs, sh), mask);
      v = pcg_zext(p, CG_I64, v);
   }
   if (insert && mask != PCG_ALL)
      v = pcg_two(p, CG_OR, v, pcg_by(p, CG_AND, pcg_gpr(p, PCG_RA(op)), ~mask));
   pcg_result(p, PCG_RA(op), v);
}

static void pcg_rotate_word_by(struct pcg *p)
{
   const uint32_t op = p->op, mb = PCG_RC(op), me = PCG_BITS(op, 26, 5);
   const uint64_t mask = pcg_mask(32 + mb, 32 + me);
   const uint32_t rs   = pcg_gpr_low(p, PCG_RD(op), CG_I32);
   uint32_t v;

   if (mb > me)
      v = pcg_by(p, CG_AND, pcg_rotate_by(p, pcg_twice(p, rs), pcg_gpr(p, PCG_RB(op))), mask);
   else
   {
      v = pcg_rotate_by(p, rs, pcg_gpr_low(p, PCG_RB(op), CG_I32));
      if (mb || me != 31)
         v = pcg_by(p, CG_AND, v, mask);
      v = pcg_zext(p, CG_I64, v);
   }
   pcg_result(p, PCG_RA(op), v);
}

static int pcg_rotate_long(struct pcg *p)
{
   const uint32_t op = p->op, sh = PCG_SH64(op), mb = PCG_MBE64(op), rs = pcg_gpr(p, PCG_RD(op));
   uint64_t mask;
   uint32_t v;

   switch (op >> 2 & 7)
   {
      case 0: /* rldicl */
         mask = PCG_ALL >> mb;
         if (64 - sh < mb)
            v = pcg_by(p, CG_AND, pcg_by(p, CG_LSHR, rs, 64 - sh), mask);
         else if (64 - sh == mb)
            v = pcg_by(p, CG_LSHR, rs, 64 - sh);
         else
            v = pcg_by(p, CG_AND, pcg_rotate(p, rs, sh), mask);
         break;
      case 1: /* rldicr */
         mask = PCG_ALL << (63 - mb);
         if (sh < 63 - mb)
            v = pcg_by(p, CG_AND, pcg_by(p, CG_SHL, rs, sh), mask);
         else if (sh == 63 - mb)
            v = pcg_by(p, CG_SHL, rs, sh);
         else
            v = pcg_by(p, CG_AND, pcg_rotate(p, rs, sh), mask);
         break;
      case 2: /* rldic */
      case 3: /* rldimi */
         mask = pcg_mask(mb, 63 - sh);
         if (!mb && !sh)
            v = rs;
         else if (mb <= 63 - sh)
            v = pcg_by(p, CG_AND, pcg_by(p, CG_SHL, rs, sh), mask);
         else
            v = pcg_by(p, CG_AND, pcg_rotate(p, rs, sh), mask);
         if ((op >> 2 & 7) == 3 && mask != PCG_ALL)
            v = pcg_two(p, CG_OR, v, pcg_by(p, CG_AND, pcg_gpr(p, PCG_RA(op)), ~mask));
         break;
      case 4: /* rldcl, rldcr */
         mask = op & 2 ? PCG_ALL << (63 - mb) : PCG_ALL >> mb;
         v    = pcg_by(p, CG_AND, pcg_rotate_by(p, rs, pcg_gpr(p, PCG_RB(op))), mask);
         break;
      default:
         return 0;
   }
   pcg_result(p, PCG_RA(op), v);
   return 1;
}

/* ---- opcode 31: whole numbers ---- */

static void pcg_move_from_cr(struct pcg *p)
{
   const uint32_t crm = PCG_CRM(p->op), one = PCG_L11(p->op);
   uint32_t i, v = CG_NO;

   if (one)
   {
      if (!crm || (crm & (crm - 1)))
      {
         pcg_set_gpr(p, PCG_RD(p->op), pcg_num(p, CG_I64, 0));
         return;
      }
   }
   else
   {
      for (i = 0; i < 32 && p->regs[PCG_CR + i] == CG_NO; i++)
         ;
      if (i == 32)
      {
         /* All of them, each a byte */
         static const uint8_t turned[] = { 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 };
         uint32_t half[2];
         for (i = 0; i < 2; i++)
         {
            v = pcg_load(p, CG_V128, pcg_reg_place(p, PCG_CR + i * 16), PCG_THREAD);
            v = cg_add_aux(p->f, CG_VSHIFT, CG_SHL_16_ALL, CG_V128, cg_vshuf(p->f, v, CG_NO, turned), 7, 0);
            v = cg_add_aux(p->f, CG_V1, CG_SIGNS_16I8, CG_I32, v, 0, 0);
            half[i] = pcg_zext(p, CG_I32, pcg_trunc(p, CG_I16, v));
         }
         pcg_set_gpr(p, PCG_RD(p->op), pcg_two(p, CG_OR, pcg_by(p, CG_SHL, half[0], 16), half[1]));
         return;
      }
   }
   v = CG_NO;
   for (i = 0; i < 32; i++)
      if (!one || (crm & (128u >> i / 4)))
      {
         const uint32_t bit = pcg_by(p, CG_SHL, pcg_zext(p, CG_I64, pcg_get(p, PCG_CR + i)), 31 - i);
         v = v == CG_NO ? bit : pcg_two(p, CG_OR, v, bit);
      }
   pcg_set_gpr(p, PCG_RD(p->op), v);
}

static void pcg_move_to_cr(struct pcg *p)
{
   static const uint8_t table[64] =
   {
      0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 1, 1, 0, 1, 0, 0, 0, 1, 0, 1, 0, 1, 1, 0, 0, 1, 1, 1,
      1, 0, 0, 0, 1, 0, 0, 1, 1, 0, 1, 0, 1, 0, 1, 1, 1, 1, 0, 0, 1, 1, 0, 1, 1, 1, 1, 0, 1, 1, 1, 1
   };
   const uint32_t crm = PCG_CRM(p->op);
   uint32_t from, data, i, j;

   if (PCG_L11(p->op) && (!crm || (crm & (crm - 1))))
      return;
   from = pcg_gpr_low(p, PCG_RD(p->op), CG_I32);
   data = cg_data(p->f, table, sizeof(table));
   for (i = 0; i < 8; i++)
      if (crm & (128u >> i))
      {
         uint32_t at = pcg_by(p, CG_AND, pcg_by(p, CG_LSHR, from, 28 - i * 4), 15);
         for (j = i * 4; j < i * 4 + 4; j++)
         {
            pcg_forget(p, PCG_CR + j);
            p->regs[PCG_CR + j] = CG_NO;
         }
         at = pcg_zext(p, CG_I64, pcg_by(p, CG_SHL, at, 2));
         pcg_store(p, pcg_reg_place(p, PCG_CR + i * 4), pcg_load(p, CG_I32, pcg_two(p, CG_ADD, data, at), 0), PCG_THREAD);
      }
}

static uint32_t pcg_time(struct pcg *p, uint32_t number)
{
   const uint32_t v = pcg_call(p, CG_I64, "__get_tb", CG_NO, CG_NO, CG_NO);
   return number == 0x10D ? pcg_by(p, CG_LSHR, v, 32) : v;
}

/* name and number: one that nothing is known of */
static const char *pcg_numbered(char *to, const char *name, uint32_t number)
{
   char digits[4];
   size_t length = strlen(name), count = 0;

   memcpy(to, name, length);
   do
      digits[count++] = (char)('0' + number % 10);
   while ((number /= 10) != 0);
   while (count)
      to[length++] = digits[--count];
   to[length] = 0;
   return to;
}

static int pcg_from_special(struct pcg *p)
{
   const uint32_t number = PCG_BITS(p->op, 16, 5) << 5 | PCG_BITS(p->op, 11, 5);
   char name[24];
   uint32_t v;

   switch (number)
   {
      case 1:
         v = pcg_zext(p, CG_I64, pcg_get(p, PCG_CNT));
         v = pcg_two(p, CG_OR, v, pcg_by(p, CG_SHL, pcg_zext(p, CG_I64, pcg_get(p, PCG_SO)), 29));
         v = pcg_two(p, CG_OR, v, pcg_by(p, CG_SHL, pcg_zext(p, CG_I64, pcg_get(p, PCG_OV)), 30));
         v = pcg_two(p, CG_OR, v, pcg_by(p, CG_SHL, pcg_zext(p, CG_I64, pcg_get(p, PCG_CA)), 31));
         break;
      case 8:     v = pcg_get(p, PCG_LR); break;
      case 9:     v = pcg_get(p, PCG_CTR); break;
      case 0x100: v = pcg_get(p, PCG_VRSAVE); break;
      case 0x10C:
      case 0x10D: v = pcg_time(p, number); break;
      default:    v = pcg_call(p, CG_I64, pcg_numbered(name, "__mfspr_", number), CG_NO, CG_NO, CG_NO); break;
   }
   pcg_set_gpr(p, PCG_RD(p->op), v);
   return 1;
}

static int pcg_to_special(struct pcg *p)
{
   const uint32_t number = PCG_BITS(p->op, 16, 5) << 5 | PCG_BITS(p->op, 11, 5);
   const uint32_t v = pcg_gpr(p, PCG_RD(p->op));
   char name[24];

   switch (number)
   {
      case 1:
         pcg_set(p, PCG_CA, pcg_trunc(p, CG_I1, pcg_by(p, CG_LSHR, v, 31)));
         pcg_set(p, PCG_OV, pcg_trunc(p, CG_I1, pcg_by(p, CG_LSHR, v, 30)));
         pcg_set(p, PCG_SO, pcg_trunc(p, CG_I1, pcg_by(p, CG_LSHR, v, 29)));
         pcg_set(p, PCG_CNT, pcg_trunc(p, CG_I8, v));
         return 1;
      case 8:
         pcg_set(p, PCG_LR, v);
         /* (what comes back is on its way before it is asked for) */
         if (p->calls_lr)
            pcg_jump_look(p, v);
         return 1;
      case 9:
         pcg_set(p, PCG_CTR, v);
         if (p->calls_ctr)
            pcg_jump_look(p, v);
         return 1;
      case 0x100:
         pcg_set(p, PCG_VRSAVE, pcg_trunc(p, CG_I32, v));
         return 1;
      default:
         pcg_call(p, CG_VOID, pcg_numbered(name, "__mtspr_", number), v, CG_NO, CG_NO);
         return 1;
   }
}

static void pcg_divide(struct pcg *p, int type, int with_sign)
{
   const uint32_t a = pcg_gpr_low(p, PCG_RA(p->op), type), b = pcg_gpr_low(p, PCG_RB(p->op), type);
   const uint64_t least = with_sign ? (uint64_t)1 << (pcg_width(type) - 1) : PCG_ALL;
   uint32_t none = pcg_compare_to(p, CG_EQ, b, 0), v;

   if (with_sign)
      none = pcg_two(p, CG_OR, none, pcg_two(p, CG_AND, pcg_compare_to(p, CG_EQ, a, least), pcg_compare_to(p, CG_EQ, b, PCG_ALL)));
   v = cg_add(p->f, with_sign ? CG_SDIV : CG_UDIV, type, a, pcg_select(p, none, pcg_num(p, type, least), b), 0);
   pcg_set_gpr(p, PCG_RD(p->op), pcg_select(p, none, pcg_num(p, type, 0), v));
   if (PCG_OE(p->op))
      pcg_overflow(p, none);
   pcg_record(p, pcg_gpr(p, PCG_RD(p->op)));
}

/* rs by the lowest 7 bits of rb */
static uint32_t pcg_shift_long(struct pcg *p, int op, uint32_t *large, uint32_t *by)
{
   const uint32_t a = pcg_gpr(p, PCG_RD(p->op)), n = pcg_gpr(p, PCG_RB(p->op));

   *by    = pcg_by(p, CG_AND, n, 63);
   *large = pcg_compare_to(p, CG_NE, pcg_by(p, CG_AND, n, 64), 0);
   return pcg_select(p, *large, op == CG_ASHR ? pcg_by(p, CG_ASHR, a, 63) : pcg_num(p, CG_I64, 0), pcg_two(p, op, a, *by));
}

/* What a shift to the right leaves out, of a number below 0, is the carry */
static void pcg_shift_carry(struct pcg *p, uint32_t a, uint32_t with, uint32_t back, uint32_t also)
{
   uint32_t lost = pcg_compare(p, CG_NE, with, back);

   if (also != CG_NO)
      lost = pcg_two(p, CG_OR, also, lost);
   pcg_set(p, PCG_CA, pcg_two(p, CG_AND, pcg_compare_to(p, CG_SLT, a, 0), lost));
}

/* rs op rb. rs and rb can be one, of which something is known */
static void pcg_logic(struct pcg *p, uint32_t xo)
{
   const uint32_t rs = PCG_RD(p->op), rb = PCG_RB(p->op), a = pcg_gpr(p, rs);
   const int same = rs == rb;
   uint32_t v;

   switch (xo)
   {
      case 28:  v = same ? a : pcg_two(p, CG_AND, a, pcg_gpr(p, rb)); break;
      case 60:  v = pcg_two(p, CG_AND, a, pcg_not(p, pcg_gpr(p, rb))); break;
      case 124: v = pcg_not(p, same ? a : pcg_two(p, CG_OR, a, pcg_gpr(p, rb))); break;
      case 284: v = pcg_not(p, pcg_two(p, CG_XOR, a, pcg_gpr(p, rb))); break;
      case 316: v = same ? pcg_num(p, CG_I64, 0) : pcg_two(p, CG_XOR, a, pcg_gpr(p, rb)); break;
      case 412: v = same ? pcg_num(p, CG_I64, PCG_ALL) : pcg_two(p, CG_OR, a, pcg_not(p, pcg_gpr(p, rb))); break;
      case 444: v = same ? a : pcg_two(p, CG_OR, a, pcg_gpr(p, rb)); break;
      default:  v = pcg_not(p, same ? a : pcg_two(p, CG_AND, a, pcg_gpr(p, rb))); break; /* nand */
   }
   pcg_result(p, PCG_RA(p->op), v);
}

/* Over what a number with a sign can be: when the signs of these two are set */
static uint32_t pcg_over(struct pcg *p, uint32_t a, uint32_t b)
{
   return pcg_compare_to(p, CG_SLT, pcg_two(p, CG_AND, a, b), 0);
}

/* Those with an OE. 0: none of them, or one that has none, or whose the PPU
 * does without: that it is done before is as the interpreter has it */
static int pcg_arithmetic(struct pcg *p, uint32_t xo)
{
   const uint32_t op = p->op, rd = PCG_RD(op), oe = PCG_OE(op);
   uint32_t a, b, c, v, first;

   switch (xo)
   {
      case 8:   /* subfc */
      case 10:  /* addc */
      case 40:  /* subf */
      case 266: /* add */
         a = pcg_gpr(p, PCG_RA(op));
         b = pcg_gpr(p, PCG_RB(op));
         v = xo == 8 || xo == 40 ? pcg_two(p, CG_SUB, b, a) : pcg_two(p, CG_ADD, a, b);
         pcg_set_gpr(p, rd, v);
         if (xo == 8 || xo == 10)
            pcg_set(p, PCG_CA, pcg_compare(p, xo == 8 ? CG_ULE : CG_ULT, v, b));
         if (oe && xo == 40)
            pcg_overflow(p, pcg_over(p, pcg_two(p, CG_XOR, a, b), pcg_two(p, CG_XOR, pcg_not(p, a), v)));
         else if (oe && xo != 8)
         {
            first = pcg_two(p, CG_XOR, a, pcg_not(p, b));
            pcg_overflow(p, pcg_over(p, first, pcg_two(p, CG_XOR, a, v)));
         }
         /* (the field has SO as it is now) */
         pcg_record(p, v);
         return xo != 8 || !oe;
      case 9:  /* mulhdu */
      case 73: /* mulhd */
         if (oe)
            return 0;
         a = pcg_gpr(p, PCG_RA(op));
         b = pcg_gpr(p, PCG_RB(op));
         v = cg_add(p->f, CG_UMULH, CG_I64, a, b, 0);
         if (xo == 73)
         {
            v = pcg_two(p, CG_SUB, v, pcg_two(p, CG_AND, pcg_by(p, CG_ASHR, a, 63), b));
            v = pcg_two(p, CG_SUB, v, pcg_two(p, CG_AND, pcg_by(p, CG_ASHR, b, 63), a));
         }
         pcg_result(p, rd, v);
         return 1;
      case 11: /* mulhwu */
      case 75: /* mulhw */
         if (oe)
            return 0;
         a = pcg_extend(p, xo == 11 ? CG_ZEXT : CG_SEXT, CG_I64, pcg_gpr_low(p, PCG_RA(op), CG_I32));
         b = pcg_extend(p, xo == 11 ? CG_ZEXT : CG_SEXT, CG_I64, pcg_gpr_low(p, PCG_RB(op), CG_I32));
         pcg_result(p, rd, pcg_by(p, xo == 11 ? CG_LSHR : CG_ASHR, pcg_two(p, CG_MUL, a, b), 32));
         return 1;
      case 104: /* neg */
         v = pcg_negative(p, pcg_gpr(p, PCG_RA(op)));
         if (oe)
            pcg_overflow(p, pcg_compare_to(p, CG_EQ, v, (uint64_t)1 << 63));
         pcg_result(p, rd, v);
         return 1;
      case 136: /* subfe */
      case 138: /* adde */
         a = pcg_gpr(p, PCG_RA(op));
         if (xo == 136)
            a = pcg_not(p, a);
         b     = pcg_gpr(p, PCG_RB(op));
         c     = pcg_get(p, PCG_CA);
         first = pcg_two(p, CG_ADD, a, b);
         v     = pcg_two(p, CG_ADD, first, pcg_zext(p, CG_I64, c));
         pcg_set_gpr(p, rd, v);
         pcg_set(p, PCG_CA, pcg_two(p, CG_OR, pcg_compare(p, CG_ULT, first, a), pcg_compare(p, CG_ULT, v, first)));
         pcg_record(p, v);
         return !oe;
      case 200: /* subfze */
      case 202: /* addze */
      case 232: /* subfme */
      case 234: /* addme */
         a = pcg_gpr(p, PCG_RA(op));
         if (xo == 200 || xo == 232)
            a = pcg_not(p, a);
         c = pcg_get(p, PCG_CA);
         if (xo < 232)
         {
            v     = pcg_two(p, CG_ADD, a, pcg_zext(p, CG_I64, c));
            first = pcg_compare(p, CG_ULT, v, a);
         }
         else
         {
            v     = pcg_two(p, CG_SUB, a, pcg_zext(p, CG_I64, pcg_not(p, c)));
            first = pcg_two(p, CG_OR, c, pcg_compare_to(p, CG_NE, a, 0));
         }
         pcg_set_gpr(p, rd, v);
         pcg_set(p, PCG_CA, first);
         pcg_record(p, v);
         return !oe;
      case 233: /* mulld */
         pcg_result(p, rd, pcg_two(p, CG_MUL, pcg_gpr(p, PCG_RA(op)), pcg_gpr(p, PCG_RB(op))));
         return !oe;
      case 235: /* mullw */
         a = pcg_sext(p, CG_I64, pcg_gpr_low(p, PCG_RA(op), CG_I32));
         pcg_result(p, rd, pcg_two(p, CG_MUL, a, pcg_sext(p, CG_I64, pcg_gpr_low(p, PCG_RB(op), CG_I32))));
         return !oe;
      case 457: pcg_divide(p, CG_I64, 0); return 1;
      case 459: pcg_divide(p, CG_I32, 0); return 1;
      case 489: pcg_divide(p, CG_I64, 1); return 1;
      case 491: pcg_divide(p, CG_I32, 1); return 1;
      default:  return 0;
   }
}

/* A reservation is tried for or given up */
static int pcg_reserve(struct pcg *p, uint32_t xo)
{
   const int whole = xo == 84 || xo == 214;
   uint32_t v;

   if (xo == 20 || xo == 84)
   {
      if (p->in->flags & PPU_CG_RESERVE_LOOP)
      {
         pcg_set(p, PCG_CIA, pcg_trunc(p, CG_I32, pcg_here(p, 0)));
         pcg_flush(p);
         pcg_call(p, CG_VOID, "__resinterp", p->thread, CG_NO, CG_NO);
         pcg_return(p);
         return 1;
      }
      pcg_set_gpr(p, PCG_RD(p->op), pcg_call(p, whole ? CG_I64 : CG_I32, whole ? "__ldarx" : "__lwarx", p->thread, pcg_indexed(p), CG_NO));
      return 1;
   }
   v = pcg_indexed(p);
   v = pcg_call(p, CG_I1, whole ? "__stdcx" : "__stwcx", p->thread, v, pcg_gpr_low(p, PCG_RD(p->op), whole ? CG_I64 : CG_I32));
   pcg_set_field(p, 0, pcg_num(p, CG_I1, 0), pcg_num(p, CG_I1, 0), v, CG_NO);
   return 1;
}

static void pcg_clear_line(struct pcg *p)
{
   const uint32_t addr = pcg_by(p, CG_AND, pcg_indexed(p), ~(uint64_t)127);
   const uint32_t step = p->in->has & CG_HAS_SSE41 ? 16 : 8;
   static const uint32_t zero[4] = { 0, 0, 0, 0 };
   uint32_t to, none, i;

   if (p->in->flags & PPU_CG_EXACT_DCBZ)
   {
      pcg_call(p, CG_VOID, "__dcbz", addr, CG_NO, CG_NO);
      return;
   }
   to   = pcg_guest(p, addr);
   none = step == 16 ? cg_vconst(p->f, CG_V128, zero) : pcg_num(p, CG_I64, 0);
   for (i = 0; i < 128; i += step)
      pcg_store(p, pcg_by(p, CG_ADD, to, i), none, 0);
}

/* ---- floating point ---- */

static uint32_t pcg_v1(struct pcg *p, int op, int type, uint32_t a)
{
   return cg_add_aux(p->f, CG_V1, op, type, a, 0, 0);
}

static uint32_t pcg_f2(struct pcg *p, int op, uint32_t a, uint32_t b)
{
   return cg_add_aux(p->f, CG_V2, op, CG_F64, a, b, 0);
}

static uint32_t pcg_fpr(struct pcg *p, uint32_t reg)
{
   return pcg_get(p, PCG_FPR + reg);
}

static uint32_t pcg_fpr_bits(struct pcg *p, uint32_t reg)
{
   return pcg_v1(p, CG_BITS_F64_I64, CG_I64, pcg_fpr(p, reg));
}

/* value: CG_F64; CG_F32, made longer; or a whole number, its bits, with its sign */
static void pcg_set_fpr(struct pcg *p, uint32_t reg, uint32_t value)
{
   const int type = pcg_type(p, value);

   if (type == CG_F32)
      value = pcg_v1(p, CG_F32_F64, CG_F64, value);
   else if (type != CG_F64)
      value = pcg_v1(p, CG_BITS_I64_F64, CG_F64, pcg_sext(p, CG_I64, value));
   pcg_set(p, PCG_FPR + reg, value);
}

/* That number of 64 bits, twice */
static uint32_t pcg_double_bits(struct pcg *p, int type, uint32_t high, uint32_t low)
{
   uint32_t words[4];

   words[0] = words[2] = low;
   words[1] = words[3] = high;
   return cg_vconst(p->f, type, words);
}

static uint32_t pcg_f_negative(struct pcg *p, uint32_t a)
{
   return pcg_f2(p, CG_XOR_X, a, pcg_double_bits(p, CG_V128, 0x80000000u, 0));
}

static uint32_t pcg_f_compare(struct pcg *p, int cond, uint32_t a, uint32_t b)
{
   return cg_add_aux(p->f, CG_FCMP, cond, CG_I1, a, b, 0);
}

/* a * c + b, or - b */
static uint32_t pcg_multiply_add(struct pcg *p, uint32_t a, uint32_t c, uint32_t b, int minus)
{
   uint32_t args[3];

   if (!(p->in->flags & PPU_CG_EXACT_DFMA))
      return pcg_f2(p, minus ? CG_FSUB_F64 : CG_FADD_F64, pcg_f2(p, CG_FMUL_F64, a, c), b);
   if (minus)
      b = pcg_f_negative(p, b);
   if (p->in->has & CG_HAS_FMA)
      return cg_add_aux(p->f, CG_FMA, 0, CG_F64, a, c, b);
   args[0] = a;
   args[1] = c;
   args[2] = b;
   return cg_call(p->f, CG_F64, CG_CALL_C, 0, cg_object_name(p->object, "fma", 3), 0, args, 3);
}

/* From a table of the core's of 32 bits each, by its name */
static uint32_t pcg_from_table(struct pcg *p, const char *name, uint32_t which)
{
   const uint32_t where = cg_data_symbols(p->f, 1);

   cg_data_symbol(p->f, where, 0, cg_object_name(p->object, name, strlen(name)));
   which = pcg_two(p, CG_ADD, pcg_load(p, CG_I64, where, 0), pcg_by(p, CG_SHL, which, 2));
   return pcg_zext(p, CG_I64, pcg_load(p, CG_I32, which, 0));
}

/* 1 / b, as near as the PPU's is */
static uint32_t pcg_float_inverse(struct pcg *p)
{
   const uint32_t a        = pcg_fpr(p, PCG_RB(p->op)), b = pcg_fpr_bits(p, PCG_RB(p->op));
   const uint32_t exponent = pcg_by(p, CG_AND, pcg_by(p, CG_LSHR, b, 52), 0x7FF);
   const uint32_t mantissa = pcg_from_table(p, "__fres_table", pcg_by(p, CG_AND, pcg_by(p, CG_LSHR, b, 45), 0x7F));
   uint32_t v;

   v = pcg_by(p, CG_SHL, pcg_two(p, CG_SUB, pcg_num(p, CG_I64, 0x7FF - 2), exponent), 52);
   v = pcg_two(p, CG_OR, v, pcg_by(p, CG_SHL, mantissa, 29));
   v = pcg_select(p, pcg_compare_to(p, CG_UGE, exponent, 0x3FF + 0x80), pcg_num(p, CG_I64, 0), v);
   v = pcg_two(p, CG_OR, v, pcg_by(p, CG_AND, b, (uint64_t)1 << 63));
   v = pcg_select(p, pcg_f_compare(p, CG_F_UNO, a, a), pcg_by(p, CG_OR, b, (uint64_t)1 << 51), v);
   return pcg_v1(p, CG_BITS_I64_F64, CG_F64, v);
}

/* Those of 59 and 63 that have three operands; single: rounded to 32 bits */
static int pcg_float(struct pcg *p, int single)
{
   const uint32_t op = p->op;
   uint32_t v;
   int minus;

   switch (op >> 1 & 31)
   {
      case 18: v = pcg_f2(p, CG_FDIV_F64, pcg_fpr(p, PCG_RA(op)), pcg_fpr(p, PCG_RB(op))); break;
      case 20: v = pcg_f2(p, CG_FSUB_F64, pcg_fpr(p, PCG_RA(op)), pcg_fpr(p, PCG_RB(op))); break;
      case 21: v = pcg_f2(p, CG_FADD_F64, pcg_fpr(p, PCG_RA(op)), pcg_fpr(p, PCG_RB(op))); break;
      case 22: v = pcg_v1(p, CG_SQRT_F64, CG_F64, pcg_fpr(p, PCG_RB(op))); break;
      case 23: /* fsel */
         if (single)
            return 0;
         v = pcg_f_compare(p, CG_F_OGE, pcg_fpr(p, PCG_RA(op)), pcg_double_bits(p, CG_F64, 0, 0));
         v = cg_add(p->f, CG_SELECT, CG_F64, v, pcg_fpr(p, PCG_RC(op)), pcg_fpr(p, PCG_RB(op)));
         pcg_set_fpr(p, PCG_RD(op), v);
         pcg_record_fpscr(p);
         return 1;
      case 24: /* fres */
         if (!single)
            return 0;
         v = pcg_float_inverse(p);
         break;
      case 26: /* frsqrte */
         if (single)
            return 0;
         v = pcg_from_table(p, "__frsqrte_table", pcg_by(p, CG_LSHR, pcg_fpr_bits(p, PCG_RB(op)), 49));
         v = pcg_v1(p, CG_BITS_I64_F64, CG_F64, pcg_by(p, CG_SHL, v, 32));
         break;
      case 25: v = pcg_f2(p, CG_FMUL_F64, pcg_fpr(p, PCG_RA(op)), pcg_fpr(p, PCG_RC(op))); break;
      case 28: /* fmsub */
      case 29: /* fmadd */
      case 30: /* fnmsub */
      case 31: /* fnmadd */
         minus = !(op >> 1 & 1);
         v     = pcg_multiply_add(p, pcg_fpr(p, PCG_RA(op)), pcg_fpr(p, PCG_RC(op)), pcg_fpr(p, PCG_RB(op)), minus);
         if ((op >> 1 & 31) >= 30)
            v = pcg_f_negative(p, v);
         break;
      default: return 0;
   }
   pcg_set_fpr(p, PCG_RD(op), single ? pcg_v1(p, CG_F64_F32, CG_F32, v) : v);
   return 1;
}

static void pcg_float_compare(struct pcg *p)
{
   const uint32_t a = pcg_fpr(p, PCG_RA(p->op)), b = pcg_fpr(p, PCG_RB(p->op));
   uint32_t v[4], i;

   v[0] = pcg_f_compare(p, CG_F_OGT, b, a);
   v[1] = pcg_f_compare(p, CG_F_OGT, a, b);
   v[2] = pcg_f_compare(p, CG_F_OEQ, a, b);
   v[3] = pcg_f_compare(p, CG_F_UNO, a, b);
   pcg_set_field(p, PCG_CRFD(p->op), v[0], v[1], v[2], v[3]);
   for (i = 0; i < 4; i++)
      pcg_set(p, PCG_FPSCR + 16 + i, v[i]);
}

/* To a whole number, the nearest or towards 0; what is too large is the largest */
static void pcg_float_whole(struct pcg *p, int type, int nearest)
{
   const uint32_t from  = pcg_fpr(p, PCG_RB(p->op));
   const uint32_t b     = nearest ? pcg_v1(p, CG_NEAR_F64, CG_F64, from) : from;
   const uint32_t large = pcg_f_compare(p, CG_F_OGE, b, pcg_double_bits(p, CG_F64, type == CG_I64 ? 0x43E00000u : 0x41E00000u, 0));
   const uint32_t v     = pcg_v1(p, type == CG_I64 ? CG_F64_I64 : CG_F64_I32, type, b);

   pcg_set_fpr(p, PCG_RD(p->op), pcg_two(p, CG_XOR, pcg_sext(p, type, large), v));
}

static int pcg_opcode_63(struct pcg *p)
{
   const uint32_t op = p->op, rd = PCG_RD(op), rb = PCG_RB(op), xo = op >> 1 & 0x3FF;
   uint32_t v, i;

   if (xo & 0x10)
      return pcg_float(p, 0);
   switch (xo)
   {
      case 0:   /* fcmpu */
      case 32:  /* fcmpo */
         pcg_float_compare(p);
         return 1;
      case 12:  pcg_set_fpr(p, rd, pcg_v1(p, CG_F64_F32, CG_F32, pcg_fpr(p, rb))); return 1;
      case 14:  pcg_float_whole(p, CG_I32, 1); return 1;
      case 15:  pcg_float_whole(p, CG_I32, 0); return 1;
      case 814: pcg_float_whole(p, CG_I64, 1); return 1;
      case 815: pcg_float_whole(p, CG_I64, 0); return 1;
      case 38:  /* mtfsb1, mtfsb0: of all of its bits there are four */
      case 70:
         if (rd >= 16 && rd < 20)
            pcg_set(p, PCG_FPSCR + rd, pcg_num(p, CG_I1, xo == 38));
         pcg_record_fpscr(p);
         return 1;
      case 134: /* mtfsfi */
         if (PCG_CRFD(op) == 4)
            for (i = 0; i < 4; i++)
               pcg_set(p, PCG_FPSCR + 16 + i, pcg_num(p, CG_I1, op >> (15 - i) & 1));
         pcg_record_fpscr(p);
         return 1;
      case 64:  /* mcrfs */
      {
         uint32_t bits[4];
         for (i = 0; i < 4; i++)
            bits[i] = PCG_BITS(op, 11, 3) == 4 ? pcg_get(p, PCG_FPSCR + 16 + i) : pcg_num(p, CG_I1, 0);
         pcg_set_field(p, PCG_CRFD(op), bits[0], bits[1], bits[2], bits[3]);
         return 1;
      }
      case 846: pcg_set_fpr(p, rd, pcg_v1(p, CG_I64_F64, CG_F64, pcg_fpr_bits(p, rb))); return 1;
      case 40:  v = pcg_f_negative(p, pcg_fpr(p, rb)); break;
      case 72:  v = pcg_fpr(p, rb); break;
      case 136: /* fnabs */
      case 264: /* fabs */
         v = pcg_f2(p, CG_AND_X, pcg_fpr(p, rb), pcg_double_bits(p, CG_V128, 0x7FFFFFFFu, 0xFFFFFFFFu));
         if (xo == 136)
            v = pcg_f_negative(p, v);
         break;
      case 583: /* mffs */
         v = pcg_num(p, CG_I64, 0);
         for (i = 16; i < 20; i++)
            v = pcg_two(p, CG_OR, v, pcg_by(p, CG_SHL, pcg_zext(p, CG_I64, pcg_get(p, PCG_FPSCR + i)), 31 - i));
         break;
      case 711: /* mtfsf */
         v = pcg_trunc(p, CG_I32, pcg_fpr_bits(p, rb));
         if (PCG_BITS(op, 7, 8) & 8)
            for (i = 16; i < 20; i++)
               pcg_set(p, PCG_FPSCR + i, pcg_trunc(p, CG_I1, pcg_by(p, CG_LSHR, v, 31 - i)));
         pcg_record_fpscr(p);
         return 1;
      default: return 0;
   }
   pcg_set_fpr(p, rd, v);
   pcg_record_fpscr(p);
   return 1;
}

/* ---- vectors ---- */

static uint32_t pcg_vr(struct pcg *p, uint32_t reg)
{
   return pcg_get(p, PCG_VR + reg);
}

static void pcg_set_vr(struct pcg *p, uint32_t reg, uint32_t value)
{
   pcg_set(p, PCG_VR + reg, value);
}

/* 32 bits, four times */
static uint32_t pcg_splat(struct pcg *p, uint32_t word)
{
   uint32_t words[4];

   words[0] = words[1] = words[2] = words[3] = word;
   return cg_vconst(p->f, CG_V128, words);
}

/* The words of one that is known, or NULL */
static const uint32_t *pcg_vknown(const struct pcg *p, uint32_t v)
{
   return !p->f->failed && p->f->ins[v].ins_op == CG_VCONST ? p->f->lists + p->f->ins[v].ins_c : NULL;
}

/* Its one word, when all four are the same */
static int pcg_vsame(const struct pcg *p, uint32_t v, uint32_t *word)
{
   const uint32_t *words = pcg_vknown(p, v);

   if (!words || words[0] != words[1] || words[0] != words[2] || words[0] != words[3])
      return 0;
   *word = words[0];
   return 1;
}

static uint32_t pcg_v2(struct pcg *p, int op, uint32_t a, uint32_t b)
{
   const uint32_t *x = pcg_vknown(p, a), *y = pcg_vknown(p, b);
   uint32_t words[4], i;

   if (x && y && (op == CG_AND_X || op == CG_OR_X || op == CG_XOR_X || op == CG_ANDNOT_X || op == CG_ADD_32 || op == CG_SUB_32))
   {
      for (i = 0; i < 4; i++)
         words[i] = op == CG_AND_X ? x[i] & y[i] : op == CG_OR_X ? x[i] | y[i] : op == CG_XOR_X ? x[i] ^ y[i] :
            op == CG_ANDNOT_X ? ~x[i] & y[i] : op == CG_ADD_32 ? x[i] + y[i] : x[i] - y[i];
      return cg_vconst(p->f, CG_V128, words);
   }
   return cg_add_aux(p->f, CG_V2, op, CG_V128, a, b, 0);
}

static uint32_t pcg_vnot(struct pcg *p, uint32_t a)
{
   return pcg_v2(p, CG_XOR_X, a, pcg_splat(p, 0xFFFFFFFFu));
}

static uint32_t pcg_vall(struct pcg *p, int op, uint32_t a, uint32_t n)
{
   return n ? cg_add_aux(p->f, CG_VSHIFT, op, CG_V128, a, n, 0) : a;
}

static uint32_t pcg_vblend(struct pcg *p, uint32_t c, uint32_t a, uint32_t b)
{
   return cg_add(p->f, CG_VBLEND, CG_V128, c, a, b);
}

/* 16 bytes of a and then b, as numbered in from. CG_ZERO: 0 */
static uint32_t pcg_vbytes(struct pcg *p, uint32_t a, uint32_t b, const uint8_t *from)
{
   const uint32_t *x = pcg_vknown(p, a), *y = b == CG_NO ? x : pcg_vknown(p, b);

   if (x && y)
   {
      uint32_t words[4], i;
      memset(words, 0, sizeof(words));
      for (i = 0; i < 16; i++)
         if (from[i] < 32)
         {
            const uint32_t *w = from[i] < 16 ? x : y;
            words[i / 4] |= (w[from[i] / 4 & 3] >> from[i] % 4 * 8 & 0xFF) << i % 4 * 8;
         }
      return cg_vconst(p->f, CG_V128, words);
   }
   return cg_vshuf(p->f, a, b, from);
}

/* The same of parts of size bytes: first + step * i of them */
static uint32_t pcg_vparts(struct pcg *p, uint32_t a, uint32_t b, uint32_t size, uint32_t first, uint32_t step)
{
   uint8_t from[16];
   uint32_t i;

   for (i = 0; i < 16; i++)
      from[i] = (uint8_t)((first + i / size * step) * size + i % size);
   return pcg_vbytes(p, a, b, from);
}

/* A number of 8 or 32 bits in all of a vector */
static uint32_t pcg_vspread(struct pcg *p, uint32_t v)
{
   const int bytes = pcg_type(p, v) == CG_I8;

   v = cg_add_aux(p->f, CG_V1, CG_BITS_I32_F32, CG_V128, pcg_zext(p, CG_I32, v), 0, 0);
   return bytes ? pcg_vparts(p, v, CG_NO, 1, 0, 0) : pcg_vparts(p, v, CG_NO, 4, 0, 0);
}

/* What the settings want of the results of floats. zero: also what is less
 * than a number can be in full becomes 0 */
static uint32_t pcg_vresult(struct pcg *p, uint32_t v, int zero)
{
   const int keeps = !(p->in->flags & PPU_CG_DAZ_FTZ);

   if (p->in->flags & PPU_CG_FIX_VNAN)
   {
      const uint32_t nan = pcg_splat(p, 0x7FC00000u);
      if ((p->in->flags & PPU_CG_AVX512) && keeps)
         v = cg_vx(p->f, CG_VX_FIXUP_4F32, CG_V128, nan, v, pcg_splat(p, 0x11111100u), 0x10);
      else
         v = pcg_vblend(p, pcg_v2(p, CG_UNO_4F32, v, v), nan, v);
   }
   if (zero || keeps)
   {
      const uint32_t exponent = pcg_v2(p, CG_AND_X, v, pcg_vspread(p, pcg_get(p, PCG_JM_MASK)));
      const uint32_t none     = pcg_v2(p, CG_EQ_32, exponent, pcg_splat(p, 0));
      if (p->in->flags & PPU_CG_AVX512)
         v = pcg_vblend(p, none, pcg_v2(p, CG_AND_X, v, pcg_splat(p, 0x80000000u)), v);
      else
         v = pcg_v2(p, CG_ANDNOT_X, pcg_vall(p, CG_LSHR_32_ALL, none, 1), v);
   }
   return v;
}

/* VSCR.SAT is set by any bit of it */
static void pcg_saturated(struct pcg *p, uint32_t v)
{
   pcg_set(p, PCG_SAT, pcg_v2(p, CG_OR_X, pcg_get(p, PCG_SAT), v));
}

/* The result of a comparison, and whether it is so for all or none */
static void pcg_vcompared(struct pcg *p, uint32_t v)
{
   pcg_set_vr(p, PCG_RD(p->op), v);
   if (PCG_OE(p->op))
   {
      const uint32_t all = cg_add_aux(p->f, CG_VTEST, 1, CG_I1, v, 0, 0), no = pcg_num(p, CG_I1, 0);
      pcg_set_field(p, 6, all, no, cg_add_aux(p->f, CG_VTEST, 0, CG_I1, v, 0, 0), no);
   }
}

/* a > b of numbers without a sign, size of enum cg_v2: 0 8, 1 16, 2 32 bits */
static uint32_t pcg_vabove(struct pcg *p, int size, uint32_t a, uint32_t b)
{
   return pcg_vnot(p, pcg_v2(p, CG_EQ_8 + size, pcg_v2(p, CG_MIN_U8 + size, a, b), a));
}

/* The lower or the upper two of four floats, as doubles */
static uint32_t pcg_vdouble(struct pcg *p, uint32_t v, uint32_t upper)
{
   if (upper)
      v = pcg_vparts(p, v, CG_NO, 8, 1, 0);
   return cg_add_aux(p->f, CG_V1, CG_2F32_2F64, CG_V128, v, 0, 0);
}

/* a * b + c of floats, rounded once; minus: a * b - c, and of that the negative */
static int pcg_vmultiply_add(struct pcg *p, int minus)
{
   const uint32_t op = p->op, a = pcg_vr(p, PCG_RA(op)), b = pcg_vr(p, PCG_RB(op)), c = pcg_vr(p, PCG_RC(op));
   const int fma = (p->in->flags & PPU_CG_FMA) != 0;
   uint32_t v, word, x, y, z;

   if (pcg_vsame(p, b, &word) && word == (minus ? 0 : 0x80000000u))
   {
      /* What is added is nothing */
      v = pcg_v2(p, CG_FMUL_4F32, a, c);
      if (minus)
         v = pcg_v2(p, CG_XOR_X, v, pcg_splat(p, 0x80000000u));
   }
   else if (pcg_vsame(p, b, &word) && !fma && word == (minus ? 0x80000000u : 0))
   {
      v = pcg_v2(p, CG_FMUL_4F32, a, c);
      v = pcg_v2(p, minus ? CG_FSUB_4F32 : CG_FADD_4F32, v, pcg_splat(p, 0));
      if (minus)
         v = pcg_v2(p, CG_XOR_X, v, pcg_splat(p, 0x80000000u));
   }
   else if (fma)
   {
      if (!(p->in->has & CG_HAS_FMA))
         return pcg_not_done(p);
      if (minus)
         v = pcg_v2(p, CG_XOR_X, b, pcg_splat(p, 0x80000000u));
      else
         v = b;
      v = cg_add_aux(p->f, CG_FMA, 1, CG_V128, a, c, v);
      if (minus)
         v = pcg_v2(p, CG_XOR_X, v, pcg_splat(p, 0x80000000u));
   }
   else
   {
      /* With twice the bits nothing is lost before the end */
      if ((p->in->has & (CG_HAS_AVX2 | CG_HAS_FMA)) == (CG_HAS_AVX2 | CG_HAS_FMA))
      {
         x = cg_add_aux(p->f, CG_V1, CG_4F32_4F64, CG_V256, a, 0, 0);
         z = cg_add_aux(p->f, CG_V1, CG_4F32_4F64, CG_V256, b, 0, 0);
         y = cg_add_aux(p->f, CG_V1, CG_4F32_4F64, CG_V256, c, 0, 0);
         if (minus)
         {
            v = cg_add_aux(p->f, CG_V2, CG_FMUL_4F64, CG_V256, x, y, 0);
            v = cg_add_aux(p->f, CG_V2, CG_FSUB_4F64, CG_V256, v, z, 0);
            v = cg_add_aux(p->f, CG_V1, CG_NEG_4F64, CG_V256, v, 0, 0);
         }
         else
            v = cg_add_aux(p->f, CG_FMA, 0, CG_V256, x, y, z);
         v = cg_add_aux(p->f, CG_V1, CG_4F64_4F32, CG_V128, v, 0, 0);
      }
      else
      {
         /* (a product has no more bits than there are: the same without
          * the instruction) */
         uint32_t half[2], i;
         for (i = 0; i < 2; i++)
         {
            x = pcg_vdouble(p, a, i);
            y = pcg_vdouble(p, c, i);
            z = pcg_vdouble(p, b, i);
            x = pcg_v2(p, minus ? CG_FSUB_2F64 : CG_FADD_2F64, pcg_v2(p, CG_FMUL_2F64, x, y), z);
            half[i] = cg_add_aux(p->f, CG_V1, CG_2F64_2F32, CG_V128, x, 0, 0);
         }
         v = pcg_vparts(p, half[0], half[1], 8, 0, 2);
         if (minus)
            v = pcg_v2(p, CG_XOR_X, v, pcg_splat(p, 0x80000000u));
      }
   }
   pcg_set_vr(p, PCG_RD(op), pcg_vresult(p, v, 0));
   return 1;
}

static void pcg_vpermute(struct pcg *p)
{
   const uint32_t op = p->op, a = pcg_vr(p, PCG_RA(op)), b = pcg_vr(p, PCG_RB(op)), c = pcg_vr(p, PCG_RC(op));
   const uint32_t *words = pcg_vknown(p, c);
   uint32_t v, i;

   if (words)
   {
      uint8_t from[16];
      for (i = 0; i < 16; i++)
         from[i] = (uint8_t)(~(words[i / 4] >> i % 4 * 8) & 31);
      v = pcg_vbytes(p, b, a, from);
   }
   else if (PCG_RA(op) == PCG_RB(op))
      v = pcg_v2(p, CG_BYTES, a, pcg_v2(p, CG_ANDNOT_X, c, pcg_splat(p, 0x0F0F0F0Fu)));
   else if ((p->in->flags & PPU_CG_AVX512_ICL) && (p->in->has & CG_HAS_VBMI))
   {
      v = pcg_vnot(p, c);
      if (p->in->flags & PPU_CG_FAST_PERMB2)
         v = cg_vx(p->f, CG_VX_PERMB2, CG_V128, v, b, a, 0);
      else
         v = cg_vx(p->f, CG_VX_PERMB_LOW, CG_V128, v, cg_add_aux(p->f, CG_V2, CG_JOIN_V256, CG_V256, b, a, 0), CG_NO, 0);
   }
   else
   {
      const uint32_t from = pcg_v2(p, CG_ANDNOT_X, c, pcg_splat(p, 0x1F1F1F1Fu));
      const uint32_t of_a = pcg_v2(p, CG_BYTES, a, from), of_b = pcg_v2(p, CG_BYTES, b, from);
      /* (which of them is in the bit above those) */
      const uint32_t high = pcg_v2(p, CG_AND_X, pcg_vall(p, CG_SHL_16_ALL, c, 3), pcg_splat(p, 0xF8F8F8F8u));
      if (p->in->has & CG_HAS_AVX)
         v = cg_add_aux(p->f, CG_VBLEND, 1, CG_V128, high, of_b, of_a);
      else
         v = pcg_vblend(p, pcg_v2(p, CG_GT_S8, high, pcg_splat(p, 0xFFFFFFFFu)), of_a, of_b);
   }
   pcg_set_vr(p, PCG_RD(op), v);
}

static void pcg_vselect(struct pcg *p)
{
   const uint32_t op = p->op, c = pcg_vr(p, PCG_RC(op));
   const uint32_t *words = pcg_vknown(p, c);
   uint32_t a, b, i, bytes = words != NULL;

   for (i = 0; bytes && i < 16; i++)
   {
      const uint32_t byte = words[i / 4] >> i % 4 * 8 & 0xFF;
      bytes = !byte || byte == 0xFF;
   }
   a = pcg_vr(p, PCG_RA(op));
   b = pcg_vr(p, PCG_RB(op));
   if (bytes)
      a = pcg_vblend(p, c, b, a);
   else
      a = pcg_v2(p, CG_OR_X, pcg_v2(p, CG_AND_X, b, c), pcg_v2(p, CG_ANDNOT_X, c, a));
   pcg_set_vr(p, PCG_RD(op), a);
}

/* All 8, 16 or 32 bits by one number, less than that. op: 0 left, 1 right,
 * 2 right with the sign */
static uint32_t pcg_vshift_all(struct pcg *p, unsigned int size, int op, uint32_t a, uint32_t n)
{
   static const uint8_t all[2][3] =
   {
      { CG_SHL_16_ALL, CG_LSHR_16_ALL, CG_ASHR_16_ALL }, { CG_SHL_32_ALL, CG_LSHR_32_ALL, CG_ASHR_32_ALL }
   };
   uint32_t v, sign;

   if (!n)
      return a;
   if (size > 8)
      return pcg_vall(p, all[size == 32][op], a, n);
   v = pcg_vall(p, op ? CG_LSHR_16_ALL : CG_SHL_16_ALL, a, n);
   v = pcg_v2(p, CG_AND_X, v, pcg_splat(p, (op ? 0xFFu >> n : 0xFFu << n & 0xFF) * 0x01010101u));
   if (op < 2)
      return v;
   sign = pcg_splat(p, (0x80u >> n) * 0x01010101u);
   return pcg_v2(p, CG_SUB_8, pcg_v2(p, CG_XOR_X, v, sign), sign);
}

/* Whether it is by one number for all, as far as that counts */
static int pcg_vone(const struct pcg *p, unsigned int size, uint32_t v, uint32_t *n)
{
   if (!pcg_vsame(p, v, n))
      return 0;
   if (size < 32 && ((*n ^ *n >> 16) & (size == 8 ? 0x0707u : 0x000Fu)))
      return 0;
   if (size == 8 && ((*n ^ *n >> 8) & 7))
      return 0;
   *n &= size - 1;
   return 1;
}

/* Each by its own number, of which only the bits count that can be */
static uint32_t pcg_vshift(struct pcg *p, unsigned int size, int op, uint32_t a, uint32_t b)
{
   static const uint8_t each[] = { CG_SHL_32, CG_LSHR_32, CG_ASHR_32 };
   uint32_t n, by, v, w, high;

   if (pcg_vone(p, size, b, &n))
      return pcg_vshift_all(p, size, op, a, n);
   if (size == 32 && (p->in->has & (CG_HAS_AVX2 | CG_HAS_EACH)))
      return pcg_v2(p, each[op], a, pcg_v2(p, CG_AND_X, b, pcg_splat(p, 31)));
   if (size == 16 && (p->in->has & (CG_HAS_AVX2 | CG_HAS_EACH)))
   {
      /* As 32 bits, one half of them after the other */
      high = pcg_splat(p, 0xFFFF0000u);
      by   = pcg_v2(p, CG_AND_X, b, pcg_splat(p, 0x000F000Fu));
      v    = pcg_v2(p, CG_ANDNOT_X, high, by);
      w    = pcg_vall(p, CG_LSHR_32_ALL, by, 16);
      if (op == 2)
         v = pcg_v2(p, each[2], pcg_vall(p, CG_ASHR_32_ALL, pcg_vall(p, CG_SHL_32_ALL, a, 16), 16), v);
      else
         v = pcg_v2(p, each[op], op ? pcg_v2(p, CG_ANDNOT_X, high, a) : a, v);
      w = pcg_v2(p, each[op], op ? a : pcg_v2(p, CG_AND_X, a, high), w);
      return pcg_v2(p, CG_OR_X, pcg_v2(p, CG_ANDNOT_X, high, v), pcg_v2(p, CG_AND_X, w, high));
   }
   /* By 1, 2, 4 and so on, each where it is in the number */
   for (n = 1; n < size; n *= 2)
   {
      const uint32_t bit = pcg_splat(p, n * (size == 8 ? 0x01010101u : size == 16 ? 0x00010001u : 1));
      by = pcg_v2(p, size == 8 ? CG_EQ_8 : size == 16 ? CG_EQ_16 : CG_EQ_32, pcg_v2(p, CG_AND_X, b, bit), bit);
      a  = pcg_vblend(p, by, pcg_vshift_all(p, size, op, a, n), a);
   }
   return a;
}

/* Turned to the left, each by its own number */
static uint32_t pcg_vrotate(struct pcg *p, unsigned int size, uint32_t a, uint32_t b)
{
   uint32_t back, n;

   if (pcg_vone(p, size, b, &n))
      return n ? pcg_v2(p, CG_OR_X, pcg_vshift_all(p, size, 0, a, n), pcg_vshift_all(p, size, 1, a, size - n)) : a;
   back = pcg_v2(p, size == 8 ? CG_SUB_8 : size == 16 ? CG_SUB_16 : CG_SUB_32, pcg_splat(p, 0), b);
   return pcg_v2(p, CG_OR_X, pcg_vshift(p, size, 0, a, b), pcg_vshift(p, size, 1, a, back));
}

/* All 128 bits by up to 7, which is what every byte of b says; each byte by
 * its own when they are not the same */
static uint32_t pcg_vshift_whole(struct pcg *p, int right, uint32_t a, uint32_t b)
{
   const uint32_t next = pcg_vall(p, right ? CG_LSHR_BYTES : CG_SHL_BYTES, a, 1);
   const uint32_t rest = pcg_vshift(p, 8, !right, pcg_vshift_all(p, 8, !right, next, 1), pcg_vnot(p, b));
   return pcg_v2(p, CG_OR_X, pcg_vshift(p, 8, right, a, b), rest);
}

/* And by up to 15 bytes, which is in the lowest one of b */
static uint32_t pcg_vshift_bytes(struct pcg *p, int right, uint32_t a, uint32_t b)
{
   static const uint32_t left_words[]  = { 0x03020100u, 0x07060504u, 0x0B0A0908u, 0x0F0E0D0Cu };
   static const uint32_t right_words[] = { 0x73727170u, 0x77767574u, 0x7B7A7978u, 0x7F7E7D7Cu };
   uint32_t n = pcg_v2(p, CG_AND_X, pcg_vall(p, CG_LSHR_32_ALL, b, 3), pcg_splat(p, 0x0F0F0F0Fu));

   n = pcg_vparts(p, n, CG_NO, 1, 0, 0);
   n = pcg_v2(p, right ? CG_ADD_8 : CG_SUB_8, cg_vconst(p->f, CG_V128, right ? right_words : left_words), n);
   return pcg_v2(p, CG_BYTES, a, n);
}

/* a + b or a - b of 32 bits, what is too large as near as there is */
static uint32_t pcg_vnear_words(struct pcg *p, int with_sign, int minus, uint32_t a, uint32_t b)
{
   const uint32_t simple = pcg_v2(p, minus ? CG_SUB_32 : CG_ADD_32, a, b);
   uint32_t v, over;

   if (!with_sign)
      v = minus ? pcg_v2(p, CG_SUB_32, pcg_v2(p, CG_MAX_U32, a, b), b) :
         pcg_v2(p, CG_ADD_32, a, pcg_v2(p, CG_MIN_U32, b, pcg_vnot(p, a)));
   else
   {
      over = pcg_v2(p, CG_XOR_X, simple, a);
      over = minus ? pcg_v2(p, CG_AND_X, over, pcg_v2(p, CG_XOR_X, a, b)) : pcg_v2(p, CG_ANDNOT_X, pcg_v2(p, CG_XOR_X, a, b), over);
      v    = pcg_v2(p, CG_XOR_X, pcg_vall(p, CG_ASHR_32_ALL, a, 31), pcg_splat(p, 0x7FFFFFFFu));
      v    = pcg_vblend(p, pcg_vall(p, CG_ASHR_32_ALL, over, 31), v, simple);
   }
   if (p->in->flags & PPU_CG_SAT)
      pcg_saturated(p, pcg_v2(p, CG_XOR_X, v, simple));
   return v;
}

/* (a + b + 1) / 2 */
static uint32_t pcg_vaverage(struct pcg *p, unsigned int size, int with_sign, uint32_t a, uint32_t b)
{
   if (size < 32)
   {
      const uint32_t top = pcg_splat(p, size == 8 ? 0x80808080u : 0x80008000u);
      if (with_sign)
      {
         a = pcg_v2(p, CG_XOR_X, a, top);
         b = pcg_v2(p, CG_XOR_X, b, top);
      }
      a = pcg_v2(p, size == 8 ? CG_AVG_U8 : CG_AVG_U16, a, b);
      return with_sign ? pcg_v2(p, CG_XOR_X, a, top) : a;
   }
   return pcg_v2(p, CG_SUB_32, pcg_v2(p, CG_OR_X, a, b), pcg_vshift_all(p, 32, with_sign ? 2 : 1, pcg_v2(p, CG_XOR_X, a, b), 1));
}

/* The upper or the lower half of each size bits, as size bits */
static uint32_t pcg_vhalf(struct pcg *p, unsigned int size, int upper, int with_sign, uint32_t a)
{
   if (!upper)
      a = pcg_vshift_all(p, size, 0, a, size / 2);
   return pcg_vshift_all(p, size, with_sign ? 2 : 1, a, size / 2);
}

/* The sum of both halves of each */
static uint32_t pcg_vsum(struct pcg *p, unsigned int size, int with_sign, uint32_t a)
{
   return pcg_v2(p, size == 16 ? CG_ADD_16 : CG_ADD_32, pcg_vhalf(p, size, 0, with_sign, a), pcg_vhalf(p, size, 1, with_sign, a));
}

/* Those of four registers but for the ones above */
static int pcg_vmultiply_sum(struct pcg *p)
{
   const uint32_t op = p->op, a = pcg_vr(p, PCG_RA(op)), b = pcg_vr(p, PCG_RB(op)), c = pcg_vr(p, PCG_RC(op));
   const int kind = (int)(op & 0x3F);
   uint32_t v, w, x, i;

   switch (kind)
   {
      case 32: /* vmhaddshs */
      case 33: /* vmhraddshs */
      {
         uint32_t half[2], over = CG_NO;
         for (i = 0; i < 2; i++)
         {
            x = i ? pcg_vparts(p, a, CG_NO, 8, 1, 0) : a;
            v = i ? pcg_vparts(p, b, CG_NO, 8, 1, 0) : b;
            w = i ? pcg_vparts(p, c, CG_NO, 8, 1, 0) : c;
            x = cg_add_aux(p->f, CG_V1, CG_I16_I32, CG_V128, x, 0, 0);
            v = pcg_v2(p, CG_MUL_32, x, cg_add_aux(p->f, CG_V1, CG_I16_I32, CG_V128, v, 0, 0));
            if (kind == 33)
               v = pcg_v2(p, CG_ADD_32, v, pcg_splat(p, 0x4000));
            v = pcg_v2(p, CG_ADD_32, pcg_vall(p, CG_ASHR_32_ALL, v, 15), cg_add_aux(p->f, CG_V1, CG_I16_I32, CG_V128, w, 0, 0));
            half[i] = v;
            v    = pcg_vall(p, CG_LSHR_32_ALL, pcg_v2(p, CG_ADD_32, v, pcg_splat(p, 0x8000)), 16);
            over = i ? pcg_v2(p, CG_OR_X, over, v) : v;
         }
         pcg_set_vr(p, PCG_RD(op), pcg_v2(p, CG_PACKS_S32, half[0], half[1]));
         if (p->in->flags & PPU_CG_SAT)
            pcg_saturated(p, over);
         return 1;
      }
      case 36: /* vmsumubm */
      case 37: /* vmsummbm: a's have a sign */
         v = pcg_v2(p, CG_MUL_16, pcg_vhalf(p, 16, 0, kind == 37, a), pcg_vhalf(p, 16, 0, 0, b));
         w = pcg_v2(p, CG_MUL_16, pcg_vhalf(p, 16, 1, kind == 37, a), pcg_vhalf(p, 16, 1, 0, b));
         v = pcg_v2(p, CG_ADD_32, pcg_vsum(p, 32, kind == 37, v), pcg_vsum(p, 32, kind == 37, w));
         pcg_set_vr(p, PCG_RD(op), pcg_v2(p, CG_ADD_32, v, c));
         return 1;
      case 38: /* vmsumuhm */
      case 39: /* vmsumuhs */
         x = pcg_v2(p, CG_MUL_32, pcg_vhalf(p, 32, 0, 0, a), pcg_vhalf(p, 32, 0, 0, b));
         v = pcg_v2(p, CG_ADD_32, x, pcg_v2(p, CG_MUL_32, pcg_vhalf(p, 32, 1, 0, a), pcg_vhalf(p, 32, 1, 0, b)));
         w = pcg_v2(p, CG_ADD_32, v, c);
         if (kind == 39)
         {
            /* (a sum is less than what is in it when it was too large) */
            x = pcg_v2(p, CG_OR_X, pcg_vabove(p, 2, x, v), pcg_vabove(p, 2, v, w));
            w = pcg_v2(p, CG_OR_X, w, x);
            if (p->in->flags & PPU_CG_SAT)
               pcg_saturated(p, x);
         }
         pcg_set_vr(p, PCG_RD(op), w);
         return 1;
      case 40: /* vmsumshm */
         pcg_set_vr(p, PCG_RD(op), pcg_v2(p, CG_ADD_32, pcg_v2(p, CG_MADD_S16, a, b), c));
         return 1;
      case 41: /* vmsumshs */
         v = pcg_v2(p, CG_MADD_S16, a, b);
         w = pcg_v2(p, CG_ADD_32, v, c);
         /* (0x80000000 is that number without a sign) */
         v = pcg_v2(p, CG_XOR_X, v, pcg_v2(p, CG_EQ_32, v, pcg_splat(p, 0x80000000u)));
         x = pcg_v2(p, CG_ANDNOT_X, pcg_v2(p, CG_XOR_X, c, v), pcg_v2(p, CG_XOR_X, v, w));
         x = pcg_vall(p, CG_ASHR_32_ALL, x, 31);
         v = pcg_v2(p, CG_XOR_X, pcg_vall(p, CG_ASHR_32_ALL, c, 31), pcg_splat(p, 0x7FFFFFFFu));
         pcg_set_vr(p, PCG_RD(op), pcg_vblend(p, x, v, w));
         if (p->in->flags & PPU_CG_SAT)
            pcg_saturated(p, x);
         return 1;
      default:
         return 0;
   }
}

/* a + b as near as 32 bits have it, in place of the 32 bits at which of v */
static uint32_t pcg_vsum_long(struct pcg *p, uint32_t v, uint32_t which, uint32_t sum)
{
   const uint32_t least = pcg_num(p, CG_I64, ~(uint64_t)0x7FFFFFFF), most = pcg_num(p, CG_I64, 0x7FFFFFFF);
   uint32_t is;

   is = pcg_select(p, pcg_compare(p, CG_SLT, sum, least), least, sum);
   is = pcg_select(p, pcg_compare(p, CG_SGT, is, most), most, is);
   if (p->in->flags & PPU_CG_SAT)
      pcg_saturated(p, cg_add_aux(p->f, CG_V1, CG_BITS_I64_F64, CG_V128, pcg_two(p, CG_XOR, is, sum), 0, 0));
   return cg_add_aux(p->f, CG_VINSERT, CG_PART_32 + (int)which, CG_V128, v, pcg_trunc(p, CG_I32, is), 0);
}

static uint32_t pcg_vword_long(struct pcg *p, uint32_t v, uint32_t which)
{
   return pcg_sext(p, CG_I64, cg_add_aux(p->f, CG_VPART, CG_PART_32 + (int)which, CG_I32, v, 0, 0));
}

/* 5, 6 or 1 and 5 bits of a color: each four of 32 bits */
static uint32_t pcg_vpixels(struct pcg *p, uint32_t v)
{
   uint32_t r = pcg_vall(p, CG_LSHR_32_ALL, pcg_v2(p, CG_AND_X, v, pcg_splat(p, 0x01F80000u)), 9);

   r = pcg_v2(p, CG_OR_X, r, pcg_vall(p, CG_LSHR_32_ALL, pcg_v2(p, CG_AND_X, v, pcg_splat(p, 0xF800u)), 6));
   return pcg_v2(p, CG_OR_X, r, pcg_vall(p, CG_LSHR_32_ALL, pcg_v2(p, CG_AND_X, v, pcg_splat(p, 0xF8u)), 3));
}

/* The 4 as 2 of b and then a: what is too large as near as there is */
static void pcg_vpack(struct pcg *p, uint32_t xo)
{
   const uint32_t a = pcg_vr(p, PCG_RA(p->op)), b = pcg_vr(p, PCG_RB(p->op));
   uint32_t x = a, y = b, v;
   int op, down = 8, from = 16;

   switch (xo)
   {
      case 142: /* vpkuhus */
         op = CG_PACKUS_S16;
         x  = pcg_v2(p, CG_MIN_U16, a, pcg_splat(p, 0x00FF00FFu));
         y  = pcg_v2(p, CG_MIN_U16, b, pcg_splat(p, 0x00FF00FFu));
         break;
      case 206: /* vpkuwus */
         op = CG_PACKUS_S32;
         x  = pcg_v2(p, CG_MIN_U32, a, pcg_splat(p, 0xFFFF));
         y  = pcg_v2(p, CG_MIN_U32, b, pcg_splat(p, 0xFFFF));
         break;
      case 270: op = CG_PACKUS_S16; break; /* vpkshus */
      case 334: op = CG_PACKUS_S32; break; /* vpkswus */
      case 398: op = CG_PACKS_S16; break;  /* vpkshss */
      default:  op = CG_PACKS_S32; break;  /* vpkswss */
   }
   pcg_set_vr(p, PCG_RD(p->op), pcg_v2(p, op, y, x));
   if (!(p->in->flags & PPU_CG_SAT))
      return;
   if (op == CG_PACKUS_S32 || op == CG_PACKS_S32)
      down = 16, from = 32;
   x = a;
   y = b;
   if (op == CG_PACKS_S16 || op == CG_PACKS_S32)
   {
      v = pcg_splat(p, from == 16 ? 0x00800080u : 0x8000);
      x = pcg_v2(p, from == 16 ? CG_ADD_16 : CG_ADD_32, a, v);
      y = pcg_v2(p, from == 16 ? CG_ADD_16 : CG_ADD_32, b, v);
   }
   pcg_saturated(p, pcg_vshift_all(p, (unsigned int)from, 1, pcg_v2(p, CG_OR_X, x, y), (uint32_t)down));
}

/* 2 to the power of each, or of what that is each */
static void pcg_vpowers(struct pcg *p, const char *name)
{
   const uint32_t b = pcg_vr(p, PCG_RB(p->op));
   uint32_t v = pcg_splat(p, 0), i;

   for (i = 0; i < 4; i++)
   {
      uint32_t x = cg_add_aux(p->f, CG_VPART, CG_PART_32 + (int)i, CG_I32, b, 0, 0);
      x = pcg_v1(p, CG_BITS_I32_F32, CG_F32, x);
      x = cg_call(p->f, CG_F32, CG_CALL_C, 0, cg_object_name(p->object, name, 5), 0, &x, 1);
      v = cg_add_aux(p->f, CG_VINSERT, CG_PART_32 + (int)i, CG_V128, v, pcg_v1(p, CG_BITS_F32_I32, CG_I32, x), 0);
   }
   pcg_set_vr(p, PCG_RD(p->op), pcg_vresult(p, v, 1));
}

/* d = a op b, sat: what it is when nothing is too large, and VSCR.SAT when
 * it was */
static void pcg_vsimple(struct pcg *p, int op, int sat)
{
   const uint32_t a = pcg_vr(p, PCG_RA(p->op)), b = pcg_vr(p, PCG_RB(p->op));
   const uint32_t v = pcg_v2(p, op, a, b);

   pcg_set_vr(p, PCG_RD(p->op), v);
   if (sat >= 0 && (p->in->flags & PPU_CG_SAT))
      pcg_saturated(p, pcg_v2(p, CG_XOR_X, v, pcg_v2(p, sat, a, b)));
}

static void pcg_vfloat(struct pcg *p, int op)
{
   const uint32_t a = pcg_vr(p, PCG_RA(p->op)), b = pcg_vr(p, PCG_RB(p->op));
   pcg_set_vr(p, PCG_RD(p->op), pcg_vresult(p, pcg_v2(p, op, a, b), 0));
}

static void pcg_vfloat_one(struct pcg *p, int op)
{
   pcg_set_vr(p, PCG_RD(p->op), pcg_vresult(p, cg_add_aux(p->f, CG_V1, op, CG_V128, pcg_vr(p, PCG_RB(p->op)), 0, 0), 0));
}

/* The larger, or the smaller; b when that is no number */
static void pcg_vfloat_most(struct pcg *p, int over)
{
   const uint32_t a = pcg_vr(p, PCG_RA(p->op)), b = pcg_vr(p, PCG_RB(p->op));
   const uint32_t which = pcg_v2(p, CG_OR_X, pcg_v2(p, over, a, b), pcg_v2(p, CG_UNO_4F32, b, b));
   pcg_set_vr(p, PCG_RD(p->op), pcg_vresult(p, pcg_vblend(p, which, b, a), 1));
}

/* 2 to the n, as a float has it */
static uint32_t pcg_vpower(struct pcg *p, int n)
{
   return pcg_splat(p, (uint32_t)(127 + n) << 23);
}

static void pcg_vfrom_whole(struct pcg *p, int with_sign)
{
   const uint32_t b = pcg_vr(p, PCG_RB(p->op));
   uint32_t v;

   if (with_sign)
      v = cg_add_aux(p->f, CG_V1, CG_4I32_4F32, CG_V128, b, 0, 0);
   else if (p->in->flags & PPU_CG_AVX512)
      v = cg_vx(p->f, CG_VX_4U32_4F32, CG_V128, b, CG_NO, CG_NO, 0);
   else
   {
      const uint32_t high = pcg_vall(p, CG_LSHR_32_ALL, b, 9);
      const uint32_t low  = pcg_v2(p, CG_SUB_32, b, pcg_vall(p, CG_SHL_32_ALL, high, 9));
      v = pcg_v2(p, CG_FMUL_4F32, cg_add_aux(p->f, CG_V1, CG_4I32_4F32, CG_V128, high, 0, 0), pcg_vpower(p, 9));
      v = pcg_v2(p, CG_FADD_4F32, v, cg_add_aux(p->f, CG_V1, CG_4I32_4F32, CG_V128, low, 0, 0));
   }
   pcg_set_vr(p, PCG_RD(p->op), pcg_v2(p, CG_FMUL_4F32, v, pcg_vpower(p, -(int)PCG_RA(p->op))));
}

static void pcg_vto_whole(struct pcg *p)
{
   const uint32_t b      = pcg_vr(p, PCG_RB(p->op));
   const uint32_t scaled = pcg_v2(p, CG_FMUL_4F32, b, pcg_vpower(p, (int)PCG_RA(p->op)));
   const uint32_t least  = pcg_splat(p, 0xCF000000u);
   const uint32_t under  = pcg_v2(p, CG_OLT_4F32, scaled, least);
   const uint32_t over   = pcg_v2(p, CG_OGE_4F32, scaled, pcg_splat(p, 0x4F000000u));
   uint32_t v            = cg_add_aux(p->f, CG_V1, CG_4F32_4I32, CG_V128, pcg_vblend(p, under, least, scaled), 0, 0);

   if (p->in->flags & PPU_CG_FIX_VNAN)
      v = pcg_vblend(p, pcg_v2(p, CG_UNO_4F32, b, b), pcg_splat(p, 0), v);
   pcg_set_vr(p, PCG_RD(p->op), pcg_vblend(p, over, pcg_splat(p, 0x7FFFFFFFu), v));
   if (p->in->flags & PPU_CG_SAT)
      pcg_saturated(p, pcg_v2(p, CG_OR_X, under, over));
}

/* The same to numbers without a sign */
static void pcg_vto_whole_unsigned(struct pcg *p)
{
   const uint32_t b      = pcg_vr(p, PCG_RB(p->op));
   const uint32_t scaled = pcg_v2(p, CG_FMUL_4F32, b, pcg_vpower(p, (int)PCG_RA(p->op)));
   const uint32_t under  = pcg_v2(p, CG_OLT_4F32, scaled, pcg_splat(p, 0));
   const uint32_t over   = pcg_v2(p, CG_OGE_4F32, scaled, pcg_vpower(p, 32));
   uint32_t x            = pcg_v2(p, CG_ANDNOT_X, under, scaled), v, w;

   if (p->in->flags & PPU_CG_AVX512)
      v = cg_vx(p->f, CG_VX_4F32_4U32, CG_V128, x, CG_NO, CG_NO, 0);
   else
   {
      /* (what has its highest bit is 0x80000000 from the first, and what is
       * over that from the second) */
      v = cg_add_aux(p->f, CG_V1, CG_4F32_4I32, CG_V128, x, 0, 0);
      w = cg_add_aux(p->f, CG_V1, CG_4F32_4I32, CG_V128, pcg_v2(p, CG_FSUB_4F32, x, pcg_vpower(p, 31)), 0, 0);
      v = pcg_v2(p, CG_OR_X, v, pcg_v2(p, CG_AND_X, w, pcg_vall(p, CG_ASHR_32_ALL, v, 31)));
   }
   if (p->in->flags & PPU_CG_FIX_VNAN)
      v = pcg_vblend(p, pcg_v2(p, CG_UNO_4F32, b, b), pcg_splat(p, 0), v);
   pcg_set_vr(p, PCG_RD(p->op), pcg_v2(p, CG_OR_X, v, over));
   if (p->in->flags & PPU_CG_SAT)
      pcg_saturated(p, pcg_v2(p, CG_OR_X, under, over));
}

/* Those that are not in most programs */
static int pcg_opcode_4_seldom(struct pcg *p)
{
   const uint32_t op = p->op, rd = PCG_RD(op), xo = op & 0x7FF;
   const uint32_t a = pcg_vr(p, PCG_RA(op)), b = pcg_vr(p, PCG_RB(op));
   uint32_t v, w, no;

   switch (xo & 0x3FF)
   {
      case 966: /* vcmpbfp */
         v = pcg_v2(p, CG_AND_X, pcg_v2(p, CG_UGT_4F32, a, b), pcg_splat(p, 0x80000000u));
         w = pcg_v2(p, CG_ULT_4F32, a, pcg_v2(p, CG_XOR_X, b, pcg_splat(p, 0x80000000u)));
         v = pcg_v2(p, CG_OR_X, v, pcg_v2(p, CG_AND_X, w, pcg_splat(p, 0x40000000u)));
         pcg_set_vr(p, rd, v);
         if (PCG_OE(op))
         {
            no = pcg_num(p, CG_I1, 0);
            pcg_set_field(p, 6, no, no, cg_add_aux(p->f, CG_VTEST, 0, CG_I1, v, 0, 0), no);
         }
         return 1;
      default: break;
   }

   switch (xo)
   {
      case 384:  /* vaddcuw */
         v = pcg_vabove(p, 2, b, pcg_vnot(p, a));
         pcg_set_vr(p, rd, pcg_vall(p, CG_LSHR_32_ALL, v, 31));
         return 1;
      case 1408: /* vsubcuw */
         v = pcg_v2(p, CG_EQ_32, pcg_v2(p, CG_MAX_U32, a, b), a);
         pcg_set_vr(p, rd, pcg_vall(p, CG_LSHR_32_ALL, v, 31));
         return 1;
      case 640:  pcg_set_vr(p, rd, pcg_vnear_words(p, 0, 0, a, b)); return 1;
      case 896:  pcg_set_vr(p, rd, pcg_vnear_words(p, 1, 0, a, b)); return 1;
      case 1664: pcg_set_vr(p, rd, pcg_vnear_words(p, 0, 1, a, b)); return 1;
      case 1920: pcg_set_vr(p, rd, pcg_vnear_words(p, 1, 1, a, b)); return 1;
      case 1026: /* vavgub to vavgsw */
      case 1090:
      case 1154:
      case 1282:
      case 1346:
      case 1410:
         pcg_set_vr(p, rd, pcg_vaverage(p, 8u << (xo >> 6 & 3), (xo & 256) != 0, a, b));
         return 1;
      case 906:  pcg_vto_whole_unsigned(p); return 1;
      case 394:  pcg_vpowers(p, "exp2f"); return 1;
      case 458:  pcg_vpowers(p, "log2f"); return 1;
      case 782:  /* vpkpx */
         pcg_set_vr(p, rd, pcg_v2(p, CG_PACKUS_S32, pcg_vpixels(p, b), pcg_vpixels(p, a)));
         return 1;
      case 142: case 206: case 270: case 334: case 398: case 462:
         pcg_vpack(p, xo);
         return 1;
      case 4: case 68: case 132: /* vrlb, vrlh, vrlw */
         pcg_set_vr(p, rd, pcg_vrotate(p, 8u << (xo >> 6), a, b));
         return 1;
      case 260:  pcg_set_vr(p, rd, pcg_vshift(p, 8, 0, a, b)); return 1;
      case 516:  pcg_set_vr(p, rd, pcg_vshift(p, 8, 1, a, b)); return 1;
      case 772:  pcg_set_vr(p, rd, pcg_vshift(p, 8, 2, a, b)); return 1;
      case 452:  pcg_set_vr(p, rd, pcg_vshift_whole(p, 0, a, b)); return 1;
      case 708:  pcg_set_vr(p, rd, pcg_vshift_whole(p, 1, a, b)); return 1;
      case 1036: pcg_set_vr(p, rd, pcg_vshift_bytes(p, 0, a, b)); return 1;
      case 1100: pcg_set_vr(p, rd, pcg_vshift_bytes(p, 1, a, b)); return 1;
      case 8:    /* vmuloub, vmulosb, vmuleub, vmulesb */
      case 264:
      case 520:
      case 776:
         v = pcg_vhalf(p, 16, (xo & 512) != 0, (xo & 256) != 0, a);
         pcg_set_vr(p, rd, pcg_v2(p, CG_MUL_16, v, pcg_vhalf(p, 16, (xo & 512) != 0, (xo & 256) != 0, b)));
         return 1;
      case 1544: /* vsum4ubs */
      case 1800: /* vsum4sbs */
      case 1608: /* vsum4shs */
         v = xo == 1608 ? a : pcg_vsum(p, 16, xo == 1800, a);
         pcg_set_vr(p, rd, pcg_vnear_words(p, xo != 1544, 0, pcg_vsum(p, 32, xo != 1544, v), b));
         return 1;
      case 1672: /* vsum2sws */
         v = pcg_two(p, CG_ADD, pcg_two(p, CG_ADD, pcg_vword_long(p, a, 0), pcg_vword_long(p, a, 1)), pcg_vword_long(p, b, 0));
         w = pcg_two(p, CG_ADD, pcg_two(p, CG_ADD, pcg_vword_long(p, a, 2), pcg_vword_long(p, a, 3)), pcg_vword_long(p, b, 2));
         v = pcg_vsum_long(p, pcg_splat(p, 0), 0, v);
         pcg_set_vr(p, rd, pcg_vsum_long(p, v, 2, w));
         return 1;
      case 1928: /* vsumsws */
         v = pcg_two(p, CG_ADD, pcg_vword_long(p, a, 0), pcg_vword_long(p, a, 1));
         w = pcg_two(p, CG_ADD, pcg_vword_long(p, a, 2), pcg_vword_long(p, a, 3));
         v = pcg_two(p, CG_ADD, pcg_two(p, CG_ADD, v, w), pcg_vword_long(p, b, 0));
         pcg_set_vr(p, rd, pcg_vsum_long(p, pcg_splat(p, 0), 0, v));
         return 1;
      case 846:  /* vupkhpx, vupklpx */
      case 974:
         v = xo == 846 ? pcg_vparts(p, b, CG_NO, 8, 1, 0) : b;
         v = cg_add_aux(p->f, CG_V1, CG_I16_I32, CG_V128, v, 0, 0);
         w = pcg_v2(p, CG_AND_X, pcg_vall(p, CG_SHL_32_ALL, v, 6), pcg_splat(p, 0x001F0000u));
         w = pcg_v2(p, CG_OR_X, w, pcg_v2(p, CG_AND_X, pcg_vall(p, CG_SHL_32_ALL, v, 3), pcg_splat(p, 0x1F00u)));
         pcg_set_vr(p, rd, pcg_v2(p, CG_OR_X, w, pcg_v2(p, CG_AND_X, v, pcg_splat(p, 0xFF00001Fu))));
         return 1;
      case 1540: /* mfvscr */
         v = pcg_by(p, CG_SHL, pcg_zext(p, CG_I32, pcg_get(p, PCG_NJ)), 16);
         if (p->in->flags & PPU_CG_SAT)
         {
            w = pcg_not(p, cg_add_aux(p->f, CG_VTEST, 0, CG_I1, pcg_get(p, PCG_SAT), 0, 0));
            v = pcg_two(p, CG_OR, v, pcg_zext(p, CG_I32, w));
         }
         pcg_set_vr(p, rd, cg_add_aux(p->f, CG_V1, CG_BITS_I32_F32, CG_V128, v, 0, 0));
         return 1;
      case 1604: /* mtvscr */
         v = cg_add_aux(p->f, CG_VPART, CG_PART_32, CG_I32, b, 0, 0);
         w = pcg_trunc(p, CG_I1, pcg_by(p, CG_LSHR, v, 16));
         pcg_set(p, PCG_NJ, w);
         pcg_set(p, PCG_JM_MASK, pcg_select(p, w, pcg_num(p, CG_I32, 0x7F800000u), pcg_num(p, CG_I32, 0x7FFFFFFFu)));
         if (p->in->flags & PPU_CG_SAT)
            pcg_set(p, PCG_SAT, cg_add_aux(p->f, CG_V1, CG_BITS_I32_F32, CG_V128, pcg_by(p, CG_AND, v, 1), 0, 0));
         return 1;
      default: return 0;
   }
}

static int pcg_opcode_4(struct pcg *p)
{
   const uint32_t op = p->op, rd = PCG_RD(op), ra = PCG_RA(op), rb = PCG_RB(op);
   uint32_t v;

   switch (op & 0x3F)
   {
      case 34: /* vmladduhm */
         v = pcg_v2(p, CG_MUL_16, pcg_vr(p, ra), pcg_vr(p, rb));
         pcg_set_vr(p, rd, pcg_v2(p, CG_ADD_16, v, pcg_vr(p, PCG_RC(op))));
         return 1;
      case 42: pcg_vselect(p); return 1;
      case 43: pcg_vpermute(p); return 1;
      case 44: /* vsldoi */
         v = PCG_BITS(op, 22, 4);
         pcg_set_vr(p, rd, v ? pcg_vparts(p, pcg_vr(p, rb), pcg_vr(p, ra), 1, 16 - v, 1) : pcg_vr(p, ra));
         return 1;
      case 46: return pcg_vmultiply_add(p, 0);
      case 47: return pcg_vmultiply_add(p, 1);
      default: break;
   }
   if (op & 32)
      return pcg_vmultiply_sum(p);

   /* (those with a bit for the condition register have it at 21) */
   switch (op & 0x3FF)
   {
      case 6:   pcg_vcompared(p, pcg_v2(p, CG_EQ_8, pcg_vr(p, ra), pcg_vr(p, rb))); return 1;
      case 70:  pcg_vcompared(p, pcg_v2(p, CG_EQ_16, pcg_vr(p, ra), pcg_vr(p, rb))); return 1;
      case 134: pcg_vcompared(p, pcg_v2(p, CG_EQ_32, pcg_vr(p, ra), pcg_vr(p, rb))); return 1;
      case 198: pcg_vcompared(p, pcg_v2(p, CG_OEQ_4F32, pcg_vr(p, ra), pcg_vr(p, rb))); return 1;
      case 454: pcg_vcompared(p, pcg_v2(p, CG_OGE_4F32, pcg_vr(p, ra), pcg_vr(p, rb))); return 1;
      case 710: pcg_vcompared(p, pcg_v2(p, CG_OGT_4F32, pcg_vr(p, ra), pcg_vr(p, rb))); return 1;
      case 518: pcg_vcompared(p, pcg_vabove(p, 0, pcg_vr(p, ra), pcg_vr(p, rb))); return 1;
      case 582: pcg_vcompared(p, pcg_vabove(p, 1, pcg_vr(p, ra), pcg_vr(p, rb))); return 1;
      case 646: pcg_vcompared(p, pcg_vabove(p, 2, pcg_vr(p, ra), pcg_vr(p, rb))); return 1;
      case 774: pcg_vcompared(p, pcg_v2(p, CG_GT_S8, pcg_vr(p, ra), pcg_vr(p, rb))); return 1;
      case 838: pcg_vcompared(p, pcg_v2(p, CG_GT_S16, pcg_vr(p, ra), pcg_vr(p, rb))); return 1;
      case 902: pcg_vcompared(p, pcg_v2(p, CG_GT_S32, pcg_vr(p, ra), pcg_vr(p, rb))); return 1;
      default:  break;
   }

   switch (op & 0x7FF)
   {
      case 0:    pcg_vsimple(p, CG_ADD_8, -1); return 1;
      case 64:   pcg_vsimple(p, CG_ADD_16, -1); return 1;
      case 128:  pcg_vsimple(p, CG_ADD_32, -1); return 1;
      case 1024: pcg_vsimple(p, CG_SUB_8, -1); return 1;
      case 1088: pcg_vsimple(p, CG_SUB_16, -1); return 1;
      case 1152: pcg_vsimple(p, CG_SUB_32, -1); return 1;
      case 512:  pcg_vsimple(p, CG_ADDS_U8, CG_ADD_8); return 1;
      case 576:  pcg_vsimple(p, CG_ADDS_U16, CG_ADD_16); return 1;
      case 768:  pcg_vsimple(p, CG_ADDS_S8, CG_ADD_8); return 1;
      case 832:  pcg_vsimple(p, CG_ADDS_S16, CG_ADD_16); return 1;
      case 1536: pcg_vsimple(p, CG_SUBS_U8, CG_SUB_8); return 1;
      case 1600: pcg_vsimple(p, CG_SUBS_U16, CG_SUB_16); return 1;
      case 1792: pcg_vsimple(p, CG_SUBS_S8, CG_SUB_8); return 1;
      case 1856: pcg_vsimple(p, CG_SUBS_S16, CG_SUB_16); return 1;
      case 2:    pcg_vsimple(p, CG_MAX_U8, -1); return 1;
      case 66:   pcg_vsimple(p, CG_MAX_U16, -1); return 1;
      case 130:  pcg_vsimple(p, CG_MAX_U32, -1); return 1;
      case 258:  pcg_vsimple(p, CG_MAX_S8, -1); return 1;
      case 322:  pcg_vsimple(p, CG_MAX_S16, -1); return 1;
      case 386:  pcg_vsimple(p, CG_MAX_S32, -1); return 1;
      case 514:  pcg_vsimple(p, CG_MIN_U8, -1); return 1;
      case 578:  pcg_vsimple(p, CG_MIN_U16, -1); return 1;
      case 642:  pcg_vsimple(p, CG_MIN_U32, -1); return 1;
      case 770:  pcg_vsimple(p, CG_MIN_S8, -1); return 1;
      case 834:  pcg_vsimple(p, CG_MIN_S16, -1); return 1;
      case 898:  pcg_vsimple(p, CG_MIN_S32, -1); return 1;
      case 1028: pcg_vsimple(p, CG_AND_X, -1); return 1;
      case 1156: pcg_vsimple(p, CG_OR_X, -1); return 1;
      case 1092: pcg_set_vr(p, rd, pcg_v2(p, CG_ANDNOT_X, pcg_vr(p, rb), pcg_vr(p, ra))); return 1;
      case 1284: pcg_set_vr(p, rd, pcg_vnot(p, pcg_v2(p, CG_OR_X, pcg_vr(p, ra), pcg_vr(p, rb)))); return 1;
      case 1220:
         if (ra == rb)
            pcg_set_vr(p, rd, pcg_splat(p, 0));
         else
            pcg_vsimple(p, CG_XOR_X, -1);
         return 1;

      case 10:   pcg_vfloat(p, CG_FADD_4F32); return 1;
      case 74:   pcg_vfloat(p, CG_FSUB_4F32); return 1;
      case 1034: pcg_vfloat_most(p, CG_OLT_4F32); return 1;
      case 1098: pcg_vfloat_most(p, CG_OGT_4F32); return 1;
      case 522:  pcg_vfloat_one(p, CG_NEAR_4F32); return 1;
      case 586:  pcg_vfloat_one(p, CG_TRUNC_4F32); return 1;
      case 650:  pcg_vfloat_one(p, CG_CEIL_4F32); return 1;
      case 714:  pcg_vfloat_one(p, CG_FLOOR_4F32); return 1;
      case 266:  /* vrefp */
      case 330:  /* vrsqrtefp */
         v = pcg_vr(p, rb);
         if ((op & 0x7FF) == 330)
            v = cg_add_aux(p->f, CG_V1, CG_SQRT_4F32, CG_V128, v, 0, 0);
         pcg_set_vr(p, rd, pcg_vresult(p, pcg_v2(p, CG_FDIV_4F32, pcg_vpower(p, 0), v), 0));
         return 1;
      case 842:  pcg_vfrom_whole(p, 1); return 1;
      case 778:  pcg_vfrom_whole(p, 0); return 1;
      case 970:  pcg_vto_whole(p); return 1;

      /* From the second and the first, half of each, one by one */
      case 12:
      case 76:
      case 140:
      case 268:
      case 332:
      case 396:
      {
         const uint32_t size = 1u << (op >> 6 & 3), half = op & 256 ? 0 : 8 / size;
         uint8_t from[16];
         uint32_t i;
         for (i = 0; i < 16; i++)
            from[i] = (uint8_t)((half + i / size / 2) * size + i % size + (i / size % 2 ? 16 : 0));
         pcg_set_vr(p, rd, pcg_vbytes(p, pcg_vr(p, rb), pcg_vr(p, ra), from));
         return 1;
      }
      case 14:  pcg_set_vr(p, rd, pcg_vparts(p, pcg_vr(p, rb), pcg_vr(p, ra), 1, 0, 2)); return 1;
      case 78:  pcg_set_vr(p, rd, pcg_vparts(p, pcg_vr(p, rb), pcg_vr(p, ra), 2, 0, 2)); return 1;
      case 526: /* vupkhsb, vupkhsh, and of the lower half */
      case 590:
      case 654:
      case 718:
         v = pcg_vr(p, rb);
         if (!(op & 128))
            v = pcg_vparts(p, v, CG_NO, 8, 1, 0);
         pcg_set_vr(p, rd, cg_add_aux(p->f, CG_V1, op & 64 ? CG_I16_I32 : CG_I8_I16, CG_V128, v, 0, 0));
         return 1;
      case 524: pcg_set_vr(p, rd, pcg_vparts(p, pcg_vr(p, rb), CG_NO, 1, ~ra & 15, 0)); return 1;
      case 588: pcg_set_vr(p, rd, pcg_vparts(p, pcg_vr(p, rb), CG_NO, 2, ~ra & 7, 0)); return 1;
      case 652: pcg_set_vr(p, rd, pcg_vparts(p, pcg_vr(p, rb), CG_NO, 4, ~ra & 3, 0)); return 1;
      case 780:
      case 844:
      case 908:
         v = (uint32_t)pcg_signed(ra, 5);
         if ((op & 0x7FF) == 780)
            v = (v & 0xFF) * 0x01010101u;
         else if ((op & 0x7FF) == 844)
            v = (v & 0xFFFF) * 0x00010001u;
         pcg_set_vr(p, rd, pcg_splat(p, v));
         return 1;

      case 324: /* vslh, vslw, vsrh, vsrw, vsrah, vsraw */
      case 388:
      case 580:
      case 644:
      case 836:
      case 900:
         v = pcg_vr(p, ra);
         pcg_set_vr(p, rd, pcg_vshift(p, op & 128 ? 32 : 16, (int)(op >> 8 & 3) - 1, v, pcg_vr(p, rb)));
         return 1;

      case 72:   /* vmulouh, vmulosh, vmuleuh, vmulesh */
      case 328:
      case 584:
      case 840:
      {
         const uint32_t a = pcg_vr(p, ra), b = pcg_vr(p, rb);
         const int down = op & 256 ? CG_ASHR_32_ALL : CG_LSHR_32_ALL;
         uint32_t x = a, y = b;
         if (!(op & 512))
         {
            x = pcg_vall(p, CG_SHL_32_ALL, a, 16);
            y = pcg_vall(p, CG_SHL_32_ALL, b, 16);
         }
         x = pcg_vall(p, down, x, 16);
         pcg_set_vr(p, rd, pcg_v2(p, CG_MUL_32, x, pcg_vall(p, down, y, 16)));
         return 1;
      }
      default: return pcg_opcode_4_seldom(p);
   }
}

/* ---- all of them ---- */

static uint32_t pcg_turned(struct pcg *p, uint32_t v)
{
   static const uint8_t from[] = { 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 };
   return pcg_vbytes(p, v, CG_NO, from);
}

/* first + step * i in byte i, + or - the lowest 4 bits of the address */
static uint32_t pcg_valign(struct pcg *p, uint32_t addr, uint32_t first, int op)
{
   uint32_t words[4], i;

   memset(words, 0, sizeof(words));
   for (i = 0; i < 16; i++)
      words[i / 4] |= (first - i) << i % 4 * 8;
   addr = pcg_trunc(p, CG_I8, pcg_by(p, CG_AND, addr, 15));
   return cg_add_aux(p->f, CG_V2, op, CG_V128, cg_vconst(p->f, CG_V128, words), pcg_vspread(p, addr), 0);
}

static int pcg_vload(struct pcg *p, uint32_t xo)
{
   const uint32_t addr = pcg_indexed(p), rd = PCG_RD(p->op);
   uint32_t v, from = addr;

   switch (xo)
   {
      case 6:  pcg_set_vr(p, rd, pcg_valign(p, addr, 15, CG_ADD_8)); return 1;
      case 38: pcg_set_vr(p, rd, pcg_valign(p, addr, 31, CG_SUB_8)); return 1;
      case 519: /* lvlx */
      case 775:
      case 551: /* lvrx */
      case 807:
         v = pcg_valign(p, addr, xo & 32 ? 255 : 127, CG_ADD_8);
         /* (nothing is asked for when it is at the start of 16 bytes: from
          * where something is) */
         if (xo & 32)
         {
            const uint32_t none = pcg_compare_to(p, CG_EQ, pcg_trunc(p, CG_I8, pcg_by(p, CG_AND, addr, 15)), 0);
            from = pcg_select(p, none, p->in->relocatable ? p->seg0 : pcg_here(p, 0), addr);
         }
         from = pcg_load(p, CG_V128, pcg_guest(p, pcg_by(p, CG_AND, from, ~(uint64_t)15)), PCG_GUEST | CG_MEM_VOLATILE);
         pcg_set_vr(p, rd, pcg_v2(p, CG_BYTES, from, v));
         return 1;
      default: /* lvx, lvxl, lvebx, lvehx, lvewx */
         v = pcg_load(p, CG_V128, pcg_guest(p, pcg_by(p, CG_AND, addr, ~(uint64_t)15)), PCG_GUEST | CG_MEM_VOLATILE);
         pcg_set_vr(p, rd, pcg_turned(p, v));
         return 1;
   }
}

/* A load or store, by what it is of: size 1 to 8; what else it does */
#define PCG_LS_STORE  0x10
#define PCG_LS_SIGN   0x20
#define PCG_LS_FLOAT  0x40
#define PCG_LS_UPDATE 0x80
#define PCG_LS_AS_IS  0x100   /* the bytes are not turned around */

static int pcg_access(struct pcg *p, uint32_t addr, unsigned int how)
{
   static const uint8_t types[] = { 0, CG_I8, CG_I16, 0, CG_I32, 0, 0, 0, CG_I64 };
   const uint32_t op = p->op, rd = PCG_RD(op), ra = PCG_RA(op);
   const int type = types[how & 15], turned = !(how & PCG_LS_AS_IS);
   uint32_t v;

   if (how & PCG_LS_STORE)
   {
      uint64_t known;
      if (!(how & PCG_LS_FLOAT))
         v = pcg_gpr_low(p, rd, type);
      else if (type == CG_I64)
         v = pcg_fpr_bits(p, rd);
      else
         v = pcg_v1(p, CG_BITS_F32_I32, CG_I32, pcg_v1(p, CG_F64_F32, CG_F32, pcg_fpr(p, rd)));
      pcg_write(p, addr, v, turned);
      /* (what Insomniac's engine waits for) */
      if (op >> 26 == 36 && pcg_known(p, v, &known) && known == 0xAAAAAAAAu)
         pcg_call(p, CG_VOID, "__resupdate", addr, pcg_num(p, CG_I32, 128), CG_NO);
   }
   else
   {
      v = pcg_read(p, addr, type, turned);
      if (!(how & PCG_LS_FLOAT))
         pcg_set_gpr(p, rd, how & PCG_LS_SIGN ? pcg_sext(p, CG_I64, v) : v);
      else
         pcg_set_fpr(p, rd, type == CG_I64 ? v : pcg_v1(p, CG_BITS_I32_F32, CG_F32, v));
   }
   if (how & PCG_LS_UPDATE)
      pcg_set_gpr(p, ra, addr);
   return 1;
}

/* One of the parts of a vector, size bytes: the one that is for the address */
static void pcg_vstore_part(struct pcg *p, uint32_t size)
{
   const uint32_t addr = pcg_by(p, CG_AND, pcg_indexed(p), ~(uint64_t)(size - 1));
   /* (from there on, as it is in memory) */
   uint32_t v = pcg_v2(p, CG_BYTES, pcg_vr(p, PCG_RD(p->op)), pcg_valign(p, addr, 15, CG_SUB_8));

   v = cg_add_aux(p->f, CG_VPART, size == 1 ? CG_PART_8 : size == 2 ? CG_PART_16 : CG_PART_32,
         size == 1 ? CG_I8 : size == 2 ? CG_I16 : CG_I32, v, 0, 0);
   pcg_write(p, addr, v, 0);
}

/* stvlx, stvrx: what of 16 bytes is from the address on, or before it. No
 * other byte is written: they can be another thread's. Of 8, 4 and 2 bytes
 * there are two, one from each end, which can have some in common */
static void pcg_vstore_side(struct pcg *p, int before)
{
   static const uint8_t sizes[] = { 8, 4, 2, 1 };
   static const uint8_t parts[] = { CG_PART_64, CG_PART_32, CG_PART_16, CG_PART_8 };
   static const uint8_t types[] = { CG_I64, CG_I32, CG_I16, CG_I8 };
   const uint32_t addr  = pcg_indexed(p), v = pcg_vr(p, PCG_RD(p->op));
   const uint32_t place = pcg_guest(p, pcg_by(p, CG_AND, addr, ~(uint64_t)15)), here = pcg_guest(p, addr);
   /* As it is in memory: from the address on, and from the 16 bytes' start */
   const uint32_t whole = pcg_turned(p, v);
   const uint32_t moved = pcg_v2(p, CG_BYTES, v, pcg_valign(p, addr, before ? 255 : 127, CG_ADD_8));
   uint32_t count = pcg_by(p, CG_AND, addr, 15), way, i;

   if (!before)
      count = pcg_two(p, CG_SUB, pcg_num(p, CG_I64, 16), count);
   for (i = 0; i < 4; i++)
   {
      const uint32_t size = sizes[i], first = before ? moved : whole, last = before ? whole : moved;
      uint32_t is;

      /* (16 is as many as 8 twice) */
      if (i)
         is = pcg_compare_to(p, CG_EQ, pcg_by(p, CG_LSHR, count, 3 - i), 1);
      else
         is = pcg_compare_to(p, CG_UGE, count, 8);
      way = pcg_part(p, pcg_not(p, is), 0);
      pcg_store(p, before ? place : here, cg_add_aux(p->f, CG_VPART, parts[i], types[i], first, 0, 0), PCG_GUEST | CG_MEM_VOLATILE);
      if (i < 3)
         pcg_store(p, pcg_by(p, CG_ADD, before ? here : place, before ? 0 - (uint64_t)size : 16 - size),
               cg_add_aux(p->f, CG_VPART, parts[i] + (int)(16 / size) - 1, types[i], last, 0, 0), PCG_GUEST | CG_MEM_VOLATILE);
      cg_add(p->f, CG_BR, CG_VOID, way, 0, 0);
      cg_block_finish(p->f, p->block);
      pcg_back(p, way);
   }
}

/* lswi, stswi: registers one after the other, as a string of bytes */
static void pcg_string(struct pcg *p, int store)
{
   uint32_t addr = PCG_RA(p->op) ? pcg_gpr(p, PCG_RA(p->op)) : pcg_num(p, CG_I64, 0);
   uint32_t left = PCG_RB(p->op) ? PCG_RB(p->op) : 32, reg = PCG_RD(p->op), v, i;

   for (; left; reg = (reg + 1) & 31)
   {
      if (left > 3)
      {
         if (store)
            pcg_write(p, addr, pcg_gpr_low(p, reg, CG_I32), 1);
         else
            pcg_set_gpr(p, reg, pcg_read(p, addr, CG_I32, 1));
         left -= 4;
         addr  = pcg_by(p, CG_ADD, addr, 4);
         continue;
      }
      v = store ? pcg_gpr_low(p, reg, CG_I32) : pcg_num(p, CG_I32, 0);
      for (i = 24; left; left--, i -= 8)
      {
         if (store)
            pcg_write(p, addr, pcg_trunc(p, CG_I8, pcg_by(p, CG_LSHR, v, i)), 1);
         else
            v = pcg_two(p, CG_OR, v, pcg_by(p, CG_SHL, pcg_zext(p, CG_I32, pcg_read(p, addr, CG_I8, 1)), i));
         addr = pcg_by(p, CG_ADD, addr, 1);
      }
      if (!store)
         pcg_set_gpr(p, reg, v);
   }
}

static int pcg_opcode_31(struct pcg *p)
{
   const uint32_t op = p->op, xo = op >> 1 & 0x3FF, rd = PCG_RD(op), ra = PCG_RA(op), rb = PCG_RB(op);
   unsigned int how = 0;
   uint32_t v, a, large, by;

   switch (xo)
   {
      case 0:
      case 32:
         v = PCG_L10(op) ? CG_I64 : CG_I32;
         a = pcg_gpr_low(p, ra, (int)v);
         pcg_set_compare(p, PCG_CRFD(op), !xo, a, pcg_gpr_low(p, rb, (int)v));
         return 1;
      case 4:
         if (op == 0x7FE00008u)
         {
            pcg_flush(p);
            pcg_call(p, CG_VOID, "__trap", p->thread, pcg_here(p, 0), CG_NO);
            pcg_return(p);
         }
         else
            pcg_trap(p, CG_I32, pcg_gpr_low(p, rb, CG_I32));
         return 1;
      case 68: pcg_trap(p, CG_I64, pcg_gpr(p, rb)); return 1;

      case 6: case 7: case 38: case 39: case 71: case 103: case 359: case 519: case 551: case 775: case 807:
         return pcg_vload(p, xo);
      case 231: /* stvx, stvxl */
      case 487:
         v = pcg_turned(p, pcg_vr(p, rd));
         pcg_store(p, pcg_guest(p, pcg_by(p, CG_AND, pcg_indexed(p), ~(uint64_t)15)), v, PCG_GUEST | CG_MEM_VOLATILE);
         return 1;

      case 135: pcg_vstore_part(p, 1); return 1;
      case 167: pcg_vstore_part(p, 2); return 1;
      case 199: pcg_vstore_part(p, 4); return 1;
      case 647: /* stvlx, stvlxl */
      case 903: pcg_vstore_side(p, 0); return 1;
      case 679: /* stvrx, stvrxl */
      case 935: pcg_vstore_side(p, 1); return 1;
      case 597: pcg_string(p, 0); return 1;
      case 725: pcg_string(p, 1); return 1;
      case 533: /* lswx, stswx */
      case 661:
         pcg_call(p, CG_VOID, xo == 533 ? "__lswx_not_supported" : "__stswx_not_supported", pcg_num(p, CG_I32, rd),
               pcg_zext(p, CG_I32, pcg_get(p, PCG_CNT)), pcg_indexed(p));
         return 1;

      case 19:  pcg_move_from_cr(p); return 1;
      case 144: pcg_move_to_cr(p); return 1;
      case 339: return pcg_from_special(p);
      case 467: return pcg_to_special(p);
      case 371:
         v = PCG_BITS(op, 16, 5) << 5 | PCG_BITS(op, 11, 5);
         if (v == 0x10C || v == 0x10D)
            v = pcg_time(p, v);
         else
         {
            char name[24];
            v = pcg_call(p, CG_I64, pcg_numbered(name, "__mftb_", v), CG_NO, CG_NO, CG_NO);
         }
         pcg_set_gpr(p, rd, v);
         return 1;

      case 20: case 84: case 150: case 214:
         return pcg_reserve(p, xo);

      case 24: /* slw */
         v = pcg_two(p, CG_SHL, pcg_gpr(p, rd), pcg_by(p, CG_AND, pcg_gpr(p, rb), 63));
         pcg_result(p, ra, pcg_by(p, CG_AND, v, 0xFFFFFFFFu));
         return 1;
      case 536: /* srw */
         v = pcg_by(p, CG_AND, pcg_gpr(p, rd), 0xFFFFFFFFu);
         pcg_result(p, ra, pcg_two(p, CG_LSHR, v, pcg_by(p, CG_AND, pcg_gpr(p, rb), 63)));
         return 1;
      case 792: /* sraw */
         by = pcg_by(p, CG_AND, pcg_gpr(p, rb), 63);
         a  = pcg_sext(p, CG_I64, pcg_gpr_low(p, rd, CG_I32));
         v  = pcg_two(p, CG_ASHR, a, by);
         pcg_set_gpr(p, ra, v);
         pcg_shift_carry(p, a, a, pcg_two(p, CG_SHL, v, by), CG_NO);
         pcg_record(p, v);
         return 1;
      case 824: /* srawi */
         a = pcg_gpr_low(p, rd, CG_I32);
         v = pcg_by(p, CG_ASHR, a, rb);
         by = pcg_sext(p, CG_I64, v);
         pcg_set_gpr(p, ra, by);
         pcg_shift_carry(p, a, a, pcg_by(p, CG_SHL, v, rb), CG_NO);
         pcg_record(p, by);
         return 1;
      case 826: /* sradi */
      case 827:
         a = pcg_gpr(p, rd);
         v = pcg_by(p, CG_ASHR, a, PCG_SH64(op));
         pcg_set_gpr(p, ra, v);
         pcg_shift_carry(p, a, a, pcg_by(p, CG_SHL, v, PCG_SH64(op)), CG_NO);
         pcg_record(p, v);
         return 1;
      case 27:  /* sld */
      case 539: /* srd */
         pcg_result(p, ra, pcg_shift_long(p, xo == 27 ? CG_SHL : CG_LSHR, &large, &by));
         return 1;
      case 794: /* srad */
         a = pcg_gpr(p, rd);
         v = pcg_shift_long(p, CG_ASHR, &large, &by);
         pcg_set_gpr(p, ra, v);
         pcg_shift_carry(p, a, a, pcg_two(p, CG_SHL, v, by), large);
         pcg_record(p, v);
         return 1;
      case 26: /* cntlzw, cntlzd */
      case 58:
         v = xo == 26 ? CG_I32 : CG_I64;
         a = pcg_gpr_low(p, rd, (int)v);
         pcg_result(p, ra, cg_add(p->f, CG_CTLZ, (int)v, a, 0, 0));
         return 1;
      case 922: pcg_result(p, ra, pcg_sext(p, CG_I64, pcg_gpr_low(p, rd, CG_I16))); return 1;
      case 954: pcg_result(p, ra, pcg_sext(p, CG_I64, pcg_gpr_low(p, rd, CG_I8))); return 1;
      case 986: pcg_result(p, ra, pcg_sext(p, CG_I64, pcg_gpr_low(p, rd, CG_I32))); return 1;

      case 28: case 60: case 124: case 284: case 316: case 412: case 444: case 476:
         pcg_logic(p, xo);
         return 1;

      case 598: /* sync */
      case 854: /* eieio */
         cg_add(p->f, CG_FENCE, CG_VOID, 0, 0, 0);
         return 1;
      /* What only a cache would know of */
      case 54: case 86: case 246: case 278: case 342: case 374: case 470: case 822: case 982:
         return 1;
      case 1014: pcg_clear_line(p); return 1;

      case 21:  how = 8; break;
      case 23:  how = 4; break;
      case 53:  how = 8 | PCG_LS_UPDATE; break;
      case 55:  how = 4 | PCG_LS_UPDATE; break;
      case 87:  how = 1; break;
      case 119: how = 1 | PCG_LS_UPDATE; break;
      case 149: how = 8 | PCG_LS_STORE; break;
      case 151: how = 4 | PCG_LS_STORE; break;
      case 181: how = 8 | PCG_LS_STORE | PCG_LS_UPDATE; break;
      case 183: how = 4 | PCG_LS_STORE | PCG_LS_UPDATE; break;
      case 215: how = 1 | PCG_LS_STORE; break;
      case 247: how = 1 | PCG_LS_STORE | PCG_LS_UPDATE; break;
      case 279: how = 2; break;
      case 311: how = 2 | PCG_LS_UPDATE; break;
      case 341: how = 4 | PCG_LS_SIGN; break;
      case 343: how = 2 | PCG_LS_SIGN; break;
      case 373: how = 4 | PCG_LS_SIGN | PCG_LS_UPDATE; break;
      case 375: how = 2 | PCG_LS_SIGN | PCG_LS_UPDATE; break;
      case 407: how = 2 | PCG_LS_STORE; break;
      case 439: how = 2 | PCG_LS_STORE | PCG_LS_UPDATE; break;
      case 532: how = 8 | PCG_LS_AS_IS; break;
      case 534: how = 4 | PCG_LS_AS_IS; break;
      case 790: how = 2 | PCG_LS_AS_IS; break;
      case 660: how = 8 | PCG_LS_STORE | PCG_LS_AS_IS; break;
      case 662: how = 4 | PCG_LS_STORE | PCG_LS_AS_IS; break;
      case 918: how = 2 | PCG_LS_STORE | PCG_LS_AS_IS; break;
      case 535: how = 4 | PCG_LS_FLOAT; break;
      case 567: how = 4 | PCG_LS_FLOAT | PCG_LS_UPDATE; break;
      case 599: how = 8 | PCG_LS_FLOAT; break;
      case 631: how = 8 | PCG_LS_FLOAT | PCG_LS_UPDATE; break;
      case 663: how = 4 | PCG_LS_FLOAT | PCG_LS_STORE; break;
      case 695: how = 4 | PCG_LS_FLOAT | PCG_LS_STORE | PCG_LS_UPDATE; break;
      case 727: how = 8 | PCG_LS_FLOAT | PCG_LS_STORE; break;
      case 759: how = 8 | PCG_LS_FLOAT | PCG_LS_STORE | PCG_LS_UPDATE; break;
      case 983: /* stfiwx */
         v = pcg_indexed(p);
         pcg_write(p, v, pcg_trunc(p, CG_I32, pcg_fpr_bits(p, rd)), 1);
         return 1;
      default:
         return pcg_arithmetic(p, xo & 0x1FF);
   }

   /* (as far as it was looked at which of them can be for a device) */
   if (xo == 23 || xo == 55 || xo == 151 || xo == 183 || xo == 535)
   {
      pcg_mmio_register(p, ra);
      pcg_mmio_register(p, rb);
   }
   return pcg_access(p, how & PCG_LS_UPDATE ? pcg_two(p, CG_ADD, pcg_gpr(p, ra), pcg_gpr(p, rb)) : pcg_indexed(p), how);
}

static int pcg_opcode_19(struct pcg *p)
{
   const uint32_t op = p->op, d = PCG_CR + PCG_RD(op);
   uint32_t a, b, v, from;

   switch (op >> 1 & 0x3FF)
   {
      case 16:
         pcg_branch_register(p, PCG_LR, PCG_RD(op));
         return 1;
      case 528:
         pcg_branch_register(p, PCG_CTR, PCG_RD(op) | 4);
         return 1;
      case 150: /* isync: what the processor does anyway */
         return 1;
      case 0: /* mcrf */
         from = PCG_CR + PCG_BITS(op, 11, 3) * 4;
         a    = pcg_get(p, from);
         b    = pcg_get(p, from + 1);
         v    = pcg_get(p, from + 2);
         pcg_set_field(p, PCG_CRFD(op), a, b, v, pcg_get(p, from + 3));
         return 1;
      default: break;
   }
   a = PCG_CR + PCG_RA(op);
   b = PCG_CR + PCG_RB(op);
   switch (op >> 1 & 0x3FF)
   {
      case 33:  v = pcg_not(p, pcg_two(p, CG_OR, pcg_get(p, a), pcg_get(p, b))); break;
      case 129: v = pcg_two(p, CG_AND, pcg_get(p, a), pcg_not(p, pcg_get(p, b))); break;
      case 193: v = pcg_two(p, CG_XOR, pcg_get(p, a), pcg_get(p, b)); break;
      case 225: v = pcg_not(p, pcg_two(p, CG_AND, pcg_get(p, a), pcg_get(p, b))); break;
      case 257: v = pcg_two(p, CG_AND, pcg_get(p, a), pcg_get(p, b)); break;
      case 289: v = pcg_not(p, pcg_two(p, CG_XOR, pcg_get(p, a), pcg_get(p, b))); break;
      case 417: v = pcg_two(p, CG_OR, pcg_get(p, a), pcg_not(p, pcg_get(p, b))); break;
      case 449: v = pcg_two(p, CG_OR, pcg_get(p, a), pcg_get(p, b)); break;
      default:  return 0;
   }
   pcg_set(p, d, v);
   return 1;
}

/* Those with an immediate offset. The table: by opcode, from 32 on */
static int pcg_displaced_access(struct pcg *p)
{
   static const uint8_t table[] =
   {
      4, 4 | PCG_LS_UPDATE, 1, 1 | PCG_LS_UPDATE,
      4 | PCG_LS_STORE, 4 | PCG_LS_STORE | PCG_LS_UPDATE, 1 | PCG_LS_STORE, 1 | PCG_LS_STORE | PCG_LS_UPDATE,
      2, 2 | PCG_LS_UPDATE, 2 | PCG_LS_SIGN, 2 | PCG_LS_SIGN | PCG_LS_UPDATE,
      2 | PCG_LS_STORE, 2 | PCG_LS_STORE | PCG_LS_UPDATE, 0, 0,
      4 | PCG_LS_FLOAT, 4 | PCG_LS_FLOAT | PCG_LS_UPDATE, 8 | PCG_LS_FLOAT, 8 | PCG_LS_FLOAT | PCG_LS_UPDATE,
      4 | PCG_LS_FLOAT | PCG_LS_STORE, 4 | PCG_LS_FLOAT | PCG_LS_STORE | PCG_LS_UPDATE,
      8 | PCG_LS_FLOAT | PCG_LS_STORE, 8 | PCG_LS_FLOAT | PCG_LS_STORE | PCG_LS_UPDATE
   };
   const uint32_t op = p->op, main_op = op >> 26, ra = PCG_RA(op), rd = PCG_RD(op);
   uint32_t i, addr;
   unsigned int how;

   if (main_op == 46 || main_op == 47)
   {
      /* lmw, stmw */
      pcg_mmio_register(p, ra);
      if (rd != 31)
         p->mmio = 0;
      for (i = rd; i < 32; i++)
      {
         addr = pcg_num(p, CG_I64, PCG_S16(op) + (i - rd) * 4);
         if (ra)
            addr = pcg_two(p, CG_ADD, pcg_gpr(p, ra), addr);
         if (main_op == 46)
            pcg_set_gpr(p, i, pcg_read(p, addr, CG_I32, 1));
         else
            pcg_write(p, addr, pcg_gpr_low(p, i, CG_I32), 1);
      }
      return 1;
   }

   how = table[main_op - 32];
   if ((how & 15) == 4)
   {
      const int write = (how & PCG_LS_STORE) != 0;
      const int moved = p->rel && p->rel->rel_type >= 4 && p->rel->rel_type <= 6;
      pcg_mmio_register(p, ra);
      if (!moved || !(write && (how & PCG_LS_FLOAT)))
         pcg_mmio_offset(p, write);
      if (main_op == 32 || main_op == 36)
         pcg_mmio_after(p, write);
   }
   return pcg_access(p, pcg_displaced(p, 0, (how & PCG_LS_UPDATE) != 0), how);
}

static int pcg_instruction(struct pcg *p)
{
   const uint32_t op = p->op, rd = PCG_RD(op), ra = PCG_RA(op);
   uint32_t v, a, imm;

   switch (op >> 26)
   {
      case 0: /* not one */
         return 0;
      case 2: pcg_trap(p, CG_I64, pcg_num(p, CG_I64, PCG_S16(op))); return 1;
      case 3: pcg_trap(p, CG_I32, pcg_num(p, CG_I32, PCG_S16(op))); return 1;
      case 4: return pcg_opcode_4(p);
      case 7: pcg_set_gpr(p, rd, pcg_by(p, CG_MUL, pcg_gpr(p, ra), PCG_S16(op))); return 1;
      case 8: /* subfic */
         a   = pcg_gpr(p, ra);
         imm = pcg_num(p, CG_I64, PCG_S16(op));
         v   = pcg_two(p, CG_SUB, imm, a);
         pcg_set_gpr(p, rd, v);
         pcg_set(p, PCG_CA, pcg_compare(p, CG_ULE, v, imm));
         return 1;
      case 10:
      case 11:
      {
         const int type = PCG_L10(op) ? CG_I64 : CG_I32, with_sign = op >> 26 == 11;
         a = pcg_gpr_low(p, ra, type);
         pcg_set_compare(p, PCG_CRFD(op), with_sign, a, pcg_num(p, type, with_sign ? PCG_S16(op) : PCG_U16(op)));
         return 1;
      }
      case 12: /* addic */
      case 13:
         imm = pcg_immediate(p, PCG_S16(op), 0);
         v   = pcg_two(p, CG_ADD, pcg_gpr(p, ra), imm);
         pcg_set_gpr(p, rd, v);
         pcg_set(p, PCG_CA, pcg_compare(p, CG_ULT, v, imm));
         if (op >> 26 == 13)
            pcg_set_compare(p, 0, 1, v, pcg_num(p, CG_I64, 0));
         return 1;
      case 14:
      case 15:
         imm = pcg_immediate(p, PCG_S16(op), 0);
         if (op >> 26 == 15)
            imm = pcg_by(p, CG_SHL, imm, 16);
         pcg_set_gpr(p, rd, ra ? pcg_two(p, CG_ADD, pcg_gpr(p, ra), imm) : imm);
         return 1;
      case 16: return pcg_branch(p);
      case 17: return pcg_syscall(p);
      case 18:
         if ((op & 2) && p->in->relocatable)
            return pcg_not_done(p);
         if (op & 1)
            pcg_set(p, PCG_LR, pcg_here(p, 4));
         pcg_flush(p);
         pcg_jump(p, (op & 2 ? 0 : p->addr) + (uint64_t)pcg_signed(op & 0x03FFFFFCu, 26));
         return 1;
      case 19: return pcg_opcode_19(p);
      case 20: pcg_rotate_word(p, 1); return 1;
      case 21: pcg_rotate_word(p, 0); return 1;
      case 23: pcg_rotate_word_by(p); return 1;
      case 24:
      case 25:
         if (p->rel && p->rel->rel_type >= 4 && p->rel->rel_type <= 6)
         {
            imm    = pcg_zext(p, CG_I64, pcg_read(p, pcg_here(p, 2), CG_I16, 1));
            p->rel = NULL;
         }
         else
            imm = pcg_num(p, CG_I64, PCG_U16(op));
         if (op >> 26 == 25)
            imm = pcg_by(p, CG_SHL, imm, 16);
         pcg_set_gpr(p, ra, pcg_two(p, CG_OR, pcg_gpr(p, rd), imm));
         return 1;
      case 26: pcg_set_gpr(p, ra, pcg_by(p, CG_XOR, pcg_gpr(p, rd), PCG_U16(op))); return 1;
      case 27: pcg_set_gpr(p, ra, pcg_by(p, CG_XOR, pcg_gpr(p, rd), (uint64_t)PCG_U16(op) << 16)); return 1;
      case 28:
      case 29:
         v = pcg_by(p, CG_AND, pcg_gpr(p, rd), op >> 26 == 28 ? PCG_U16(op) : (uint64_t)PCG_U16(op) << 16);
         pcg_set_gpr(p, ra, v);
         pcg_set_compare(p, 0, 1, v, pcg_num(p, CG_I64, 0));
         return 1;
      case 30: return pcg_rotate_long(p);
      case 31: return pcg_opcode_31(p);
      case 58: /* ld, ldu, lwa */
      case 62: /* std, stdu */
         v = op & 3;
         if (v > (op >> 26 == 58 ? 2u : 1u))
            return 0;
         a = pcg_displaced(p, 1, v == 1);
         return pcg_access(p, a, (v == 2 ? 4 | PCG_LS_SIGN : 8) | (op >> 26 == 62 ? PCG_LS_STORE : 0) | (v == 1 ? PCG_LS_UPDATE : 0));
      case 59: return pcg_float(p, 1);
      case 63: return pcg_opcode_63(p);
      default: break;
   }
   return op >> 26 >= 32 && op >> 26 <= 55 ? pcg_displaced_access(p) : 0;
}

/* What is asked before anything is done, whether the thread is to stop */
static void pcg_begin(struct pcg *p, int asks)
{
   const uint32_t entry = cg_block_new(p->f);
   uint32_t i, args[7], way;

   p->block = entry;
   cg_block_begin(p->f, entry);
   for (i = 0; i < 7; i++)
      args[i] = cg_add(p->f, CG_ARG, CG_I64, i, 0, 0);
   p->exec   = args[0];
   p->thread = args[1];
   p->seg0   = args[2];
   p->base   = args[3];
   for (i = 0; i < 3; i++)
      p->regs[PCG_GPR + i] = args[4 + i];

   if (asks)
   {
      const uint32_t place = pcg_by(p, CG_ADD, p->thread, p->in->ctx_state);
      const uint32_t state = pcg_load(p, CG_I32, place, PCG_THREAD | CG_MEM_VOLATILE);
      way = pcg_part(p, pcg_compare_to(p, CG_EQ, state, 0), CG_RARE_C);
      cg_add(p->f, CG_ATOMIC_OR, CG_I32, place, pcg_num(p, CG_I32, p->in->state_wait), 0);
      pcg_check(p);
   }
   else
   {
      way = cg_block_new(p->f);
      cg_add(p->f, CG_BR, CG_VOID, way, 0, 0);
      cg_block_finish(p->f, p->block);
   }
   pcg_back(p, way);
}

int ppu_cg_translate(struct cg_function *f, struct cg_object *object, const struct ppu_cg_input *in)
{
   struct pcg state, *p = &state;
   /* (what is short and goes on with the next one leaves asking to that) */
   int asks = in->code_size >= 16;

   if (!in->code_size || (in->code_size & 3))
      return 0;
   memset(p, 0, sizeof(*p));
   memset(p->regs, 0xFF, sizeof(p->regs));
   memset(p->pend, 0xFF, sizeof(p->pend));
   memset(p->place, 0xFF, sizeof(p->place));
   p->f       = f;
   p->object  = object;
   p->in      = in;
   p->jump_to = CG_NO;
   p->addr    = in->addr;
   cg_reset(f, CG_CALL_GHC);

   for (p->at = 0; p->at < in->code_size; p->at += 4)
   {
      const uint32_t op = pcg_word(p, p->at), xo = op >> 1 & 0x3FF;

      switch (op >> 26)
      {
         case 0: case 2: case 3: case 16: case 17: case 18: asks = 1; break;
         case 19:
            asks         |= xo == 16 || xo == 528;
            p->calls_lr  |= xo == 16;
            p->calls_ctr |= xo == 528;
            break;
         case 31: asks |= xo == 4 || xo == 68; break;
         default: break;
      }
   }
   pcg_begin(p, asks);

   if (pcg_word(p, in->code_size - 4) == 0x4E800020u)
      pcg_jump_look(p, pcg_get(p, PCG_LR));

   for (p->at = 0; p->at < in->code_size && !p->ended; p->at += 4)
   {
      p->addr = (uint64_t)in->addr + p->at;
      p->op   = pcg_word(p, p->at);
      p->mmio = 1;
      while (p->rel_next < in->relocs_count && in->relocs[p->rel_next].rel_at < p->at)
         p->rel_next++;
      p->rel = p->rel_next < in->relocs_count && in->relocs[p->rel_next].rel_at == p->at ? &in->relocs[p->rel_next] : NULL;
      if (!pcg_instruction(p))
         pcg_unknown(p);
      if (p->left || p->rel)
         return 0;
   }
   if (!p->ended)
   {
      /* On with the next one */
      p->addr = (uint64_t)in->addr + in->code_size;
      pcg_flush(p);
      pcg_jump(p, p->addr);
   }
   return !f->failed && !object->obj_failed;
}

int ppu_cg_resolver(struct cg_function *f, struct cg_object *object, const struct ppu_cg_input *in,
      const uint32_t *addrs, uint32_t count)
{
   uint32_t entry, loop, done, exec, seg0, table, functions, i, at, next, zero, addr, seg, v;

   cg_reset(f, CG_CALL_C);
   entry = cg_block_new(f);
   cg_block_begin(f, entry);
   exec = cg_add(f, CG_ARG, CG_I64, 0, 0, 0);
   seg0 = cg_add(f, CG_ARG, CG_I64, 1, 0, 0);
   if (!count)
   {
      cg_add(f, CG_RET, CG_VOID, CG_NO, 0, 0);
      cg_block_finish(f, entry);
      return !f->failed;
   }
   if (count > 0x200000)
      return 0;
   loop      = cg_block_new(f);
   done      = cg_block_new(f);
   table     = cg_data(f, addrs, count * sizeof(*addrs));
   functions = cg_data_symbols(f, count);
   for (i = 0; i < count; i++)
      cg_data_symbol(f, functions, i, pcg_function_symbol(object, addrs[i]));
   zero = cg_const(f, CG_I64, 0);
   seg  = cg_add(f, CG_TRUNC, CG_I16, cg_add(f, CG_LSHR, CG_I64, seg0, cg_const(f, CG_I64, 13), 0), 0, 0);
   cg_add(f, CG_BR, CG_VOID, loop, 0, 0);
   cg_block_finish(f, entry);

   cg_block_begin(f, loop);
   at   = cg_phi(f, CG_I64, 2);
   addr = cg_add(f, CG_ADD, CG_I64, table, cg_add(f, CG_SHL, CG_I64, at, cg_const(f, CG_I64, 2), 0), 0);
   addr = cg_add(f, CG_ZEXT, CG_I64, cg_add(f, CG_LOAD, CG_I32, addr, 0, 0), 0, 0);
   if (in->relocatable)
      addr = cg_add(f, CG_ADD, CG_I64, addr, seg0, 0);
   v = cg_add(f, CG_ADD, CG_I64, functions, cg_add(f, CG_SHL, CG_I64, at, cg_const(f, CG_I64, 3), 0), 0);
   v = cg_add(f, CG_LOAD, CG_I64, v, 0, 0);
   cg_add(f, CG_STORE, CG_I64, cg_add(f, CG_ADD, CG_I64, exec, cg_add(f, CG_SHL, CG_I64, addr, cg_const(f, CG_I64, 1), 0), 0), v, 0);
   v = cg_add(f, CG_ADD, CG_I64, exec, cg_const(f, CG_I64, in->exec_seg_offset), 0);
   v = cg_add(f, CG_ADD, CG_I64, v, cg_add(f, CG_LSHR, CG_I64, addr, cg_const(f, CG_I64, 1), 0), 0);
   cg_add(f, CG_STORE, CG_I16, v, seg, 0);
   next = cg_add(f, CG_ADD, CG_I64, at, cg_const(f, CG_I64, 1), 0);
   v    = cg_add_aux(f, CG_ICMP, CG_ULT, CG_I1, next, cg_const(f, CG_I64, count), 0);
   cg_add(f, CG_CONDBR, CG_VOID, v, loop, done);
   cg_block_finish(f, loop);
   cg_phi_set(f, at, 0, entry, zero);
   cg_phi_set(f, at, 1, loop, next);

   cg_block_begin(f, done);
   cg_add(f, CG_RET, CG_VOID, CG_NO, 0, 0);
   cg_block_finish(f, done);
   return !f->failed && !object->obj_failed;
}
