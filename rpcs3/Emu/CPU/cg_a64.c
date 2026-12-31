/* The code generator for ARM64: see cg_ir.h. C89.
 *
 * In order, as cg_x64.c does it: values that are the same register under
 * another name are made one (cga_names); from the end of the function on,
 * what is needed is marked, an operand that goes into its user's instruction
 * not being (cga_need); how long each value lives (cga_live); a register or a
 * place on the stack for each, for all of its life (cga_allocate); registers
 * nobody is in for what is read from the stack, or made from numbers, more
 * than once in a block (cga_copies); and the instructions, in the order they
 * came in (cga_emit).
 *
 * X16 and X17 are never given to a value: they are there to put one in that
 * is on the stack, and to turn around in. X18 is the system's, X29 the
 * caller's. Of the vector registers V29, V30 and V31 are what X16 and X17
 * are. */

#include <stdlib.h>
#include <string.h>

#include "cg_ir.h"
#include "a64_emit.h"

#define CGA_NONE  (-1)
#define CGA_V     32         /* a location from here up is a vector register, */
#define CGA_SLOTS 64         /* and from here up on the stack, 8 bytes each */
#define CGA_T0    16
#define CGA_T1    17
#define CGA_LINK  30
#define CGA_V0    29
#define CGA_V1    30         /* (these two are one after the other: a table's) */
#define CGA_V2    31
#define CGA_BIT(r)    ((uint32_t)1 << (r))
#define CGA_FREE      0x1FF8FFFFu   /* X0 to X15, X19 to X28 */
#define CGA_KEPT      0x1FF80000u   /* X19 to X28: a C function's caller has them */
#define CGA_FREE_V    0x1FFFFFFFu
#define CGA_KEPT_V    0x0000FF00u   /* V8 to V15, the lower 64 bits of them */
#define CGA_FRAME     0x7F00        /* as much as one load reaches */
#ifndef CGA_NEAR
#define CGA_NEAR      0xFFFFC       /* (less for the tests) */
#endif

/* Flags of a value */
#define CGA_NEED   1u        /* in a register of its own */
#define CGA_FUSED  2u        /* what its one user does as well: a comparison, or cga_with */
#define CGA_SIGNED 4u        /* a load of less than 64 bits that has its sign above them */

/* What an instruction does with its second value, which is CGA_FUSED, before
 * what it does itself */
enum cga_with
{
   CGA_ALONE,
   CGA_MOVED,        /* a shift or a turn by a number */
   CGA_NOT,          /* each bit turned around */
   CGA_WIDER,        /* made longer */
   CGA_TIMES,        /* multiplied */
   CGA_FIELD,        /* an AND of what is shifted: some bits, from somewhere */
   CGA_BY_SOME       /* a shift by the lower bits of a number, which it is anyway */
};

struct cga_value
{
   uint32_t val_name;        /* the value it is the same as, or itself */
   uint32_t val_uses;
   uint32_t val_wanted;      /* how many instructions read its register */
   uint32_t val_start;       /* 2 * instruction for what it uses, + 1 for what it gives */
   uint32_t val_end;
   uint32_t val_block;
   int32_t  val_at;          /* register, place on the stack or CGA_NONE */
   int32_t  val_hint;
   uint32_t val_flags;
   uint32_t val_phi;         /* a phi it is on its way to, CG_NO: none */
   uint32_t val_copy;        /* the first of its copies whose time is not over, CG_NO: none */
   int      val_with;        /* enum cga_with */
   uint32_t val_read;        /* where it was read last, when that can be the start of one */
};

/* What is on the stack or a number, in a register for some of a block */
struct cga_copy
{
   uint32_t cop_value;
   uint32_t cop_start;       /* 2 * instruction, as those of values */
   uint32_t cop_end;
   uint32_t cop_next;        /* the value's next one */
   int32_t  cop_at;          /* CGA_NONE: there was no register */
   int      cop_there;       /* it was put into it */
};

struct cga_clobber
{
   uint32_t clob_ins;
   uint32_t clob_mask;
   uint32_t clob_vectors;    /* those of which nothing is left, */
   uint32_t clob_wide;       /* and those of which more than 64 bits are not */
};

struct cga_fixup
{
   uint32_t fix_at;
   uint32_t fix_block;       /* to it, */
   uint32_t fix_from;        /* or what moves on the way from this one: CG_NO when nothing does */
   int      fix_long;        /* 26 bits, and not 19 */
};

/* Where an instruction has the distance to a number after the code */
struct cga_number_at
{
   uint32_t num_at;
   uint32_t num_list;        /* its words, */
   uint32_t num_words;       /* and how many */
   uint32_t num_symbols;     /* they are the addresses of symbols */
   int      num_far;         /* the distance is in two instructions after that one */
   uint32_t num_place;
};

struct cga_move
{
   int32_t  move_to;
   int32_t  move_from;       /* CGA_NONE: the number below */
   uint32_t move_const;
   int      move_type;
};

struct cga
{
   struct cg_function   *f;
   struct cga_value     *val;
   uint32_t             *order;    /* values by where they start */
   uint32_t             *preds;    /* pairs, two for each block */
   uint32_t             *stack;
   uint32_t             *seen;
   uint32_t             *starts;   /* of blocks, in the code */
   uint8_t              *loops;    /* blocks that are come back to */
   struct cga_clobber   *clobbers;
   struct cga_fixup     *fixups;
   struct cga_move      *moves;
   struct cga_number_at *numbers;
   struct cga_copy      *copies;
   uint32_t              copies_size;
   uint32_t              now;      /* 2 * the instruction that is made */
   int                   is_far;   /* it is too long for what reaches 1 MiB */
   uint32_t              numbers_size;
   uint32_t              clobbers_size;
   uint32_t              fixups_size;
   uint32_t              moves_size;
   uint32_t              order_size;
   struct a64_buf        buf;
   uint32_t              slots;
   uint32_t              frame;
   uint32_t              kept_at;      /* registers to give back as they were are from here on */
   uint32_t              vectors_at;
   uint32_t              saved, saved_v; /* those */
   uint32_t             *seen_values; /* for cga_copies */
   uint32_t             *sorted;
   uint32_t              busy[CGA_SLOTS];
   int                   calls;        /* something is called and comes back */
   int                   failed;
};

/* The register of an argument, CGA_NONE when it is not in one */
static int cga_arg(int convention, uint32_t n)
{
   if (convention == CG_CALL_GHC)
      return n < 10 ? 19 + (int)n : CGA_NONE;
   if (convention == CG_CALL_KEEPS && n)
      return CGA_NONE;
   return n < 8 ? (int)n : CGA_NONE;
}

/* (cga_names, which makes them, leaves none that has another) */
#define cga_name(x, v) ((x)->val[v].val_name)

/* The same while that is not done yet */
static uint32_t cga_root(const struct cga *x, uint32_t v)
{
   while (x->val[v].val_name != v)
      v = x->val[v].val_name;
   return v;
}

static int cga_is_const(const struct cga *x, uint32_t v)
{
   return x->f->ins[v].ins_op == CG_CONST || x->f->ins[v].ins_op == CG_VCONST;
}

/* Whether a type is a vector register's */
static int cga_is_v(int type)
{
   return type >= CG_F32;
}

static uint64_t cga_number(const struct cga *x, uint32_t v)
{
   return x->f->ins[v].ins_a | (uint64_t)x->f->ins[v].ins_b << 32;
}

static unsigned int cga_bits(int type)
{
   static const uint8_t bits[] = { 0, 1, 8, 16, 32, 64, 32, 64, 128 };
   return bits[type];
}

/* The size of a type as a load has it */
static unsigned int cga_size(int type)
{
   static const uint8_t sizes[] = { 0, 0, 0, 1, 2, 3, 2, 3, 4 };
   return sizes[type];
}

/* A constant as a signed number of its type */
static int64_t cga_signed(const struct cga *x, uint32_t v)
{
   const uint64_t n = cga_number(x, v), top = (uint64_t)1 << (cga_bits(x->f->ins[v].ins_type) - 1);
   return (int64_t)((n ^ top) - top);
}

static int cga_pure(int op)
{
   switch (op)
   {
      case CG_LOAD: case CG_STORE: case CG_ATOMIC_OR: case CG_FENCE: case CG_CALL:
      case CG_BR:   case CG_CONDBR: case CG_RET:
         return 0;
   }
   return 1;
}

/* Whether a register with v in it is 0 above v's bits */
static int cga_clean(const struct cga *x, uint32_t v)
{
   const uint32_t name = cga_root(x, v);
   const struct cg_ins *ins = &x->f->ins[name];

   if (ins->ins_type > x->f->ins[v].ins_type)
      return 0;
   switch (ins->ins_op)
   {
      case CG_ARG:
      case CG_CALL:
      case CG_PHI:
         return 0;
      case CG_LOAD:
         return !(x->val[name].val_flags & CGA_SIGNED) || x->f->ins[v].ins_type == CG_I64;
      case CG_VPART:
      case CG_CONST:
         return 1;
   }
   return ins->ins_type == CG_I1 || ins->ins_type == CG_I32 || ins->ins_type == CG_I64;
}

/* -- what an instruction uses ------------------------------------------- */

struct cga_address
{
   uint32_t adr_base;
   uint32_t adr_index;       /* CG_NO: none */
   int      adr_scaled;      /* times the size of what is there */
   int64_t  adr_disp;
};

/* Whether a distance fits into a load of 1 << size bytes */
static int cga_reaches(int64_t n, unsigned int size)
{
   return (n >= -256 && n <= 255) || (n >= 0 && n < (int64_t)4096 << size && !(n & (((int64_t)1 << size) - 1)));
}

/* v as an address: as much of how it was added up as fits into one */
static void cga_address(const struct cga *x, uint32_t v, unsigned int size, struct cga_address *adr)
{
   const struct cg_ins *ins = x->f->ins;
   uint32_t a, b;
   int i;

   v = cga_name(x, v);
   adr->adr_base   = v;
   adr->adr_index  = CG_NO;
   adr->adr_scaled = 0;
   adr->adr_disp   = 0;
   if (ins[v].ins_op != CG_ADD)
      return;
   a = cga_name(x, ins[v].ins_a);
   b = cga_name(x, ins[v].ins_b);
   if (cga_is_const(x, a))
   {
      const uint32_t other = a;
      a = b;
      b = other;
   }
   if (cga_is_const(x, a))
      return;
   if (cga_is_const(x, b))
   {
      if (!cga_reaches(cga_signed(x, b), size))
         return;
      adr->adr_base = a;
      adr->adr_disp = cga_signed(x, b);
      return;
   }
   if (!((x->val[a].val_flags | x->val[b].val_flags) & CGA_FUSED))
   {
      adr->adr_base  = a;
      adr->adr_index = b;
   }
   for (i = 0; i < 2; i++)
   {
      const uint32_t term = i ? a : b;
      if (ins[term].ins_op == CG_SHL && size && cga_is_const(x, cga_name(x, ins[term].ins_b))
            && !(x->val[i ? b : a].val_flags & CGA_FUSED)
            && cga_number(x, cga_name(x, ins[term].ins_b)) == size && !cga_is_const(x, cga_name(x, ins[term].ins_a)))
      {
         adr->adr_base   = i ? b : a;
         adr->adr_index  = cga_name(x, ins[term].ins_a);
         adr->adr_scaled = 1;
         return;
      }
   }
}

/* What a comparison that is made where it is asked for uses */
static uint32_t cga_condition_uses(const struct cga *x, uint32_t v, uint32_t *out)
{
   const struct cg_ins *ins = &x->f->ins[v];
   if (!(x->val[v].val_flags & CGA_FUSED))
   {
      out[0] = v;
      return 1;
   }
   if (ins->ins_op == CG_VTEST)
   {
      out[0] = ins->ins_a;
      return 1;
   }
   if (x->val[ins->ins_a].val_flags & CGA_FUSED)
   {
      out[0] = x->f->ins[ins->ins_a].ins_a;
      out[1] = x->f->ins[ins->ins_a].ins_b;
      return 2;
   }
   out[0] = ins->ins_a;
   out[1] = ins->ins_b;
   return 2;
}

/* The first value of an instruction with a cga_with, and its second */
static uint32_t cga_second(const struct cga *x, uint32_t v, uint32_t *first)
{
   const struct cg_ins *ins = &x->f->ins[v];
   const int turned = !(x->val[ins->ins_b].val_flags & CGA_FUSED);

   *first = turned ? ins->ins_b : ins->ins_a;
   return turned ? ins->ins_a : ins->ins_b;
}

/* The values instruction v wants in registers, to out (4 at most, but for a
 * call and a phi, which have a list). What it does not want is what it does
 * itself, and numbers */
static uint32_t cga_uses(const struct cga *x, uint32_t v, uint32_t *out)
{
   const struct cg_ins *ins = &x->f->ins[v];
   struct cga_address adr;
   uint32_t n = 0, i, k = 0;

   switch (x->val[v].val_with ? CG_CONST : ins->ins_op)
   {
      case CG_CONST:
         if (x->val[v].val_with)
         {
            const struct cg_ins *second = &x->f->ins[cga_second(x, v, &i)];
            if (x->val[v].val_with != CGA_FIELD)
               out[n++] = i;
            out[n++] = second->ins_a;
            if (x->val[v].val_with == CGA_TIMES)
               out[n++] = second->ins_b;
         }
         break;
      case CG_FMA: case CG_VBLEND:
         out[n++] = ins->ins_c;
         /* fall through */
      case CG_ADD: case CG_SUB: case CG_MUL: case CG_AND: case CG_OR: case CG_XOR:
      case CG_SHL: case CG_LSHR: case CG_ASHR: case CG_ROTL: case CG_UDIV: case CG_SDIV: case CG_ICMP:
      case CG_UMULH: case CG_FCMP: case CG_V2: case CG_VINSERT:
         out[n++] = ins->ins_a;
         out[n++] = ins->ins_b;
         break;
      case CG_VSHUF:
         out[n++] = ins->ins_a;
         if (ins->ins_b != CG_NO)
            out[n++] = ins->ins_b;
         break;
      case CG_V1: case CG_VSHIFT: case CG_VTEST: case CG_VPART:
      case CG_ZEXT: case CG_SEXT: case CG_TRUNC: case CG_BSWAP: case CG_CTLZ:
         out[n++] = ins->ins_a;
         break;
      case CG_SELECT:
         out[n++] = ins->ins_b;
         out[n++] = ins->ins_c;
         /* fall through */
      case CG_CONDBR:
         n += cga_condition_uses(x, ins->ins_a, out + n);
         break;
      case CG_ATOMIC_OR:
         out[n++] = ins->ins_a;
         out[n++] = ins->ins_b;
         break;
      case CG_STORE:
         out[n++] = ins->ins_b;
         /* fall through */
      case CG_LOAD:
         cga_address(x, ins->ins_a, cga_size(ins->ins_type), &adr);
         out[n++] = adr.adr_base;
         if (adr.adr_index != CG_NO)
            out[n++] = adr.adr_index;
         break;
      case CG_CALL:
         if (ins->ins_a == CG_NO)
            out[n++] = ins->ins_b;
         break;
      case CG_RET:
         if (ins->ins_a != CG_NO)
            out[n++] = ins->ins_a;
         break;
   }

   for (i = 0; i < n; i++)
   {
      const uint32_t name = cga_name(x, out[i]);
      if (!cga_is_const(x, name))
         out[k++] = name;
   }
   return k;
}

/* -- the passes ---------------------------------------------------------- */

static int cga_check(const struct cga *x, uint32_t v)
{
   return v < x->f->ins_size && x->f->ins[v].ins_type != CG_VOID;
}

static int cga_type_of(const struct cga *x, uint32_t v)
{
   return cga_check(x, v) ? x->f->ins[v].ins_type : CG_VOID;
}

/* Whether it is something this can do, with what it uses counted */
static int cga_can(struct cga *x, uint32_t v)
{
   const struct cg_function *f = x->f;
   const struct cg_ins *ins = &f->ins[v];
   uint32_t op[3], n = 0, i;

   if (ins->ins_type == CG_V256 || (ins->ins_op == CG_ARG && (ins->ins_type == CG_I1 || cga_is_v(ins->ins_type))))
      return 0;
   switch (ins->ins_op)
   {
      case CG_CONST: case CG_VCONST: case CG_ARG: case CG_FENCE: case CG_BR: case CG_DATA:
         break;
      case CG_FMA: case CG_VBLEND: case CG_SELECT:
         op[n++] = ins->ins_c;
         /* fall through */
      case CG_ADD: case CG_SUB: case CG_MUL: case CG_AND: case CG_OR: case CG_XOR:
      case CG_SHL: case CG_LSHR: case CG_ASHR: case CG_ROTL: case CG_UDIV: case CG_SDIV: case CG_ICMP:
      case CG_UMULH: case CG_FCMP: case CG_V2: case CG_VINSERT: case CG_STORE: case CG_ATOMIC_OR:
         op[n++] = ins->ins_a;
         op[n++] = ins->ins_b;
         break;
      case CG_VSHUF:
         op[n++] = ins->ins_a;
         if (ins->ins_b != CG_NO)
            op[n++] = ins->ins_b;
         break;
      case CG_V1: case CG_VSHIFT: case CG_VTEST: case CG_VPART:
      case CG_ZEXT: case CG_SEXT: case CG_TRUNC: case CG_BSWAP: case CG_CTLZ:
      case CG_LOAD: case CG_CONDBR:
         op[n++] = ins->ins_a;
         break;
      case CG_RET:
         if (ins->ins_a != CG_NO)
            op[n++] = ins->ins_a;
         break;
      case CG_CALL:
         if (ins->ins_type > CG_F64)
            return 0;
         if (ins->ins_a == CG_NO)
            op[n++] = ins->ins_b;
         for (i = 0; i < ins->ins_count; i++)
         {
            const int type = cga_type_of(x, f->lists[ins->ins_c + i]);
            if (type == CG_VOID || type > CG_F64 || (cga_is_v(type) ? i >= 8 : cga_arg(ins->ins_aux, i) < 0)
                  || cga_is_v(type) != cga_is_v(cga_type_of(x, f->lists[ins->ins_c])))
               return 0;
            x->val[f->lists[ins->ins_c + i]].val_uses++;
         }
         break;
      case CG_PHI:
         for (i = 0; i < ins->ins_count; i++)
         {
            const int type = cga_type_of(x, f->lists[ins->ins_c + i * 2 + 1]);
            if (type == CG_VOID || cga_is_v(type) != cga_is_v(ins->ins_type) || f->lists[ins->ins_c + i * 2] >= f->blocks_size)
               return 0;
            x->val[f->lists[ins->ins_c + i * 2 + 1]].val_uses++;
         }
         break;
      default:
         /* (CG_VX and CG_VTABLE are what some x86-64 processors have) */
         return 0;
   }
   for (i = 0; i < n; i++)
   {
      if (cga_type_of(x, op[i]) == CG_VOID || f->ins[op[i]].ins_type == CG_V256)
         return 0;
      x->val[op[i]].val_uses++;
   }
   return 1;
}

/* Which bits an AND with mask leaves of a value moved by n: how many from the
 * lowest it leaves on, or 0 when that is not what it does */
static uint32_t cga_field(const struct cg_ins *moved, uint64_t mask, uint32_t n)
{
   const uint32_t bits = cga_bits(moved->ins_type);
   uint32_t many = 0;

   mask &= bits == 64 ? ~(uint64_t)0 : 0xFFFFFFFFu;
   if (moved->ins_op == CG_SHL)
      mask >>= n;
   else if (n)
      mask &= ((uint64_t)1 << (bits - n)) - 1;
   while (mask & 1)
   {
      mask >>= 1;
      many++;
   }
   return mask ? 0 : many;
}

/* Whether instruction v can do what its value c is as well, and how */
static int cga_with_of(const struct cga *x, uint32_t v, uint32_t c, uint32_t other, int is_second)
{
   const struct cg_ins *all = x->f->ins, *ins = &all[v], *with = &all[c];
   const struct cga_value *val = &x->val[c];
   const int sums  = ins->ins_op == CG_ADD || ins->ins_op == CG_SUB, bits = ins->ins_op >= CG_AND && ins->ins_op <= CG_XOR;
   const uint32_t by = with->ins_op == CG_ZEXT || with->ins_op == CG_SEXT ? CG_NO : with->ins_b;
   uint64_t n;

   if (val->val_uses != 1 || val->val_name != c || val->val_with || (val->val_flags & CGA_FUSED)
         || val->val_block != x->val[v].val_block || with->ins_op < CG_ADD || with->ins_op > CG_SEXT
         || cga_is_const(x, cga_root(x, with->ins_a)))
      return CGA_ALONE;
   if (ins->ins_op >= CG_SHL && ins->ins_op <= CG_ROTL)
   {
      const uint32_t low = cga_bits(ins->ins_type) - 1;
      return is_second && with->ins_op == CG_AND && cga_is_const(x, by) && (cga_number(x, by) & low) == low ? CGA_BY_SOME : CGA_ALONE;
   }
   if (with->ins_type != ins->ins_type || (ins->ins_op == CG_SUB && !is_second))
      return CGA_ALONE;
   if (ins->ins_op == CG_AND && cga_is_const(x, other))
   {
      if ((with->ins_op != CG_SHL && with->ins_op != CG_LSHR) || !cga_is_const(x, by) || (n = cga_number(x, by)) >= cga_bits(ins->ins_type))
         return CGA_ALONE;
      return cga_field(with, cga_number(x, other), (uint32_t)n) ? CGA_FIELD : CGA_ALONE;
   }
   if (cga_is_const(x, cga_root(x, other)))
      return CGA_ALONE;
   switch (with->ins_op)
   {
      case CG_SHL: case CG_LSHR: case CG_ASHR: case CG_ROTL:
         return (bits || (sums && with->ins_op != CG_ROTL)) && cga_is_const(x, by)
            && cga_number(x, by) < cga_bits(ins->ins_type) ? CGA_MOVED : CGA_ALONE;
      case CG_XOR:
         return bits && cga_is_const(x, by) && cga_number(x, by) == (ins->ins_type == CG_I64 ? ~(uint64_t)0 : 0xFFFFFFFFu) ? CGA_NOT : CGA_ALONE;
      case CG_ZEXT: case CG_SEXT:
         return sums && all[with->ins_a].ins_type != CG_I1 ? CGA_WIDER : CGA_ALONE;
      case CG_MUL:
         return sums ? CGA_TIMES : CGA_ALONE;
   }
   return CGA_ALONE;
}

static void cga_names(struct cga *x)
{
   const struct cg_function *f = x->f;
   uint32_t v, b = 0;

   for (v = 0; v < f->ins_size; v++)
   {
      struct cga_value *val = &x->val[v];
      while (b < f->blocks_size && v >= f->blocks[b].block_end)
         b++;
      val->val_name  = v;
      val->val_block = b;
      val->val_at    = CGA_NONE;
      val->val_hint  = CGA_NONE;
      val->val_start = CG_NO;
      val->val_phi   = CG_NO;
      val->val_copy  = CG_NO;
      val->val_read  = CG_NO;
   }
   for (v = 0; v < f->ins_size; v++)
      if (!cga_can(x, v))
      {
         x->failed = 1;
         return;
      }

   for (v = 0; v < f->ins_size; v++)
   {
      const struct cg_ins *ins = &f->ins[v];
      const uint32_t a = ins->ins_a;

      switch (ins->ins_op)
      {
         case CG_TRUNC:
            if (ins->ins_type != CG_I1)
               x->val[v].val_name = cga_root(x, a);
            break;
         case CG_SEXT:
            if (f->ins[a].ins_op == CG_LOAD && x->val[a].val_uses == 1 && f->ins[a].ins_type != CG_I1)
            {
               x->val[v].val_name   = a;
               x->val[a].val_flags |= CGA_SIGNED;
            }
            break;
         case CG_ZEXT:
            if (cga_clean(x, a) && !cga_is_const(x, a))
               x->val[v].val_name = cga_root(x, a);
            break;
         case CG_AND:
            if (cga_is_const(x, ins->ins_b) && ins->ins_type == CG_I64 && cga_number(x, ins->ins_b) == 0xFFFFFFFFu
                  && !cga_is_const(x, cga_root(x, a)) && f->ins[cga_root(x, a)].ins_type <= CG_I32 && cga_clean(x, a)
                  && !(x->val[cga_root(x, a)].val_flags & CGA_SIGNED))
               x->val[v].val_name = cga_root(x, a);
            break;
         case CG_SELECT:
         case CG_CONDBR:
            if (x->val[a].val_uses != 1)
               break;
            if (f->ins[a].ins_op == CG_VTEST || (f->ins[a].ins_op == CG_FCMP && f->ins[a].ins_aux != CG_F_ONE && f->ins[a].ins_aux != CG_F_UEQ))
               x->val[a].val_flags |= CGA_FUSED;
            else if (f->ins[a].ins_op == CG_ICMP)
            {
               /* and whether some of its bits are set */
               const uint32_t all = f->ins[a].ins_a, with = f->ins[a].ins_b;
               x->val[a].val_flags |= CGA_FUSED;
               if ((f->ins[a].ins_aux == CG_EQ || f->ins[a].ins_aux == CG_NE) && cga_is_const(x, with) && !cga_number(x, with)
                     && f->ins[all].ins_op == CG_AND && x->val[all].val_uses == 1 && x->val[all].val_name == all
                     && (f->ins[all].ins_type >= CG_I32 || cga_is_const(x, f->ins[all].ins_b)))
                  x->val[all].val_flags |= CGA_FUSED;
            }
            break;
      }
   }
   for (v = 0; v < f->ins_size; v++)
      x->val[v].val_name = cga_root(x, v);

   for (v = 0; v < f->ins_size; v++)
   {
      const struct cg_ins *ins = &f->ins[v];
      struct cga_value *val    = &x->val[v];

      if (ins->ins_op < CG_ADD || ins->ins_op > CG_ROTL || ins->ins_op == CG_MUL || ins->ins_type < CG_I32
            || val->val_name != v || (val->val_flags & CGA_FUSED) || ins->ins_a == ins->ins_b)
         continue;
      val->val_with = cga_with_of(x, v, ins->ins_b, ins->ins_a, 1);
      if (val->val_with)
         x->val[ins->ins_b].val_flags |= CGA_FUSED;
      else if ((val->val_with = cga_with_of(x, v, ins->ins_a, ins->ins_b, 0)) != CGA_ALONE)
         x->val[ins->ins_a].val_flags |= CGA_FUSED;
   }
}

static int cga_works(const struct cga *x, uint32_t v)
{
   return !((cga_pure(x->f->ins[v].ins_op) && !(x->val[v].val_flags & CGA_NEED)) || (x->val[v].val_flags & CGA_FUSED));
}

static void cga_need(struct cga *x)
{
   const struct cg_function *f = x->f;
   uint32_t use[8], v, i, n;
   int again;

   do
   {
      again = 0;
      for (v = f->ins_size; v--; )
      {
         const struct cg_ins *ins = &f->ins[v];

         if (!cga_works(x, v))
            continue;
         n = cga_uses(x, v, use);
         for (i = 0; i < n; i++)
         {
            if (use[i] > v && !(x->val[use[i]].val_flags & CGA_NEED))
               again = 1;
            x->val[use[i]].val_flags |= CGA_NEED;
         }
         if (ins->ins_op == CG_CALL || ins->ins_op == CG_PHI)
         {
            const uint32_t step = ins->ins_op == CG_PHI ? 2 : 1;
            for (i = 0; i < ins->ins_count; i++)
            {
               const uint32_t u = cga_name(x, f->lists[ins->ins_c + i * step + step - 1]);
               if (cga_is_const(x, u))
                  continue;
               if (u > v && !(x->val[u].val_flags & CGA_NEED))
                  again = 1;
               x->val[u].val_flags |= CGA_NEED;
            }
         }
      }
   } while (again);
}

static int cga_successors(const struct cga *x, uint32_t b, uint32_t *to)
{
   const struct cg_ins *ins = &x->f->ins[x->f->blocks[b].block_end - 1];
   if (ins->ins_op == CG_BR)
   {
      to[0] = ins->ins_a;
      return 1;
   }
   if (ins->ins_op == CG_CONDBR)
   {
      to[0] = ins->ins_b;
      to[1] = ins->ins_c;
      return 2;
   }
   return 0;
}

static void cga_extend(struct cga_value *val, uint32_t at)
{
   if (val->val_start == CG_NO || at < val->val_start)
      val->val_start = at;
   if (at > val->val_end)
      val->val_end = at;
}

/* v is used at a place in block b: it lives from where it is made to there,
 * whichever way that is */
static void cga_used(struct cga *x, uint32_t v, uint32_t b, uint32_t at)
{
   struct cga_value *val = &x->val[v];
   uint32_t top = 0, i;

   val->val_wanted++;
   cga_extend(val, at);
   if (b == val->val_block)
      return;
   x->stack[top++] = b;
   while (top)
   {
      const uint32_t now = x->stack[--top];
      cga_extend(val, x->f->blocks[now].block_first * 2);
      for (i = x->starts[now]; i < x->starts[now + 1]; i++)
      {
         const uint32_t from = x->preds[i];
         if (x->seen[from] == v + 1)
            continue;
         x->seen[from] = v + 1;
         cga_extend(val, x->f->blocks[from].block_end * 2 - 1);
         if (from != val->val_block)
            x->stack[top++] = from;
      }
   }
}

static void cga_clobbers(struct cga *x, uint32_t v)
{
   const struct cg_ins *ins = &x->f->ins[v];
   struct cga_clobber *clob = &x->clobbers[x->clobbers_size];

   memset(clob, 0, sizeof(*clob));
   clob->clob_ins = v;
   if (ins->ins_op == CG_ATOMIC_OR)
      clob->clob_mask = CGA_BIT(14) | CGA_BIT(15);
   else if (ins->ins_op == CG_CALL && !(ins->ins_flags & CG_TAIL))
   {
      x->calls = 1;
      if (ins->ins_aux == CG_CALL_KEEPS)
         clob->clob_mask = CGA_BIT(0);
      else
      {
         const int c_function = ins->ins_aux == CG_CALL_C;
         clob->clob_mask    = c_function ? CGA_FREE & ~CGA_KEPT : CGA_FREE;
         clob->clob_vectors = c_function ? CGA_FREE_V & ~CGA_KEPT_V : CGA_FREE_V;
         clob->clob_wide    = CGA_FREE_V;
      }
   }
   else
      return;
   x->clobbers_size++;
}

static void cga_live(struct cga *x)
{
   const struct cg_function *f = x->f;
   uint32_t use[8], b, v, i, n, to[2];

   /* Who comes before a block, all in one list */
   memset(x->starts, 0, (f->blocks_size + 2) * sizeof(*x->starts));
   for (b = 0; b < f->blocks_size; b++)
      for (n = (uint32_t)cga_successors(x, b, to); n--; )
         x->starts[to[n] + 2]++;
   for (b = 0; b < f->blocks_size; b++)
      x->starts[b + 2] += x->starts[b + 1];
   for (b = 0; b < f->blocks_size; b++)
      for (n = (uint32_t)cga_successors(x, b, to); n--; )
         x->preds[x->starts[to[n] + 1]++] = b;
   for (b = 0; b < f->blocks_size; b++)
   {
      x->loops[b] = 0;
      for (i = x->starts[b]; i < x->starts[b + 1]; i++)
         if (x->preds[i] >= b)
            x->loops[b] = 1;
   }

   for (v = 0; v < f->ins_size; v++)
   {
      const struct cg_ins *ins = &f->ins[v];
      const uint32_t block = x->val[v].val_block;

      if (!cga_works(x, v))
         continue;
      if (x->val[v].val_flags & CGA_NEED)
         cga_extend(&x->val[v], ins->ins_op == CG_ARG ? 0 : ins->ins_op == CG_PHI
               ? f->blocks[block].block_first * 2 : v * 2 + 1);
      n = cga_uses(x, v, use);
      for (i = 0; i < n; i++)
         /* (what is still read when registers of an instruction's own are written) */
         cga_used(x, use[i], block, v * 2 + (ins->ins_op == CG_ATOMIC_OR));

      if (ins->ins_op == CG_CALL)
         for (i = 0; i < ins->ins_count; i++)
         {
            const uint32_t u = cga_name(x, f->lists[ins->ins_c + i]);
            if (cga_is_const(x, u))
               continue;
            cga_used(x, u, block, v * 2);
            if (x->val[u].val_hint < 0)
               x->val[u].val_hint = cga_is_v(f->ins[u].ins_type) ? CGA_V + (int32_t)i : cga_arg(ins->ins_aux, i);
         }
      else if (ins->ins_op == CG_PHI)
         for (i = 0; i < ins->ins_count; i++)
         {
            const uint32_t from = f->lists[ins->ins_c + i * 2];
            const uint32_t u    = cga_name(x, f->lists[ins->ins_c + i * 2 + 1]);
            if (cga_is_const(x, u))
               continue;
            cga_used(x, u, from, f->blocks[from].block_end * 2 - 1);
            if (x->val[v].val_flags & CGA_NEED)
               x->val[u].val_phi = v;
         }
      else if (ins->ins_op == CG_ARG)
      {
         x->val[v].val_hint = cga_arg(f->convention, ins->ins_a);
         if (x->val[v].val_hint < 0)
            x->failed = 1;
      }
      cga_clobbers(x, v);
   }
}

/* How much is lost with a value on the stack: how often it is read for how
 * long it is in the way */
static uint32_t cga_worth(const struct cga_value *val)
{
   const uint32_t length = val->val_end - val->val_start + 1;
   return val->val_wanted >= 0x10000 ? 0xFFFFFFFFu : (val->val_wanted << 16) / length;
}

/* A place on the stack. 16 bytes begin where 16 do */
static int32_t cga_slot_new(struct cga *x, int type)
{
   uint32_t at;
   if (type == CG_V128)
      x->slots += x->slots & 1;
   at        = x->slots;
   x->slots += type == CG_V128 ? 2 : 1;
   return CGA_SLOTS + (int32_t)at;
}

/* The place of another value, when nobody is in it for as long as val is */
static int32_t cga_place_of(const struct cga *x, uint32_t v, const uint32_t *active)
{
   const int32_t at = x->val[v].val_at;
   return !cga_is_const(x, v) && at >= 0 && at < CGA_SLOTS && active[at] == CG_NO ? at : CGA_NONE;
}

static void cga_allocate(struct cga *x)
{
   const struct cg_function *f = x->f;
   uint32_t active[CGA_SLOTS], first = 0, soonest = CG_NO, i, k, v;

   for (i = 0; i < CGA_SLOTS; i++)
      active[i] = CG_NO;

   /* By where they start. They come almost so: only what is used before it
    * is made, in a loop, is not */
   for (v = 0; v < f->ins_size; v++)
   {
      if (!(x->val[v].val_flags & CGA_NEED))
         continue;
      for (k = x->order_size++; k && x->val[x->order[k - 1]].val_start > x->val[v].val_start; k--)
         x->order[k] = x->order[k - 1];
      x->order[k] = v;
   }

   for (i = 0; i < x->order_size; i++)
   {
      const uint32_t now       = x->order[i];
      struct cga_value *val    = &x->val[now];
      const struct cg_ins *ins = &f->ins[now];
      const int in_v           = cga_is_v(ins->ins_type), first_r = in_v ? CGA_V : 0;
      uint32_t can             = in_v ? CGA_FREE_V : CGA_FREE;
      int32_t r                = val->val_hint;

      /* (not before the first of them ends) */
      if (soonest <= val->val_start)
      {
         soonest = CG_NO;
         for (k = 0; k < CGA_SLOTS; k++)
         {
            if (active[k] == CG_NO)
               continue;
            if (x->val[active[k]].val_end <= val->val_start)
               active[k] = CG_NO;
            else if (x->val[active[k]].val_end < soonest)
               soonest = x->val[active[k]].val_end;
         }
      }

      while (first < x->clobbers_size && x->clobbers[first].clob_ins * 2 < val->val_start)
         first++;
      for (k = first; k < x->clobbers_size && x->clobbers[k].clob_ins * 2 < val->val_end; k++)
         can &= ~(!in_v ? x->clobbers[k].clob_mask : ins->ins_type == CG_V128 ? x->clobbers[k].clob_wide : x->clobbers[k].clob_vectors);

      if (ins->ins_op != CG_ARG)
      {
         if (r >= 0 && active[r] != CG_NO)
            r = CGA_NONE;
         /* Where the phi is that it is to be, or where what a phi is was, or
          * what it is written over: then there is nothing to be moved */
         if (ins->ins_op == CG_PHI)
            for (k = 0; k < ins->ins_count && r < 0; k++)
               r = cga_place_of(x, cga_name(x, f->lists[ins->ins_c + k * 2 + 1]), active);
         else if (val->val_phi != CG_NO && x->val[val->val_phi].val_at >= 0 && x->val[val->val_phi].val_at < CGA_SLOTS
               && active[x->val[val->val_phi].val_at] == CG_NO)
            r = x->val[val->val_phi].val_at;
         else if (r < 0 && (ins->ins_op == CG_FMA || ins->ins_op == CG_VBLEND))
            r = cga_place_of(x, cga_name(x, ins->ins_c), active);
         else if (r < 0 && ins->ins_op == CG_VINSERT)
            r = cga_place_of(x, cga_name(x, ins->ins_a), active);
      }
      if (r < first_r || r >= first_r + 32 || active[r] != CG_NO || !(can & CGA_BIT(r - first_r)))
      {
         /* (those that have to be given back come after the others) */
         const uint32_t kept = f->convention == CG_CALL_GHC ? 0 : in_v ? CGA_KEPT_V : CGA_KEPT;
         r = CGA_NONE;
         for (k = 0; k < 64 && r < 0; k++)
            if ((can & (k < 32 ? ~kept : kept) & CGA_BIT(k & 31)) && active[first_r + (int)(k & 31)] == CG_NO)
               r = first_r + (int)(k & 31);
      }
      if (r < 0)
      {
         /* The one that is worth the least goes to the stack */
         uint32_t least = cga_worth(val);
         for (k = 0; k < 32; k++)
            if ((can & CGA_BIT(k)) && cga_worth(&x->val[active[first_r + (int)k]]) < least)
            {
               least = cga_worth(&x->val[active[first_r + (int)k]]);
               r     = first_r + (int)k;
            }
         if (r < 0)
         {
            val->val_at = cga_slot_new(x, ins->ins_type);
            continue;
         }
         x->val[active[r]].val_at = cga_slot_new(x, f->ins[active[r]].ins_type);
      }
      val->val_at = r;
      active[r]   = now;
      if (val->val_end < soonest)
         soonest = val->val_end;
      if (in_v)
         x->saved_v |= CGA_BIT(r - CGA_V);
      else
         x->saved |= CGA_BIT(r);
   }
}

/* -- copies -------------------------------------------------------------- */

/* Whether a number is more than one instruction, or is read from memory */
static int cga_costs(const struct cga *x, uint32_t v)
{
   const struct cg_ins *ins = &x->f->ins[v];
   uint32_t i, zeros = 0, ones = 0, count;
   uint64_t n;

   if (ins->ins_op == CG_VCONST)
   {
      const uint32_t *words = x->f->lists + ins->ins_c;
      count = ins->ins_type == CG_F32 ? 1 : ins->ins_type == CG_F64 ? 2 : 4;
      for (i = 0; i < count && !words[i]; i++)
         ;
      return i < count;
   }
   n = cga_number(x, v);
   for (i = 0; i < 4; i++)
   {
      zeros += !(n >> i * 16 & 0xFFFF);
      ones  += (n >> i * 16 & 0xFFFF) == 0xFFFF;
   }
   return zeros < 3 && ones < 3 && a64_bitmask(n, 1) == A64_NOT_ONE;
}

/* v is read at a place: one that was read before in this block since from,
 * with no call in between, has a copy from there on */
static void cga_read(struct cga *x, uint32_t v, uint32_t at, uint32_t from)
{
   struct cga_value *val = &x->val[v];

   if (cga_is_const(x, v) ? !cga_costs(x, v) : val->val_at < CGA_SLOTS)
      return;
   if (val->val_read == CG_NO || val->val_read < from)
      ;
   else if (val->val_copy != CG_NO && x->copies[val->val_copy].cop_end == val->val_read && x->copies[val->val_copy].cop_start >= from)
      x->copies[val->val_copy].cop_end = at;
   else if (val->val_read != at)
   {
      struct cga_copy *copy = &x->copies[x->copies_size];
      copy->cop_value = v;
      copy->cop_start = val->val_read;
      copy->cop_end   = at;
      copy->cop_next  = val->val_copy;      /* (the one before it, for now) */
      copy->cop_at    = CGA_NONE;
      copy->cop_there = 0;
      val->val_copy   = x->copies_size++;
   }
   val->val_read = at;
}

/* Registers for them: those that no value and no other copy is in meanwhile */
static void cga_copies(struct cga *x)
{
   const struct cg_function *f = x->f;
   uint32_t from[CGA_SLOTS + 1], next[CGA_SLOTS], use[8], kept[2], b, v, i, k, n;
   /* (the values of each register, by where they start) */
   uint32_t *const in = x->seen_values, *const sorted = x->sorted;

   for (b = 0; b < f->blocks_size; b++)
   {
      uint32_t since = f->blocks[b].block_first * 2;
      for (v = f->blocks[b].block_first; v < f->blocks[b].block_end; v++)
      {
         const struct cg_ins *ins = &f->ins[v];
         uint32_t op[3];

         if (!cga_works(x, v))
            continue;
         if (ins->ins_op == CG_CALL || ins->ins_op == CG_ATOMIC_OR)
         {
            since = v * 2 + 1;
            continue;
         }
         n = cga_uses(x, v, use);
         for (i = 0; i < n; i++)
            cga_read(x, use[i], v * 2, since);
         n = 0;
         switch (ins->ins_op)
         {
            case CG_FMA: case CG_VBLEND: case CG_SELECT:
               op[n++] = ins->ins_c;
               /* fall through */
            case CG_ADD: case CG_SUB: case CG_MUL: case CG_AND: case CG_OR: case CG_XOR: case CG_ICMP:
            case CG_UMULH: case CG_FCMP: case CG_V2: case CG_VINSERT: case CG_STORE:
               op[n++] = ins->ins_b;
               if (ins->ins_op != CG_SELECT && ins->ins_op != CG_STORE)
                  op[n++] = ins->ins_a;
               break;
         }
         for (i = 0; i < n; i++)
         {
            const uint32_t name = cga_name(x, op[i]);
            const int type      = f->ins[name].ins_type;
            /* (what an instruction has in it is not one) */
            if (!cga_is_const(x, name) || (!cga_is_v(type) && (type < CG_I32
                  || ((ins->ins_op == CG_AND || ins->ins_op == CG_OR || ins->ins_op == CG_XOR)
                     && a64_bitmask(cga_number(x, name), type == CG_I64) != A64_NOT_ONE))))
               continue;
            cga_read(x, name, v * 2, since);
         }
      }
   }
   if (!x->copies_size)
      return;

   /* (not those that would have to be given back only for this) */
   kept[0] = f->convention == CG_CALL_GHC ? 0 : CGA_KEPT & ~x->saved;
   kept[1] = f->convention == CG_CALL_C ? CGA_KEPT_V & ~x->saved_v : 0;

   memset(from, 0, sizeof(from));
   for (i = 0; i < x->order_size; i++)
      if (x->val[x->order[i]].val_at >= 0 && x->val[x->order[i]].val_at < CGA_SLOTS)
         from[x->val[x->order[i]].val_at + 1]++;
   for (k = 0; k < CGA_SLOTS; k++)
   {
      from[k + 1] += from[k];
      next[k]      = from[k];
   }
   for (i = 0; i < x->order_size; i++)
      if (x->val[x->order[i]].val_at >= 0 && x->val[x->order[i]].val_at < CGA_SLOTS)
         in[next[x->val[x->order[i]].val_at]++] = x->order[i];
   for (k = 0; k < CGA_SLOTS; k++)
      next[k] = from[k];

   /* By where they start, which is almost how they come */
   for (i = 0; i < x->copies_size; i++)
   {
      for (k = i; k && x->copies[sorted[k - 1]].cop_start > x->copies[i].cop_start; k--)
         sorted[k] = sorted[k - 1];
      sorted[k] = i;
   }
   for (k = 0; k < CGA_SLOTS; k++)
      x->busy[k] = 0;
   for (i = 0; i < x->copies_size; i++)
   {
      struct cga_copy *copy = &x->copies[sorted[i]];
      const int in_v        = cga_is_v(f->ins[copy->cop_value].ins_type);
      const uint32_t can    = (in_v ? CGA_FREE_V : CGA_FREE) & ~kept[in_v];

      for (k = 0; k < 32; k++)
      {
         const uint32_t reg = k + (in_v ? CGA_V : 0);
         if (!(can & CGA_BIT(k)) || x->busy[reg] > copy->cop_start)
            continue;
         while (next[reg] < from[reg + 1] && x->val[in[next[reg]]].val_end < copy->cop_start)
            next[reg]++;
         if (next[reg] < from[reg + 1] && x->val[in[next[reg]]].val_start <= copy->cop_end)
            continue;
         copy->cop_at = (int32_t)reg;
         x->busy[reg] = copy->cop_end + 1;
         break;
      }
   }
   /* Each value's from the first one on */
   for (i = 0; i < x->copies_size; i++)
      x->val[x->copies[i].cop_value].val_copy = CG_NO;
   for (i = x->copies_size; i--; )
   {
      struct cga_copy *copy = &x->copies[sorted[i]];
      copy->cop_next = x->val[copy->cop_value].val_copy;
      x->val[copy->cop_value].val_copy = sorted[i];
   }
}

/* The register that v has a copy in here, or CGA_NONE, and whether it has to
 * be put there first */
static int32_t cga_copy_of(struct cga *x, uint32_t v, int *is_new)
{
   uint32_t c = x->val[v].val_copy;

   while (c != CG_NO && x->copies[c].cop_end < x->now)
      c = x->copies[c].cop_next;
   x->val[v].val_copy = c;
   if (c == CG_NO || x->copies[c].cop_start > x->now || x->copies[c].cop_at < 0)
      return CGA_NONE;
   *is_new = !x->copies[c].cop_there;
   x->copies[c].cop_there = 1;
   return x->copies[c].cop_at;
}

/* -- instructions -------------------------------------------------------- */

#define PUT3(op, d, n, m) a64_3(&x->buf, op, (unsigned int)(d), (unsigned int)(n), (unsigned int)(m))
#define PUT2(op, d, n)    a64_2(&x->buf, op, (unsigned int)(d), (unsigned int)(n))

static uint32_t cga_wide(int type)
{
   return type == CG_I64 ? A64_X : 0;
}

static void cga_mov(struct cga *x, int to, int from)
{
   if (to != from)
      PUT3(A64_ORR | A64_X, to, A64_ZERO, from);
}

static void cga_vmov(struct cga *x, int to, int from)
{
   if (to != from)
      PUT3(A64_V_ORR, to, from, from);
}

/* A number to a register, all 64 bits of it */
static void cga_mov_number(struct cga *x, int to, uint64_t n)
{
   uint32_t i, zeros = 0, ones = 0, mask, first = 1;
   int inverted;

   for (i = 0; i < 4; i++)
   {
      zeros += !(n >> i * 16 & 0xFFFF);
      ones  += (n >> i * 16 & 0xFFFF) == 0xFFFF;
   }
   mask = zeros < 3 && ones < 3 ? a64_bitmask(n, 1) : A64_NOT_ONE;
   if (mask != A64_NOT_ONE)
   {
      PUT2(A64_ORR_N | A64_X | mask, to, A64_ZERO);
      return;
   }
   inverted = ones > zeros;
   for (i = 0; i < 4; i++)
   {
      const uint32_t part = (uint32_t)(n >> i * 16 & 0xFFFF);
      if (part == (inverted ? 0xFFFFu : 0u))
         continue;
      a64_put(&x->buf, (first ? inverted ? A64_MOVN : A64_MOVZ : A64_MOVK) | A64_X | i << 21 | ((first && inverted ? ~part & 0xFFFF : part) << 5) | (uint32_t)to);
      first = 0;
   }
   if (first)
      a64_put(&x->buf, (inverted ? A64_MOVN : A64_MOVZ) | A64_X | (uint32_t)to);
}

/* A place on the stack from or to a register, 8 or 16 bytes */
static void cga_slot(struct cga *x, int load, int type, int r, int32_t at)
{
   const uint32_t disp = (uint32_t)(at - CGA_SLOTS) * 8;
   if (type == CG_V128)
      PUT2(A64_AT_NUMBER | A64_AT_VECTOR | (load ? 3u : 2u) << 22 | disp / 16 << 10, r, A64_SP);
   else
      PUT2(A64_AT_NUMBER | 3u << 30 | (cga_is_v(type) ? A64_AT_VECTOR : 0) | (load ? 1u : 0u) << 22 | disp / 8 << 10, r, A64_SP);
}

/* The register v is in, which is spare when it was in none. zero: a 0 can be
 * the one that always is */
static int cga_reg(struct cga *x, uint32_t v, int spare, int zero)
{
   const int number = cga_is_const(x, v = cga_name(x, v));
   int32_t copy;
   int is_new = 1;

   if (number && zero && !cga_number(x, v))
      return (int)A64_ZERO;
   if (!number && x->val[v].val_at < CGA_SLOTS)
      return x->val[v].val_at;
   copy = cga_copy_of(x, v, &is_new);
   if (copy != CGA_NONE)
      spare = copy;
   if (is_new && number)
      cga_mov_number(x, spare, cga_number(x, v));
   else if (is_new)
      cga_slot(x, 1, CG_I64, spare, x->val[v].val_at);
   return spare;
}

/* As that, with nothing (or, for is_signed, its sign) above its bits */
static int cga_reg_whole(struct cga *x, uint32_t v, int spare, int is_signed)
{
   const int type = x->f->ins[v].ins_type;
   int r;

   if (cga_is_const(x, v) && type < CG_I32)
   {
      const uint64_t n = is_signed ? (uint64_t)cga_signed(x, v) : cga_number(x, v);
      if (!n)
         return (int)A64_ZERO;
      cga_mov_number(x, spare, n);
      return spare;
   }
   r = cga_reg(x, v, spare, 1);
   if (r == (int)A64_ZERO || type >= CG_I32 || (!is_signed && cga_clean(x, v)))
      return r;
   PUT2((is_signed ? A64_SBFM : A64_UBFM) | (cga_bits(type) - 1) << 10, spare, r);
   return spare;
}

static void cga_number_after(struct cga *x, uint32_t list, uint32_t words, uint32_t symbols)
{
   struct cga_number_at *num = &x->numbers[x->numbers_size++];
   num->num_at      = (uint32_t)x->buf.a64_size;
   num->num_list    = list;
   num->num_words   = words;
   num->num_symbols = symbols;
   num->num_far     = 0;
}

/* 1, 2 or 4 words of a number to a vector register. Where the end is too far
 * away they are here, and it goes on after them */
static void cga_vload(struct cga *x, int to, uint32_t list, uint32_t count)
{
   const uint32_t op = A64_LITERAL | A64_AT_VECTOR | (count == 4 ? 2u : count / 2) << 30 | (uint32_t)to;
   uint32_t i;

   if (!x->is_far)
   {
      cga_number_after(x, list, count, 0);
      a64_put(&x->buf, op);
      return;
   }
   a64_put(&x->buf, op | 2u << 5);
   a64_put(&x->buf, A64_B | (count + 1));
   for (i = 0; i < count; i++)
      a64_put(&x->buf, x->f->lists[list + i]);
}

/* A number of a vector register's */
static void cga_vnumber(struct cga *x, int to, uint32_t v)
{
   const struct cg_ins *ins = &x->f->ins[v];
   const uint32_t *words = x->f->lists + ins->ins_c;
   const uint32_t count  = ins->ins_type == CG_F32 ? 1 : ins->ins_type == CG_F64 ? 2 : 4;
   const uint32_t n      = words[0];
   uint32_t i, byte;

   for (i = 1; i < count && words[i] == n; i++)
      ;
   if (i == count)
   {
      /* One of 8 bits everywhere, or of 32 or 16 bits with 8 of them set */
      if (!n)
      {
         PUT2(A64_V_ZERO, to, 0);
         return;
      }
      if (n == (n & 0xFF) * 0x01010101u)
      {
         byte = n & 0xFF;
         PUT2(A64_V_MOVI | 14u << 12 | (byte >> 5) << 16, to, byte & 31);
         return;
      }
      for (i = 0; i < 4; i++)
      {
         const uint32_t kept = (uint32_t)0xFF << i * 8;
         const int inverted  = (~n & ~kept) == 0;
         if ((n & ~kept) == 0 || inverted)
         {
            byte = (inverted ? ~n : n) >> i * 8 & 0xFF;
            PUT2(A64_V_MOVI | (inverted ? A64_V_U : 0) | i * 2 << 12 | (byte >> 5) << 16, to, byte & 31);
            return;
         }
      }
      if (n >> 16 == (n & 0xFFFF) && (!(n & 0xFF) || !(n >> 8 & 0xFF)))
      {
         byte = n & 0xFF ? n & 0xFF : n >> 8 & 0xFF;
         PUT2(A64_V_MOVI | (n & 0xFF ? 8u : 10u) << 12 | (byte >> 5) << 16, to, byte & 31);
         return;
      }
   }
   cga_vload(x, to, ins->ins_c, count);
}

static int cga_vreg(struct cga *x, uint32_t v, int spare)
{
   const int number = cga_is_const(x, v = cga_name(x, v));
   int32_t copy;
   int is_new = 1;

   if (!number && x->val[v].val_at < CGA_SLOTS)
      return x->val[v].val_at - CGA_V;
   copy = cga_copy_of(x, v, &is_new);
   if (copy != CGA_NONE)
      spare = copy - CGA_V;
   if (is_new && number)
      cga_vnumber(x, spare, v);
   else if (is_new)
      cga_slot(x, 1, x->f->ins[v].ins_type, spare, x->val[v].val_at);
   return spare;
}

/* -- moves --------------------------------------------------------------- */

static void cga_move_one(struct cga *x, const struct cga_move *move)
{
   const int in_v  = cga_is_v(move->move_type), type = move->move_type == CG_V128 ? CG_V128 : in_v ? CG_F64 : CG_I64;
   const int first = in_v ? CGA_V : 0;
   int by = move->move_to < CGA_SLOTS ? move->move_to - first : in_v ? CGA_V2 : CGA_T0;

   if (move->move_from == CGA_NONE)
   {
      if (in_v)
         cga_vnumber(x, by, move->move_const);
      else if (move->move_to >= CGA_SLOTS && !cga_number(x, move->move_const))
         by = (int)A64_ZERO;
      else
         cga_mov_number(x, by, cga_number(x, move->move_const));
   }
   else if (move->move_from >= CGA_SLOTS)
      cga_slot(x, 1, type, by, move->move_from);
   else if (move->move_to >= CGA_SLOTS)
      by = move->move_from - first;
   else if (in_v)
      cga_vmov(x, by, move->move_from - first);
   else
      cga_mov(x, by, move->move_from);
   if (move->move_to >= CGA_SLOTS)
      cga_slot(x, 0, type, by, move->move_to);
}

/* All moves as if at once */
static void cga_moves(struct cga *x)
{
   struct cga_move *move = x->moves;
   uint32_t n = x->moves_size, i, k;

   while (n)
   {
      int any = 0;
      for (i = 0; i < n; )
      {
         for (k = 0; k < n && (k == i || move[k].move_from != move[i].move_to); k++)
            ;
         if (k < n)
         {
            i++;
            continue;
         }
         cga_move_one(x, &move[i]);
         move[i] = move[--n];
         any     = 1;
      }
      if (n && !any)
      {
         /* Around in a circle: what the first of them wants is kept aside */
         struct cga_move aside = move[0];
         aside.move_to     = cga_is_v(aside.move_type) ? CGA_V + CGA_V1 : CGA_T1;
         cga_move_one(x, &aside);
         move[0].move_from = aside.move_to;
      }
   }
   x->moves_size = 0;
}

static void cga_move_add(struct cga *x, int32_t to, uint32_t v, int type)
{
   struct cga_move *move = &x->moves[x->moves_size];
   v = cga_name(x, v);
   move->move_to    = to;
   move->move_from  = cga_is_const(x, v) ? CGA_NONE : x->val[v].val_at;
   move->move_const = v;
   move->move_type  = type;
   if (move->move_from != to)
      x->moves_size++;
}

/* What moves on the way from one block to another: whether something does */
static int cga_edge(struct cga *x, uint32_t from, uint32_t to)
{
   const struct cg_function *f = x->f;
   uint32_t v, i;

   x->moves_size = 0;
   for (v = f->blocks[to].block_first; v < f->blocks[to].block_end; v++)
   {
      const struct cg_ins *ins = &f->ins[v];
      if (ins->ins_op == CG_CONST || ins->ins_op == CG_VCONST)
         continue;
      if (ins->ins_op != CG_PHI)
         break;
      if (!(x->val[v].val_flags & CGA_NEED))
         continue;
      for (i = 0; i < ins->ins_count && f->lists[ins->ins_c + i * 2] != from; i++)
         ;
      if (i == ins->ins_count)
         x->failed = 1;
      else
         cga_move_add(x, x->val[v].val_at, f->lists[ins->ins_c + i * 2 + 1], ins->ins_type);
   }
   return x->moves_size != 0;
}

/* -- the frame ----------------------------------------------------------- */

static void cga_frame_one(struct cga *x, int load, int in_v, uint32_t which, uint32_t size, uint32_t at)
{
   const uint32_t pair = size == 16 ? 0xAD000000u : in_v ? 0x6D000000u : 0xA9000000u;
   uint32_t r, next;

   for (r = 0; r < 32; r++)
   {
      if (!(which & CGA_BIT(r)))
         continue;
      for (next = r + 1; next < 32 && !(which & CGA_BIT(next)); next++)
         ;
      /* Two at a time, where there are two */
      if (next < 32 && at / size < 64)
      {
         a64_put(&x->buf, pair | (uint32_t)load << 22 | at / size << 15 | next << 10 | A64_SP << 5 | r);
         at += size * 2;
         r   = next;
         continue;
      }
      cga_slot(x, load, size == 16 ? CG_V128 : in_v ? CG_F64 : CG_I64, (int)r, CGA_SLOTS + (int32_t)(at / 8));
      at += size;
   }
}

static void cga_stack(struct cga *x, uint32_t op)
{
   if (x->frame >> 12)
      PUT2(op | A64_X | 1u << 22 | (x->frame >> 12) << 10, A64_SP, A64_SP);
   if (x->frame & 4095)
      PUT2(op | A64_X | (x->frame & 4095) << 10, A64_SP, A64_SP);
}

static void cga_frame(struct cga *x, int leave)
{
   if (!leave)
      cga_stack(x, A64_SUB_N);
   cga_frame_one(x, leave, 0, x->saved, 8, x->kept_at);
   cga_frame_one(x, leave, 1, x->saved_v, x->f->convention == CG_CALL_KEEPS ? 16 : 8, x->vectors_at);
   if (leave)
      cga_stack(x, A64_ADD_N);
}

/* -- whole numbers -------------------------------------------------------- */

/* d = a + n or a - n. a is not the register that is 0 */
static int cga_add_number(struct cga *x, uint32_t wide, int d, int a, int64_t n)
{
   const uint64_t much  = n < 0 ? (uint64_t)0 - (uint64_t)n : (uint64_t)n;
   const uint32_t op    = (n < 0 ? A64_SUB_N : A64_ADD_N) | wide;

   if (much < 4096)
      PUT2(op | (uint32_t)much << 10, d, a);
   else if (much < 4096 * 4096)
   {
      PUT2(op | 1u << 22 | (uint32_t)(much >> 12) << 10, d, a);
      if (much & 4095)
         PUT2(op | (uint32_t)(much & 4095) << 10, d, d);
   }
   else
      return 0;
   return 1;
}

static const uint8_t cga_conds[] =
{
   0, 0, A64_LO, A64_HS, A64_EQ, A64_NE, A64_LS, A64_HI, 0, 0, 0, 0, A64_LT, A64_GE, A64_LE, A64_GT
};

/* The comparison ins, to the flags: which condition it is then */
static unsigned int cga_compare(struct cga *x, const struct cg_ins *ins)
{
   const uint32_t b = cga_name(x, ins->ins_b);
   const int type   = x->f->ins[ins->ins_a].ins_type, with_sign = ins->ins_aux >= CG_SLT;
   const uint32_t wide = cga_wide(type);
   uint32_t mask;
   int r;

   if (x->val[ins->ins_a].val_flags & CGA_FUSED)
   {
      const struct cg_ins *all = &x->f->ins[ins->ins_a];
      const uint32_t with = cga_name(x, all->ins_b);
      r    = cga_reg(x, all->ins_a, CGA_T0, 0);
      mask = cga_is_const(x, with) ? a64_bitmask(cga_number(x, with), wide != 0) : A64_NOT_ONE;
      if (mask != A64_NOT_ONE)
         PUT2(A64_ANDS_N | wide | mask, A64_ZERO, r);
      else
         PUT3(A64_ANDS | wide, A64_ZERO, r, cga_reg(x, with, CGA_T1, 1));
      return cga_conds[ins->ins_aux];
   }
   if (cga_is_const(x, b))
   {
      const int64_t n = with_sign ? cga_signed(x, b) : (int64_t)cga_number(x, b);
      const uint64_t much = n < 0 ? (uint64_t)0 - (uint64_t)n : (uint64_t)n;
      if (much < 4096)
      {
         r = cga_reg_whole(x, ins->ins_a, CGA_T0, with_sign);
         if (r == (int)A64_ZERO)
            cga_mov_number(x, r = CGA_T0, 0);
         PUT2((n < 0 ? A64_ADDS_N : A64_SUBS_N) | wide | (uint32_t)much << 10, A64_ZERO, r);
         return cga_conds[ins->ins_aux];
      }
   }
   r = cga_reg_whole(x, ins->ins_a, CGA_T0, with_sign);
   PUT3(A64_SUBS | wide, A64_ZERO, r, cga_reg_whole(x, ins->ins_b, CGA_T1, with_sign));
   return cga_conds[ins->ins_aux];
}

static unsigned int cga_float_compare(struct cga *x, const struct cg_ins *ins)
{
   /* (as the flags are after it: not less, but not a number either) */
   static const uint8_t conds[] = { A64_GT, A64_GE, A64_LT, A64_LE, A64_VS, A64_VC, A64_MI, A64_EQ, A64_EQ, A64_NE };
   const int a = cga_vreg(x, ins->ins_a, CGA_V0);
   PUT3(A64_FCMP | (x->f->ins[ins->ins_a].ins_type == CG_F64 ? A64_FD : 0), 0, a, cga_vreg(x, ins->ins_b, CGA_V1));
   return conds[ins->ins_aux];
}

/* Whether all bits are 0, or 1 */
static unsigned int cga_vtest(struct cga *x, const struct cg_ins *ins)
{
   const int a = cga_vreg(x, ins->ins_a, CGA_V0);
   PUT3(A64_V3(1, ins->ins_aux ? 21 : 20) | A64_VSIZE(2), CGA_V2, a, a);
   PUT2(A64_FMOV_X_D, CGA_T0, CGA_V2);
   if (ins->ins_aux)
      PUT2(A64_ADDS_N | A64_X | 1u << 10, A64_ZERO, CGA_T0);
   else
      PUT2(A64_SUBS_N | A64_X, A64_ZERO, CGA_T0);
   return A64_EQ;
}

/* v, one bit, to the flags */
static unsigned int cga_condition(struct cga *x, uint32_t v)
{
   const struct cg_ins *ins = &x->f->ins[v];
   if (x->val[v].val_flags & CGA_FUSED)
      return ins->ins_op == CG_VTEST ? cga_vtest(x, ins) : ins->ins_op == CG_FCMP ? cga_float_compare(x, ins) : cga_compare(x, ins);
   PUT2(A64_ANDS_N | a64_bitmask(1, 0), A64_ZERO, cga_reg(x, v, CGA_T0, 1));
   return A64_NE;
}

static void cga_set(struct cga *x, int d, unsigned int cond)
{
   PUT3(A64_CSINC | (cond ^ 1) << 12, d, A64_ZERO, A64_ZERO);
}

/* a op what b is of something else */
static void cga_two_with(struct cga *x, uint32_t v, int d)
{
   uint32_t first;
   const struct cg_ins *ins = &x->f->ins[v], *with = &x->f->ins[cga_second(x, v, &first)];
   const uint32_t wide = cga_wide(ins->ins_type), top = wide ? 1u << 22 : 0, width = wide ? 64 : 32;
   uint32_t op, n = 0;
   int r, r2, r3;

   switch (ins->ins_op)
   {
      case CG_ADD: op = A64_ADD; break;
      case CG_SUB: op = A64_SUB; break;
      case CG_AND: op = A64_AND; break;
      case CG_OR:  op = A64_ORR; break;
      case CG_XOR: op = A64_EOR; break;
      case CG_SHL: op = A64_LSLV; break;
      case CG_LSHR: op = A64_LSRV; break;
      case CG_ASHR: op = A64_ASRV; break;
      default:     op = A64_RORV; break;
   }
   if (with->ins_op >= CG_SHL && with->ins_op <= CG_ROTL)
      n = (uint32_t)cga_number(x, cga_name(x, with->ins_b));

   switch (x->val[v].val_with)
   {
      case CGA_FIELD:
      {
         const uint32_t many = cga_field(with, cga_number(x, cga_name(x, first)), n);
         r = cga_reg(x, with->ins_a, CGA_T0, 1);
         if (with->ins_op == CG_SHL)
            PUT2(A64_UBFM | wide | top | ((width - n) & (width - 1)) << 16 | (many - 1) << 10, d, r);
         else
            PUT2(A64_UBFM | wide | top | n << 16 | (n + many - 1) << 10, d, r);
         return;
      }
      case CGA_TIMES:
         r  = cga_reg(x, with->ins_a, CGA_T0, 1);
         r2 = cga_reg(x, with->ins_b, CGA_T1, 1);
         if (r != CGA_T0 && r2 != CGA_T1)
            r3 = cga_reg(x, first, CGA_T0, 1);
         else if (x->val[cga_name(x, first)].val_at < CGA_SLOTS)
            r3 = x->val[cga_name(x, first)].val_at;
         else
         {
            PUT3(A64_MUL | wide, CGA_T0, r, r2);
            r3 = cga_reg(x, first, CGA_T1, 1);
            PUT3(op | wide, d, r3, CGA_T0);
            return;
         }
         PUT3(A64_MADD | wide | (ins->ins_op == CG_SUB ? A64_FROM : 0) | (uint32_t)r3 << 10, d, r, r2);
         return;
      case CGA_MOVED:
         op |= with->ins_op == CG_ROTL ? 3u << 22 | ((width - n) & (width - 1)) << 10 : (uint32_t)(with->ins_op - CG_SHL) << 22 | n << 10;
         break;
      case CGA_NOT:
         op |= A64_BIC & ~A64_AND;
         break;
      case CGA_WIDER:
         op |= A64_WIDER | (uint32_t)((with->ins_op == CG_SEXT ? 4 : 0) | (x->f->ins[with->ins_a].ins_type - CG_I8)) << 13;
         break;
   }
   if (ins->ins_op == CG_LSHR || ins->ins_op == CG_ASHR)
      r = cga_reg_whole(x, first, CGA_T0, ins->ins_op == CG_ASHR);
   else
      r = cga_reg(x, first, CGA_T0, 1);
   r2 = cga_reg(x, with->ins_a, CGA_T1, 1);
   if (ins->ins_op == CG_ROTL)
   {
      PUT3(A64_SUB, CGA_T1, A64_ZERO, r2);
      r2 = CGA_T1;
   }
   PUT3(op | wide, d, r, r2);
}

/* a op b */
static void cga_two(struct cga *x, const struct cg_ins *ins, int d)
{
   const int type      = ins->ins_type;
   const uint32_t wide = cga_wide(type), bits = cga_bits(type), top = wide ? 1u << 22 : 0;
   uint32_t a = cga_name(x, ins->ins_a), b = cga_name(x, ins->ins_b), mask, op;
   int r;

   if (cga_is_const(x, a) && ins->ins_op != CG_SUB && ins->ins_op <= CG_XOR)
   {
      const uint32_t other = a;
      a = b;
      b = other;
   }
   switch (ins->ins_op)
   {
      case CG_ADD:
      case CG_SUB:
         r = cga_reg(x, a, CGA_T0, !cga_is_const(x, b));
         if (cga_is_const(x, b))
         {
            /* (of its own type, which the other name need not be) */
            const uint64_t top_bit = (uint64_t)1 << (bits - 1), n = cga_number(x, b) & (top_bit * 2 - 1);
            const int64_t number   = (int64_t)((n ^ top_bit) - top_bit);
            if (cga_add_number(x, wide, d, r, ins->ins_op == CG_SUB ? (int64_t)((uint64_t)0 - (uint64_t)number) : number))
               break;
         }
         PUT3((ins->ins_op == CG_SUB ? A64_SUB : A64_ADD) | wide, d, r, cga_reg(x, b, CGA_T1, 1));
         break;
      case CG_MUL:
         r = cga_reg(x, a, CGA_T0, 1);
         PUT3(A64_MUL | wide, d, r, cga_reg(x, b, CGA_T1, 1));
         break;
      case CG_AND:
      case CG_OR:
      case CG_XOR:
         r    = cga_reg(x, a, CGA_T0, 1);
         mask = cga_is_const(x, b) ? a64_bitmask(cga_number(x, b), wide != 0) : A64_NOT_ONE;
         if (mask != A64_NOT_ONE)
            PUT2((ins->ins_op == CG_AND ? A64_AND_N : ins->ins_op == CG_OR ? A64_ORR_N : A64_EOR_N) | wide | mask, d, r);
         else
            PUT3((ins->ins_op == CG_AND ? A64_AND : ins->ins_op == CG_OR ? A64_ORR : A64_EOR) | wide, d, r, cga_reg(x, b, CGA_T1, 1));
         break;
      case CG_SHL:
      case CG_LSHR:
      case CG_ASHR:
         if (cga_is_const(x, b))
         {
            const uint32_t n = (uint32_t)cga_number(x, b) & (wide ? 63 : 31), width = wide ? 64 : 32;
            r = cga_reg(x, a, CGA_T0, 1);
            if (ins->ins_op == CG_SHL)
               PUT2(A64_UBFM | wide | top | ((width - n) & (width - 1)) << 16 | (width - 1 - n) << 10, d, r);
            else
               /* (and with that what is above a narrow one is gone) */
               PUT2((ins->ins_op == CG_ASHR ? A64_SBFM : A64_UBFM) | wide | top | n << 16 | (bits - 1) << 10, d, r);
            break;
         }
         r  = ins->ins_op == CG_SHL ? cga_reg(x, a, CGA_T0, 1) : cga_reg_whole(x, ins->ins_a, CGA_T0, ins->ins_op == CG_ASHR);
         op = ins->ins_op == CG_SHL ? A64_LSLV : ins->ins_op == CG_LSHR ? A64_LSRV : A64_ASRV;
         PUT3(op | wide, d, r, cga_reg(x, b, CGA_T1, 1));
         break;
      case CG_ROTL:
         r = cga_reg(x, a, CGA_T0, 1);
         if (cga_is_const(x, b))
         {
            const uint32_t n = (uint32_t)(0 - cga_number(x, b)) & (wide ? 63 : 31);
            PUT3(A64_EXTR | wide | top | n << 10, d, r, r);
            break;
         }
         PUT3(A64_SUB, CGA_T1, A64_ZERO, cga_reg(x, b, CGA_T1, 1));
         PUT3(A64_RORV | wide, d, r, CGA_T1);
         break;
      case CG_UMULH:
         r = cga_reg(x, a, CGA_T0, 1);
         PUT3(A64_UMULH, d, r, cga_reg(x, b, CGA_T1, 1));
         break;
      default: /* CG_UDIV, CG_SDIV */
         r = cga_reg_whole(x, ins->ins_a, CGA_T0, ins->ins_op == CG_SDIV);
         PUT3((ins->ins_op == CG_SDIV ? A64_SDIV : A64_UDIV) | wide, d, r, cga_reg_whole(x, ins->ins_b, CGA_T1, ins->ins_op == CG_SDIV));
         break;
   }
}

/* A float to a whole number, towards 0; 0x80... for what does not fit */
static void cga_float_whole(struct cga *x, int d, int a, uint32_t wide)
{
   const uint32_t top = (wide ? 0x43E0u : 0x41E0u) << 5;
   PUT2(A64_FCVTZS | wide, CGA_T0, a);
   a64_put(&x->buf, A64_MOVZ | A64_X | 3u << 21 | top | CGA_T1);
   PUT2(A64_FMOV_D_X, CGA_V2, CGA_T1);
   PUT3(A64_FCMP | A64_FD, 0, a, CGA_V2);
   PUT2(A64_ORR_N | wide | a64_bitmask(wide ? (uint64_t)1 << 63 : 0x80000000u, wide != 0), CGA_T1, A64_ZERO);
   PUT3(A64_CSEL | wide | (uint32_t)A64_MI << 12, d, CGA_T0, CGA_T1);
}

/* The highest bit of each part, as a number */
static void cga_signs(struct cga *x, int d, int a, int op)
{
   const uint32_t size = op == CG_SIGNS_16I8 ? 0 : op == CG_SIGNS_4F32 ? 2 : 3;
   uint32_t i;

   if (size == 3)
   {
      /* Both from where they are */
      PUT2(A64_FMOV_X_D, CGA_T0, a);
      PUT2((A64_V_UMOV | A64_VHALF) | A64_PART(3, 1), CGA_T1, a);
      PUT2(A64_UBFM | A64_X | 1u << 22 | 63u << 16 | 63u << 10, CGA_T0, CGA_T0);
      PUT2(A64_UBFM | A64_X | 1u << 22 | 63u << 16 | 63u << 10, CGA_T1, CGA_T1);
      PUT3(A64_ADD | 1u << 10, d, CGA_T0, CGA_T1);
      return;
   }
   /* 1, 2, 4... where one is set, and all of them added up */
   PUT2(A64_V_SSHR | ((8u << size) * 2 - ((8u << size) - 1)) << 16, CGA_V2, a);
   if (!size)
   {
      cga_mov_number(x, CGA_T0, ((uint64_t)0x80402010u << 32) | 0x08040201u);
      PUT2(A64_V_DUPR | A64_PART(3, 0), CGA_V1, CGA_T0);
   }
   else
   {
      cga_mov_number(x, CGA_T0, ((uint64_t)0x00080004u << 32) | 0x00020001u);
      PUT2(A64_FMOV_D_X, CGA_V1, CGA_T0);
      PUT2(0x2F10A400u, CGA_V1, CGA_V1);   /* (each as 32 bits) */
   }
   PUT3(A64_V_AND, CGA_V2, CGA_V2, CGA_V1);
   if (size)
   {
      PUT2(A64_VACROSS(0, 27) | A64_VSIZE(2), CGA_V2, CGA_V2);
      PUT2(A64_FMOV_W_S, d, CGA_V2);
      return;
   }
   for (i = 0; i < 3; i++)
      PUT3(A64_V_ADDP, CGA_V2, CGA_V2, CGA_V2);
   PUT2(A64_V_UMOV | A64_PART(1, 0), d, CGA_V2);
}

/* What instruction v gives, a whole number, to d */
static void cga_value(struct cga *x, uint32_t v, int d)
{
   const struct cg_ins *ins = &x->f->ins[v];
   const int type = ins->ins_type, from = ins->ins_op == CG_DATA ? CG_VOID : x->f->ins[ins->ins_a].ins_type;
   const uint32_t wide = cga_wide(type);
   uint32_t bits;
   unsigned int cond;
   int r;

   switch (ins->ins_op)
   {
      case CG_ZEXT:
         r = cga_reg(x, ins->ins_a, CGA_T0, 1);
         PUT2(A64_UBFM | (cga_bits(from) - 1) << 10, d, r);
         break;
      case CG_SEXT:
         r = cga_reg(x, ins->ins_a, CGA_T0, 1);
         PUT2(A64_SBFM | (wide ? A64_X | 1u << 22 : 0) | (cga_bits(from) - 1) << 10, d, r);
         break;
      case CG_TRUNC: /* to one bit: the others are other names */
         PUT2(A64_AND_N | a64_bitmask(1, 0), d, cga_reg(x, ins->ins_a, CGA_T0, 1));
         break;
      case CG_BSWAP:
         PUT2(type == CG_I16 ? A64_REV16 : type == CG_I32 ? A64_REV_W : A64_REV_X, d, cga_reg(x, ins->ins_a, CGA_T0, 1));
         break;
      case CG_CTLZ:
         bits = cga_bits(type);
         PUT2(A64_CLZ | (wide ? A64_X : 0), d, cga_reg_whole(x, ins->ins_a, CGA_T0, 0));
         if (bits < 32)
            PUT2(A64_SUB_N | (32 - bits) << 10, d, d);
         break;
      case CG_ICMP:
         cga_set(x, d, cga_compare(x, ins));
         break;
      case CG_VTEST:
         cga_set(x, d, cga_vtest(x, ins));
         break;
      case CG_FCMP:
         cond = cga_float_compare(x, ins);
         cga_set(x, d, cond);
         /* (these two are one thing or another) */
         if (ins->ins_aux == CG_F_ONE || ins->ins_aux == CG_F_UEQ)
            PUT3(A64_CSINC | (ins->ins_aux == CG_F_ONE ? (uint32_t)A64_LE : (uint32_t)A64_VC) << 12, d, d, A64_ZERO);
         break;
      case CG_SELECT:
         cond = cga_condition(x, ins->ins_a);
         r    = cga_reg(x, ins->ins_b, CGA_T0, 1);
         PUT3(A64_CSEL | wide | cond << 12, d, r, cga_reg(x, ins->ins_c, CGA_T1, 1));
         break;
      case CG_DATA:
         cga_number_after(x, ins->ins_c, ins->ins_count, ins->ins_aux);
         a64_put(&x->buf, A64_ADR | (uint32_t)d);
         if (x->is_far)
         {
            x->numbers[x->numbers_size - 1].num_far = 1;
            a64_put(&x->buf, A64_MOVZ | A64_X | CGA_T1);
            a64_put(&x->buf, A64_MOVK | A64_X | 1u << 21 | CGA_T1);
            PUT3(A64_ADD | A64_X, d, d, CGA_T1);
         }
         break;
      case CG_VPART:
         bits = (uint32_t)ins->ins_aux >> 4;
         r    = cga_vreg(x, ins->ins_a, CGA_V0);
         if (bits >= 2 && !(ins->ins_aux & 15))
            PUT2(bits == 3 ? A64_FMOV_X_D : A64_FMOV_W_S, d, r);
         else
            PUT2(A64_V_UMOV | (bits == 3 ? A64_VHALF : 0) | A64_PART(bits, ins->ins_aux & 15), d, r);
         break;
      case CG_V1:
         r = cga_vreg(x, ins->ins_a, CGA_V0);
         switch (ins->ins_aux)
         {
            case CG_BITS_F32_I32: PUT2(A64_FMOV_W_S, d, r); break;
            case CG_BITS_F64_I64: PUT2(A64_FMOV_X_D, d, r); break;
            case CG_F64_I32:      cga_float_whole(x, d, r, 0); break;
            case CG_F64_I64:      cga_float_whole(x, d, r, A64_X); break;
            case CG_SIGNS_16I8:
            case CG_SIGNS_4F32:
            case CG_SIGNS_2F64:   cga_signs(x, d, r, ins->ins_aux); break;
            default:              x->failed = 1; break;
         }
         break;
      default:
         if (x->val[v].val_with)
            cga_two_with(x, v, d);
         else
            cga_two(x, ins, d);
         break;
   }
}

/* -- vectors -------------------------------------------------------------- */

/* Those that are one instruction. around: of b and a */
struct cga_v2_row
{
   uint32_t v2_op;           /* 0: more than one */
   int      v2_around;
};

static const struct cga_v2_row cga_v2_rows[CG_V2_COUNT] =
{
   { A64_V3(0, 16), 0 }, { A64_V3(0, 16) | A64_VSIZE(1), 0 }, { A64_V3(0, 16) | A64_VSIZE(2), 0 }, { A64_V3(0, 16) | A64_VSIZE(3), 0 },
   { A64_V3(1, 16), 0 }, { A64_V3(1, 16) | A64_VSIZE(1), 0 }, { A64_V3(1, 16) | A64_VSIZE(2), 0 }, { A64_V3(1, 16) | A64_VSIZE(3), 0 },
   { A64_V3(0, 19) | A64_VSIZE(1), 0 }, { A64_V3(0, 19) | A64_VSIZE(2), 0 },                      /* CG_MUL_16 */
   { A64_V_AND, 0 }, { A64_V_BIC, 1 }, { A64_V_ORR, 0 }, { A64_V_EOR, 0 },
   { A64_V3(0, 1), 0 }, { A64_V3(0, 1) | A64_VSIZE(1), 0 }, { A64_V3(1, 1), 0 }, { A64_V3(1, 1) | A64_VSIZE(1), 0 }, /* CG_ADDS_S8 */
   { A64_V3(0, 5), 0 }, { A64_V3(0, 5) | A64_VSIZE(1), 0 }, { A64_V3(1, 5), 0 }, { A64_V3(1, 5) | A64_VSIZE(1), 0 },
   { A64_V3(1, 17), 0 }, { A64_V3(1, 17) | A64_VSIZE(1), 0 }, { A64_V3(1, 17) | A64_VSIZE(2), 0 }, { A64_V3(1, 17) | A64_VSIZE(3), 0 },
   { A64_V3(0, 6), 0 }, { A64_V3(0, 6) | A64_VSIZE(1), 0 }, { A64_V3(0, 6) | A64_VSIZE(2), 0 }, { A64_V3(0, 6) | A64_VSIZE(3), 0 },
   { A64_V3(0, 13), 0 }, { A64_V3(0, 13) | A64_VSIZE(1), 0 }, { A64_V3(0, 13) | A64_VSIZE(2), 0 },  /* CG_MIN_S8 */
   { A64_V3(1, 13), 0 }, { A64_V3(1, 13) | A64_VSIZE(1), 0 }, { A64_V3(1, 13) | A64_VSIZE(2), 0 },
   { A64_V3(0, 12), 0 }, { A64_V3(0, 12) | A64_VSIZE(1), 0 }, { A64_V3(0, 12) | A64_VSIZE(2), 0 },
   { A64_V3(1, 12), 0 }, { A64_V3(1, 12) | A64_VSIZE(1), 0 }, { A64_V3(1, 12) | A64_VSIZE(2), 0 },
   { 0, 0 }, { 0, 0 },                                                                          /* CG_BYTES, CG_WORDS */
   { 0, 0 }, { 0, 0 }, { 0, 0 },                                                                /* CG_SHL_32 */
   { 0, 0 },                                                                                    /* CG_JOIN_V256 */
   { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 },                                            /* CG_PACKS_S16 */
   { A64_V3(1, 2), 0 }, { A64_V3(1, 2) | A64_VSIZE(1), 0 },
   { A64_V3(0, 26), 0 }, { A64_V3(0, 26) | A64_VSIZE(2), 0 }, { A64_V3(1, 27), 0 }, { A64_V3(1, 31), 0 }, /* CG_FADD_4F32 */
   { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 },                                                      /* CG_FADD_4F64 */
   { A64_V3(0, 26) | A64_VSIZE(1), 0 }, { A64_V3(0, 26) | A64_VSIZE(3), 0 }, { A64_V3(1, 27) | A64_VSIZE(1), 0 }, { A64_V3(1, 31) | A64_VSIZE(1), 0 },
   { A64_FADD, 0 }, { A64_FSUB, 0 }, { A64_FMUL, 0 }, { A64_FDIV, 0 },
   { A64_FADD | A64_FD, 0 }, { A64_FSUB | A64_FD, 0 }, { A64_FMUL | A64_FD, 0 }, { A64_FDIV | A64_FD, 0 },
   { 0, 0 },                                                                                    /* CG_FMIN_2F64 */
   { A64_V3(1, 28) | A64_VSIZE(2), 0 }, { A64_V3(1, 28), 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 }, /* CG_OGT_4F32 */
   { 0, 0 }, { 0, 0 }, { A64_V3(0, 28), 0 }, { 0, 0 },
   { A64_V3(1, 28) | A64_VSIZE(2), 1 }, { A64_V3(1, 28), 1 }, { 0, 0 }, { 0, 0 }                /* CG_OLT_4F32 */
};

/* The comparisons of floats that are more than one: x or y, and maybe the
 * other way around. An x is a number of cga_v2_rows; of a with itself: +128 */
static void cga_float_pairs(struct cga *x, int op, int d, int a, int b)
{
   const uint32_t gt = A64_V3(1, 28) | A64_VSIZE(2), ge = A64_V3(1, 28), eq = A64_V3(0, 28);
   int around = 1;

   switch (op)
   {
      case CG_ULT_4F32: PUT3(ge, CGA_V2, a, b); break;
      case CG_ULE_4F32: PUT3(gt, CGA_V2, a, b); break;
      case CG_UGT_4F32: PUT3(ge, CGA_V2, b, a); break;
      case CG_UGE_4F32: PUT3(gt, CGA_V2, b, a); break;
      case CG_UNE_4F32: PUT3(eq, CGA_V2, a, b); break;
      case CG_UNO_4F32:
      case CG_ORD_4F32:
         around = op == CG_UNO_4F32;
         PUT3(eq, CGA_V2, a, a);
         if (a != b)
         {
            PUT3(eq, CGA_V1, b, b);
            PUT3(A64_V_AND, CGA_V2, CGA_V2, CGA_V1);
         }
         break;
      default: /* CG_ONE_4F32, CG_UEQ_4F32 */
         around = op == CG_UEQ_4F32;
         PUT3(gt, CGA_V2, a, b);
         PUT3(gt, CGA_V1, b, a);
         PUT3(A64_V_ORR, CGA_V2, CGA_V2, CGA_V1);
         break;
   }
   if (around)
      PUT2(A64_V_NOT, d, CGA_V2);
   else
      cga_vmov(x, d, CGA_V2);
}

/* The same number in each 32 bits, 8 bits at the lowest of them: MOVI */
static void cga_each(struct cga *x, int to, uint32_t byte)
{
   PUT2(A64_V_MOVI | (byte >> 5) << 16, to, byte & 31);
}

/* a op b. a can be in V29 and b in V30 */
static void cga_v2(struct cga *x, const struct cg_ins *ins, int d)
{
   const int op = ins->ins_aux, a = cga_vreg(x, ins->ins_a, CGA_V0), b = cga_vreg(x, ins->ins_b, CGA_V1);
   const struct cga_v2_row *row;

   if (op >= CG_V2_COUNT || ins->ins_type == CG_V256)
   {
      x->failed = 1;
      return;
   }
   row = &cga_v2_rows[op];
   if (row->v2_op)
   {
      PUT3(row->v2_op, d, row->v2_around ? b : a, row->v2_around ? a : b);
      return;
   }
   switch (op)
   {
      case CG_BYTES:
         /* (0 is what a table gives for what is not in it) */
         PUT2(A64_V_MOVI | 14u << 12 | 4u << 16, CGA_V2, 15);
         PUT3(A64_V_AND, CGA_V2, b, CGA_V2);
         PUT3(A64_V_TBL, d, a, CGA_V2);
         break;
      case CG_WORDS:
         /* 4 times each of them in each of its bytes, and 0 to 3 */
         cga_each(x, CGA_V2, 3);
         PUT3(A64_V_AND, CGA_V2, b, CGA_V2);
         PUT2(A64_V_SHL | (32u + 2) << 16, CGA_V2, CGA_V2);
         PUT3(A64_V_TRN1, CGA_V2, CGA_V2, CGA_V2);
         PUT3(A64_V_TRN1 | A64_VSIZE(1), CGA_V2, CGA_V2, CGA_V2);
         cga_mov_number(x, CGA_T0, 0x03020100u);
         PUT2(A64_V_DUPR | A64_PART(2, 0), CGA_V1, CGA_T0);
         PUT3(A64_V_ORR, CGA_V2, CGA_V2, CGA_V1);
         PUT3(A64_V_TBL, d, a, CGA_V2);
         break;
      case CG_SHL_32:
      case CG_LSHR_32:
      case CG_ASHR_32:
         /* (of the number only the lowest 8 bits count there) */
         cga_each(x, CGA_V2, 32);
         PUT3(A64_V3(1, 13) | A64_VSIZE(2), CGA_V2, b, CGA_V2);
         if (op != CG_SHL_32)
            PUT2(A64_V2(1, 11) | A64_VSIZE(2), CGA_V2, CGA_V2);
         PUT3(A64_V3(op != CG_ASHR_32, 8) | A64_VSIZE(2), d, a, CGA_V2);
         break;
      case CG_PACKS_S16:
      case CG_PACKUS_S16:
      case CG_PACKS_S32:
      case CG_PACKUS_S32:
      {
         const uint32_t size   = A64_VSIZE(op == CG_PACKS_S32 || op == CG_PACKUS_S32);
         const uint32_t narrow = (op == CG_PACKS_S16 || op == CG_PACKS_S32 ? A64_V2(0, 20) : A64_V2(1, 18)) | size;
         PUT2(narrow & ~A64_VHALF, CGA_V2, a);
         PUT2(narrow, CGA_V2, b);
         cga_vmov(x, d, CGA_V2);
         break;
      }
      case CG_MADD_S16:
         PUT3(A64_V_SMULL | A64_VSIZE(1), CGA_V2, a, b);
         PUT3(A64_V_SMULL | A64_VHALF | A64_VSIZE(1), CGA_V1, a, b);
         PUT3(A64_V_ADDP | A64_VSIZE(2), d, CGA_V2, CGA_V1);
         break;
      case CG_FMIN_2F64:
         PUT3(A64_V3(1, 28) | A64_VSIZE(3), CGA_V2, b, a);
         PUT3(A64_V_BSL, CGA_V2, a, b);
         cga_vmov(x, d, CGA_V2);
         break;
      default:
         if (op >= CG_OGT_4F32)
            cga_float_pairs(x, op, d, a, b);
         else
            x->failed = 1;
         break;
   }
}

/* Those of CG_V1 that are one instruction, 0: more, or not of vectors */
static const uint32_t cga_v1_rows[CG_V1_COUNT] =
{
   A64_FCVT_D, A64_FCVT_S, 0, 0,
   A64_V2(0, 29), 0,
   A64_FSQRT, A64_FSQRT | A64_FD, A64_V2(1, 31) | A64_VSIZE(2),
   0, 0,
   A64_V2(0, 24), A64_V2(0, 25), A64_V2(0, 24) | A64_VSIZE(2), A64_V2(0, 25) | A64_VSIZE(2),
   A64_FRINTN | A64_FD, A64_FRINTM | A64_FD, A64_FRINTP | A64_FD, A64_FRINTZ | A64_FD, 0,
   A64_V_SXTL | 8u << 16, A64_V_SXTL | 16u << 16, A64_V_SXTL | 32u << 16,
   0x0E617800u, 0x0E616800u, /* FCVTL, FCVTN */
   0, 0,
   0, 0, 0, 0,
   0, 0, 0,
   0, 0, 0
};

static void cga_v1(struct cga *x, const struct cg_ins *ins, int d)
{
   const int op = ins->ins_aux;
   int a;

   if (op == CG_BITS_I32_F32 || op == CG_BITS_I64_F64 || op == CG_I64_F64)
   {
      PUT2(op == CG_BITS_I32_F32 ? A64_FMOV_S_W : op == CG_BITS_I64_F64 ? A64_FMOV_D_X : A64_SCVTF, d, cga_reg(x, ins->ins_a, CGA_T0, 1));
      return;
   }
   a = cga_vreg(x, ins->ins_a, CGA_V0);
   if (op == CG_4F32_4I32)
   {
      /* What is less than 2 to the 31 as it is, the rest 0x80000000 */
      PUT2(A64_V_MOVI | 6u << 12 | (0x4Fu >> 5) << 16, CGA_V2, 0x4F & 31);
      PUT3(A64_V3(1, 28) | A64_VSIZE(2), CGA_V2, CGA_V2, a);
      PUT2(A64_V2(0, 27) | A64_VSIZE(2), CGA_V1, a);
      PUT2(A64_V_MOVI | 6u << 12 | (0x80u >> 5) << 16, CGA_V0, 0);
      PUT3(A64_V_BSL, CGA_V2, CGA_V1, CGA_V0);
      cga_vmov(x, d, CGA_V2);
   }
   else if (op == CG_NEAR_INV_4F32 || op == CG_NEAR_INV_SQRT_4F32)
   {
      /* 8 bits of it there are at once, and with one step 16 */
      PUT2(A64_V2(op == CG_NEAR_INV_SQRT_4F32, 29) | A64_VSIZE(2), CGA_V2, a);
      if (op == CG_NEAR_INV_4F32)
         PUT3(A64_V3(0, 31), CGA_V1, a, CGA_V2);
      else
      {
         PUT3(A64_V3(1, 27), CGA_V1, a, CGA_V2);
         PUT3(A64_V3(0, 31) | A64_VSIZE(2), CGA_V1, CGA_V1, CGA_V2);
      }
      PUT3(A64_V3(1, 27), d, CGA_V2, CGA_V1);
   }
   else if (op < CG_V1_COUNT && cga_v1_rows[op])
      PUT2(cga_v1_rows[op], d, a);
   else
      x->failed = 1;
}

static void cga_vshift(struct cga *x, const struct cg_ins *ins, int d)
{
   static const uint8_t bits[] = { 16, 16, 16, 32, 32, 32, 64, 64 };
   const int op     = ins->ins_aux, a = cga_vreg(x, ins->ins_a, CGA_V0);
   const uint32_t n = ins->ins_b;

   if (!n)
      cga_vmov(x, d, a);
   else if (op >= CG_LSHR_BYTES)
   {
      PUT2(A64_V_ZERO, CGA_V2, 0);
      if (op == CG_LSHR_BYTES)
         PUT3(A64_V_EXT | (n & 15) << 11, d, a, CGA_V2);
      else
         PUT3(A64_V_EXT | ((16 - n) & 15) << 11, d, CGA_V2, a);
   }
   else if (op == CG_SHL_16_ALL || op == CG_SHL_32_ALL || op == CG_SHL_64_ALL)
      PUT2(A64_V_SHL | (bits[op] + n) << 16, d, a);
   else
      PUT2((op == CG_ASHR_16_ALL || op == CG_ASHR_32_ALL ? A64_V_SSHR : A64_V_USHR) | (2u * bits[op] - n) << 16, d, a);
}

/* Bytes as they are numbered in from, or whatever where that is CG_ANY. with_0:
 * all of the second 16 are 0 */
static int cga_like(const uint8_t *from, const uint8_t *are, int with_0)
{
   int i;
   for (i = 0; i < 16; i++)
      if (from[i] != CG_ANY && from[i] != are[i] && !(with_0 && from[i] == CG_ZERO && are[i] >= 16))
         return 0;
   return 1;
}

/* Every byte from one of a's or b's: in one instruction, or not at all */
static int cga_vshuf_once(struct cga *x, const uint8_t *from, int d, int a, int b, int with_0)
{
   static const uint32_t ops[] = { A64_V_ZIP1, A64_V_ZIP2, A64_V_UZP1, A64_V_UZP2, A64_V_TRN1, A64_V_TRN2 };
   uint8_t is[16];
   uint32_t i, k, n = 0, m = 0, size, first, op = 0;

   for (i = 0; i < 16 && (from[i] == CG_ANY || from[i] == CG_ZERO); i++)
      ;
   first = i == 16 ? 0 : (from[i] - i) & 31;
   /* What there is of either, one after the other from somewhere on */
   for (k = 0; k < 2 && !op; k++)
   {
      if (k && first >= 16)
         break;
      for (i = 0; i < 16; i++)
         is[i] = (uint8_t)(k ? (first + i) & 15 : (first + i) & 31);
      if (!cga_like(from, is, with_0))
         continue;
      n  = first & 16;
      m  = k ? 0 : n ^ 16;
      op = A64_V_EXT | (first & 15) << 11;
      if (!(first & 15))
      {
         cga_vmov(x, d, n ? b : a);
         return 1;
      }
   }
   for (size = 0; size < 4 && !op; size++)
   {
      /* One of them everywhere */
      const uint32_t mask = (1u << size) - 1, count = 16u >> size;
      first = 32;
      for (i = 0; i < 16 && first == 32; i++)
         if (from[i] != CG_ANY)
            first = (uint32_t)(from[i] - (i & mask)) & 0xFF;
      if (first < 32 && !(first & mask))
      {
         for (i = 0; i < 16; i++)
            is[i] = (uint8_t)(first + (i & mask));
         if (cga_like(from, is, 0))
         {
            PUT2(A64_V_DUP | A64_PART(size, (first & 15) >> size), d, first & 16 ? b : a);
            return 1;
         }
      }
      /* One by one from the lower or the upper half of both, every second,
       * or in pairs; of a and b, b and a, or one of them twice */
      for (k = 0; k < 24; k++)
      {
         const uint32_t what = k % 6, who = k / 6, odd = what & 1;
         n = who & 1 ? 16 : 0;
         m = who == 0 || who == 3 ? 16 : 0;
         for (i = 0; i < 16; i++)
         {
            const uint32_t at   = i >> size;
            const uint32_t part = what < 2 ? at / 2 + odd * count / 2 : what < 4 ? (at * 2 + odd) % count : (at & ~1u) + odd;
            is[i] = (uint8_t)(((what & ~1u) == 2 ? at >= count / 2 : (at & 1) != 0) ? m : n);
            is[i] = (uint8_t)(is[i] + (part << size) + (i & mask));
         }
         if (cga_like(from, is, with_0))
         {
            op = ops[what] | A64_VSIZE(size);
            break;
         }
      }
   }
   if (!op)
      return 0;
   if (with_0)
      PUT2(A64_V_ZERO, b, 0);
   PUT3(op, d, n ? b : a, m ? b : a);
   return 1;
}

/* Every byte from one of a's or b's, or 0 */
static void cga_vshuf(struct cga *x, const struct cg_ins *ins, int d)
{
   const int a = cga_vreg(x, ins->ins_a, CGA_V0), b = ins->ins_b == CG_NO ? a : cga_vreg(x, ins->ins_b, CGA_V1);
   uint8_t from[16], is[16];
   uint32_t i, k, size, zeros = 0, whose = 0;

   for (i = 0; i < 16; i++)
   {
      from[i] = (uint8_t)(x->f->lists[ins->ins_c + i / 4] >> i % 4 * 8);
      zeros  += from[i] == CG_ZERO;
      whose  |= from[i] < 32 ? from[i] < 16 ? 1u : 2u : 0;
   }
   if (!zeros && cga_vshuf_once(x, from, d, a, b, 0))
      return;
   if (whose == 1 && zeros && cga_vshuf_once(x, from, d, a, CGA_V2, 1))
      return;
   /* Turned around within 16, 32 or 64 bits, or all of it */
   for (k = 1; k < 16; k = k * 2 + 1)
      for (size = 0; 1u << size < k + 1 && size < 3; size++)
      {
         for (i = 0; i < 16; i++)
            is[i] = (uint8_t)(i ^ (k & ~((1u << size) - 1)));
         if (!cga_like(from, is, 0))
            continue;
         PUT2((k == 1 ? A64_V2(0, 1) : k == 3 ? A64_V2(1, 0) : A64_V2(0, 0)) | A64_VSIZE(size), k == 15 ? CGA_V2 : d, a);
         if (k == 15)
            PUT3(A64_V_EXT | 8u << 11, d, CGA_V2, CGA_V2);
         return;
      }

   /* (what is not in the table is 0) */
   cga_vload(x, CGA_V2, ins->ins_c, 4);
   if (whose == 1)
      PUT3(A64_V_TBL, d, a, CGA_V2);
   else
   {
      cga_vmov(x, CGA_V0, a);
      cga_vmov(x, CGA_V1, b);
      PUT3(A64_V_TBL | 1u << 13, d, CGA_V0, CGA_V2);
   }
}

/* c ? a : b, for each bit */
static void cga_choose(struct cga *x, int d, int c, int a, int b)
{
   if (d == b)
      PUT3(A64_V_BIT, d, a, c);
   else if (d == a)
      PUT3(A64_V_BIF, d, b, c);
   else
   {
      cga_vmov(x, d, c);
      PUT3(A64_V_BSL, d, a, b);
   }
}

/* What instruction v gives, a vector or a float, to d */
static void cga_vector(struct cga *x, uint32_t v, int d)
{
   const struct cg_ins *ins = &x->f->ins[v];
   int a, b, c;
   unsigned int cond;
   uint32_t size;

   switch (ins->ins_op)
   {
      case CG_V1:     cga_v1(x, ins, d); break;
      case CG_V2:     cga_v2(x, ins, d); break;
      case CG_VSHIFT: cga_vshift(x, ins, d); break;
      case CG_VSHUF:  cga_vshuf(x, ins, d); break;
      case CG_VINSERT:
         cga_vmov(x, d, cga_vreg(x, ins->ins_a, d));
         PUT2(A64_V_INSR | A64_PART((uint32_t)ins->ins_aux >> 4, ins->ins_aux & 15), d, cga_reg(x, ins->ins_b, CGA_T0, 1));
         break;
      case CG_FMA:
         a = cga_vreg(x, ins->ins_a, CGA_V0);
         b = cga_vreg(x, ins->ins_b, CGA_V1);
         c = cga_vreg(x, ins->ins_c, CGA_V2);
         size = A64_VSIZE(!ins->ins_aux);
         if (!ins->ins_aux && ins->ins_type != CG_V128)
         {
            PUT3(A64_FMADD | A64_FD | (uint32_t)c << 10, d, a, b);
            break;
         }
         if (d == a || d == b)
         {
            cga_vmov(x, CGA_V2, c);
            PUT3(A64_V3(0, 25) | size, CGA_V2, a, b);
            cga_vmov(x, d, CGA_V2);
            break;
         }
         cga_vmov(x, d, c);
         PUT3(A64_V3(0, 25) | size, d, a, b);
         break;
      case CG_VBLEND:
         c = cga_vreg(x, ins->ins_a, CGA_V0);
         if (ins->ins_aux)
         {
            PUT2(A64_V_SSHR | 9u << 16, CGA_V0, c);
            c = CGA_V0;
         }
         a = cga_vreg(x, ins->ins_b, CGA_V1);
         cga_choose(x, d, c, a, cga_vreg(x, ins->ins_c, CGA_V2));
         break;
      case CG_SELECT:
         cond = cga_condition(x, ins->ins_a);
         if (ins->ins_type != CG_V128)
         {
            a = cga_vreg(x, ins->ins_b, CGA_V0);
            PUT3(A64_FCSEL | A64_FD | cond << 12, d, a, cga_vreg(x, ins->ins_c, CGA_V1));
            break;
         }
         PUT3(A64_CSINV | A64_X | (cond ^ 1) << 12, CGA_T0, A64_ZERO, A64_ZERO);
         PUT2(A64_V_DUPR | A64_PART(3, 0), CGA_V0, CGA_T0);
         a = cga_vreg(x, ins->ins_b, CGA_V1);
         cga_choose(x, d, CGA_V0, a, cga_vreg(x, ins->ins_c, CGA_V2));
         break;
      default:
         x->failed = 1;
         break;
   }
}

/* -- memory, calls and ways ------------------------------------------------ */

/* r from or to where instruction ins says. how: as at bit 22 */
static void cga_memory(struct cga *x, const struct cg_ins *ins, int r, uint32_t how)
{
   const int in_v = cga_is_v(ins->ins_type);
   const unsigned int size = cga_size(ins->ins_type);
   const uint32_t op = (size & 3) << 30 | (in_v ? A64_AT_VECTOR : 0) | (how | (size == 4 ? 2u : 0)) << 22;
   struct cga_address adr;
   int base, index;

   cga_address(x, ins->ins_a, size, &adr);
   if (adr.adr_index != CG_NO)
   {
      base = cga_reg(x, adr.adr_base, CGA_T0, 0);
      if (base == CGA_T0 && x->val[adr.adr_index].val_at >= CGA_SLOTS && r == CGA_T1)
      {
         /* Both are on the stack, and what is stored was too: they are added
          * up, and that is read again */
         index = cga_reg(x, adr.adr_index, CGA_T1, 0);
         PUT3(A64_ADD | A64_X | (adr.adr_scaled ? size << 10 : 0), base, base, index);
         PUT2(op | A64_AT_NUMBER, cga_reg(x, ins->ins_b, CGA_T1, 1), base);
         return;
      }
      index = cga_reg(x, adr.adr_index, r == CGA_T1 && base != CGA_T0 ? CGA_T0 : CGA_T1, 0);
      PUT3(op | A64_AT_INDEX | (adr.adr_scaled ? 1u << 12 : 0), r, base, index);
      return;
   }
   base = cga_reg(x, adr.adr_base, r == CGA_T0 ? CGA_T1 : CGA_T0, 0);
   if (adr.adr_disp >= 0 && !(adr.adr_disp & (((int64_t)1 << size) - 1)))
      PUT2(op | A64_AT_NUMBER | (uint32_t)(adr.adr_disp >> size) << 10, r, base);
   else
      PUT2(op | A64_AT_NEAR | ((uint32_t)adr.adr_disp & 511) << 12, r, base);
}

static void cga_atomic_or(struct cga *x, const struct cg_ins *ins)
{
   const uint32_t b = cga_name(x, ins->ins_b), size = (uint32_t)cga_size(ins->ins_type) << 30, wide = cga_wide(ins->ins_type);
   const uint32_t mask = cga_is_const(x, b) ? a64_bitmask(cga_number(x, b), wide != 0) : A64_NOT_ONE;
   const int a = cga_reg(x, ins->ins_a, CGA_T1, 0), with = mask != A64_NOT_ONE ? 0 : cga_reg(x, b, 14, 1);

   PUT2(A64_LDAXR | size, CGA_T0, a);
   if (mask != A64_NOT_ONE)
      PUT2(A64_ORR_N | wide | mask, CGA_T0, CGA_T0);
   else
      PUT3(A64_ORR | wide, CGA_T0, CGA_T0, with);
   PUT3(A64_STLXR | size, CGA_T0, a, 15);
   a64_put(&x->buf, A64_CBNZ | (0x7FFFFu & (uint32_t)-3) << 5 | 15);
}

static void cga_jump(struct cga *x, uint32_t op, int is_long, uint32_t block, uint32_t from)
{
   struct cga_fixup *fix = &x->fixups[x->fixups_size++];
   if (x->is_far && !is_long)
   {
      /* Over one that reaches further, or not */
      a64_put(&x->buf, (op ^ 1) | 2u << 5);
      op      = A64_B;
      is_long = 1;
   }
   fix->fix_at    = (uint32_t)x->buf.a64_size;
   fix->fix_block = block;
   fix->fix_from  = from;
   fix->fix_long  = is_long;
   a64_put(&x->buf, op);
}

static void cga_call(struct cga *x, uint32_t v)
{
   const struct cg_ins *ins = &x->f->ins[v];
   const int tail = ins->ins_flags & CG_TAIL, over = tail ? 15 : CGA_LINK;
   uint32_t i;

   x->moves_size = 0;
   for (i = 0; i < ins->ins_count; i++)
   {
      const uint32_t u = x->f->lists[ins->ins_c + i];
      const int type   = x->f->ins[u].ins_type;
      cga_move_add(x, cga_is_v(type) ? CGA_V + (int32_t)i : cga_arg(ins->ins_aux, i), u, type);
   }
   if (ins->ins_a == CG_NO)
      cga_move_add(x, over, ins->ins_b, CG_I64);
   cga_moves(x);
   if (tail)
      cga_frame(x, 1);
   if (ins->ins_a == CG_NO)
      PUT2(tail ? A64_BR : A64_BLR, 0, over);
   else
   {
      struct cg_reloc *reloc = &x->f->relocs[x->f->relocs_size++];
      reloc->reloc_at     = (uint32_t)x->buf.a64_size;
      reloc->reloc_symbol = ins->ins_a;
      reloc->reloc_whole  = 0;
      a64_put(&x->buf, tail ? A64_B : A64_BL);
   }
   if (!tail && (x->val[v].val_flags & CGA_NEED))
   {
      struct cga_move move;
      move.move_to    = x->val[v].val_at;
      move.move_from  = cga_is_v(ins->ins_type) ? CGA_V : 0;
      move.move_const = 0;
      move.move_type  = ins->ins_type;
      if (move.move_to != move.move_from)
         cga_move_one(x, &move);
   }
}

static void cga_emit(struct cga *x)
{
   struct cg_function *f = x->f;
   uint32_t b, v, i;

   cga_frame(x, 0);
   x->moves_size = 0;
   for (v = 0; v < f->blocks[0].block_end; v++)
      if (f->ins[v].ins_op == CG_ARG && (x->val[v].val_flags & CGA_NEED))
      {
         struct cga_move *move = &x->moves[x->moves_size];
         move->move_to    = x->val[v].val_at;
         move->move_from  = cga_arg(f->convention, f->ins[v].ins_a);
         move->move_const = 0;
         move->move_type  = CG_I64;
         if (move->move_to != move->move_from)
            x->moves_size++;
      }
   cga_moves(x);

   for (b = 0; b < f->blocks_size && !x->failed; b++)
   {
      while (x->loops[b] && (x->buf.a64_size & 15))
         a64_put(&x->buf, A64_NOP);
      x->starts[b] = (uint32_t)x->buf.a64_size;
      for (v = f->blocks[b].block_first; v < f->blocks[b].block_end && !x->failed; v++)
      {
         const struct cg_ins *ins     = &f->ins[v];
         const struct cga_value *val  = &x->val[v];
         const int need  = (int)(val->val_flags & CGA_NEED), in_v = cga_is_v(ins->ins_type);
         const int to    = need && val->val_at >= 0 && val->val_at < CGA_SLOTS ? val->val_at - (in_v ? CGA_V : 0) : in_v ? CGA_V2 : CGA_T0;
         unsigned int cond;
         int r;

         if (!cga_works(x, v))
            continue;
         x->now = v * 2;
         switch (ins->ins_op)
         {
            case CG_CONST:
            case CG_VCONST:
            case CG_ARG:
            case CG_PHI:
               break;
            case CG_LOAD:
               /* (1: 0 above it; 2 its sign, up to 64 bits) */
               cga_memory(x, ins, to, (val->val_flags & CGA_SIGNED) && ins->ins_type != CG_I64 ? 2 : 1);
               if (need && val->val_at >= CGA_SLOTS)
                  cga_slot(x, 0, ins->ins_type, to, val->val_at);
               break;
            case CG_STORE:
               r = in_v ? cga_vreg(x, ins->ins_b, CGA_V0) : cga_reg(x, ins->ins_b, CGA_T1, 1);
               cga_memory(x, ins, r, 0);
               break;
            case CG_ATOMIC_OR:
               cga_atomic_or(x, ins);
               break;
            case CG_FENCE:
               a64_put(&x->buf, A64_DMB);
               break;
            case CG_CALL:
               cga_call(x, v);
               break;
            case CG_BR:
               if (cga_edge(x, b, ins->ins_a))
                  cga_moves(x);
               if (ins->ins_a != b + 1)
                  cga_jump(x, A64_B, 1, ins->ins_a, CG_NO);
               break;
            case CG_CONDBR:
               cond = cga_condition(x, ins->ins_a);
               if (ins->ins_b == b + 1 && !cga_edge(x, b, ins->ins_b))
               {
                  cga_jump(x, A64_B_IF | (cond ^ 1), 0, ins->ins_c, cga_edge(x, b, ins->ins_c) ? b : CG_NO);
                  break;
               }
               cga_jump(x, A64_B_IF | cond, 0, ins->ins_b, cga_edge(x, b, ins->ins_b) ? b : CG_NO);
               if (cga_edge(x, b, ins->ins_c))
                  cga_moves(x);
               if (ins->ins_c != b + 1)
                  cga_jump(x, A64_B, 1, ins->ins_c, CG_NO);
               break;
            case CG_RET:
               if (ins->ins_a != CG_NO)
                  cga_mov(x, 0, cga_reg(x, ins->ins_a, 0, 1));
               cga_frame(x, 1);
               a64_put(&x->buf, A64_RET);
               break;
            default:
               if (val->val_name != v)
                  break;
               if (in_v)
                  cga_vector(x, v, to);
               else
                  cga_value(x, v, to);
               if (val->val_at >= CGA_SLOTS)
                  cga_slot(x, 0, ins->ins_type, to, val->val_at);
               break;
         }
      }
   }

   /* Moves on the way of a jump that is not always taken come after it all */
   for (i = 0; i < x->fixups_size && !x->failed; i++)
   {
      const struct cga_fixup fix = x->fixups[i];
      uint32_t to = x->starts[fix.fix_block];
      if (fix.fix_from != CG_NO)
      {
         const uint32_t back = to;
         to = (uint32_t)x->buf.a64_size;
         cga_edge(x, fix.fix_from, fix.fix_block);
         cga_moves(x);
         a64_put(&x->buf, A64_B | (((back - (uint32_t)x->buf.a64_size) >> 2) & 0x3FFFFFF));
      }
      to = (to - fix.fix_at) >> 2;
      a64_more(&x->buf, fix.fix_at, fix.fix_long ? to & 0x3FFFFFF : (to & 0x7FFFF) << 5);
   }
}

/* The numbers instructions are to find after the code, each once */
static void cga_numbers(struct cga *x)
{
   uint32_t i, k, w;

   if (!x->numbers_size)
      return;
   while (x->buf.a64_size & 15)
      a64_put(&x->buf, 0);
   for (i = 0; i < x->numbers_size; i++)
   {
      struct cga_number_at *num = &x->numbers[i];
      const uint32_t *words = x->f->lists + num->num_list;
      uint32_t far_away;
      for (k = 0; k < i; k++)
         if (x->numbers[k].num_words == num->num_words && x->numbers[k].num_symbols == num->num_symbols
               && !memcmp(x->f->lists + x->numbers[k].num_list, words, num->num_words * sizeof(*words)))
            break;
      if (k < i)
         num->num_place = x->numbers[k].num_place;
      else
      {
         while (num->num_symbols && (x->buf.a64_size & 7))
            a64_put(&x->buf, 0);
         num->num_place = (uint32_t)x->buf.a64_size;
         for (w = 0; w < num->num_words; w++)
         {
            if (num->num_symbols && !(w & 1))
            {
               struct cg_reloc *reloc = &x->f->relocs[x->f->relocs_size++];
               reloc->reloc_at     = (uint32_t)x->buf.a64_size;
               reloc->reloc_symbol = words[w];
               reloc->reloc_whole  = 1;
            }
            a64_put(&x->buf, num->num_symbols ? 0 : words[w]);
         }
      }
      far_away = num->num_place - num->num_at;
      if (num->num_far)
      {
         a64_more(&x->buf, num->num_at + 4, (far_away & 0xFFFF) << 5);
         a64_more(&x->buf, num->num_at + 8, (far_away >> 16) << 5);
      }
      /* (an ADR has them in two places, a load counts by 4 bytes) */
      else if (num->num_at + 4 <= x->buf.a64_room && (x->buf.a64_code[num->num_at + 3] & 0x9F) == 0x10)
         a64_more(&x->buf, num->num_at, (far_away & 3) << 29 | (far_away >> 2) << 5);
      else
         a64_more(&x->buf, num->num_at, (far_away >> 2) << 5);
   }
}

static void *cga_room(uint8_t **at, size_t size)
{
   void *p = *at;
   *at += (size + 15) & ~(size_t)15;
   return p;
}

size_t cg_a64_compile(struct cg_function *f, uint8_t *code, size_t room)
{
   size_t n = f->ins_size, blocks = f->blocks_size, need, most = 0, symbols = 0, phis = 0, i;
   uint32_t kept;
   struct cga x;
   uint8_t *at;

   if (f->failed || !n || n > 0x1000000 || !blocks || blocks > n)
      return 0;
   if ((!f->checked && !cg_check(f)) || !cg_order(f))
      return 0;
   n      = f->ins_size;
   blocks = f->blocks_size;
   for (i = 0; i < n; i++)
   {
      if (f->ins[i].ins_op == CG_DATA)
         symbols += f->ins[i].ins_aux ? f->ins[i].ins_count / 2 : 0;
      else if (f->ins[i].ins_count > most)
         most = f->ins[i].ins_count;
      if (f->ins[i].ins_op == CG_PHI)
         phis += f->ins[i].ins_count;
   }
   if (most < n)
      most = n;

   need = n * (sizeof(struct cga_value) + sizeof(uint32_t) * 2 + sizeof(struct cga_clobber))
      + n * 3 * (sizeof(struct cga_copy) + sizeof(uint32_t))
      + (blocks + 2) * (sizeof(uint32_t) * 5 + 1 + sizeof(struct cga_fixup) * 2)
      + (most + 2) * sizeof(struct cga_move) + (n * 3 + phis * 2) * sizeof(struct cga_number_at) + 16 * 20;
   if (need > f->work_room)
   {
      void *more = realloc(f->work, need * 2);
      if (!more)
         return 0;
      f->work      = more;
      f->work_room = need * 2;
   }
   if (f->relocs_room < n + symbols)
   {
      void *more = realloc(f->relocs, (n + symbols) * 2 * sizeof(*f->relocs));
      if (!more)
         return 0;
      f->relocs      = (struct cg_reloc*)more;
      f->relocs_room = (uint32_t)(n + symbols) * 2;
   }
   f->relocs_size = 0;

   memset(&x, 0, sizeof(x));
   x.f            = f;
   x.buf.a64_code = code;
   x.buf.a64_room = room;
   at             = (uint8_t*)f->work;
   x.val          = (struct cga_value*)cga_room(&at, n * sizeof(*x.val));
   x.order        = (uint32_t*)cga_room(&at, n * sizeof(uint32_t));
   x.clobbers     = (struct cga_clobber*)cga_room(&at, n * sizeof(*x.clobbers));
   x.preds        = (uint32_t*)cga_room(&at, blocks * 2 * sizeof(uint32_t));
   x.stack        = (uint32_t*)cga_room(&at, (blocks + 1) * sizeof(uint32_t));
   x.seen         = (uint32_t*)cga_room(&at, blocks * sizeof(uint32_t));
   x.starts       = (uint32_t*)cga_room(&at, (blocks + 2) * sizeof(uint32_t));
   x.loops        = (uint8_t*)cga_room(&at, blocks);
   x.fixups       = (struct cga_fixup*)cga_room(&at, blocks * 2 * sizeof(*x.fixups));
   x.moves        = (struct cga_move*)cga_room(&at, (most + 2) * sizeof(*x.moves));
   x.numbers      = (struct cga_number_at*)cga_room(&at, (n * 3 + phis * 2) * sizeof(*x.numbers));
   x.copies       = (struct cga_copy*)cga_room(&at, n * 3 * sizeof(*x.copies));
   x.sorted       = (uint32_t*)cga_room(&at, n * 3 * sizeof(uint32_t));
   x.seen_values  = (uint32_t*)cga_room(&at, n * sizeof(uint32_t));
   memset(x.val, 0, n * sizeof(*x.val));
   memset(x.seen, 0, blocks * sizeof(*x.seen));

   cga_names(&x);
   if (x.failed)
      return 0;
   cga_need(&x);
   cga_live(&x);
   if (x.failed)
      return 0;
   cga_allocate(&x);
   cga_copies(&x);

   if (f->convention == CG_CALL_GHC)
      x.saved = x.saved_v = 0;
   else if (f->convention == CG_CALL_KEEPS)
   {
      /* All but the argument; what it calls keeps X19 to X28 */
      x.saved   = (x.saved & CGA_KEPT) | (CGA_FREE & ~CGA_KEPT & ~CGA_BIT(0));
      x.saved_v = 0xFFFFFFFFu;
   }
   else
   {
      x.saved   &= CGA_KEPT;
      x.saved_v &= CGA_KEPT_V;
   }
   if (x.calls)
      x.saved |= CGA_BIT(CGA_LINK);
   x.kept_at = x.slots * 8;
   x.frame   = x.kept_at;
   for (kept = x.saved; kept; kept &= kept - 1)
      x.frame += 8;
   if (f->convention == CG_CALL_KEEPS)
      x.frame = (x.frame + 15) & ~15u;
   x.vectors_at = x.frame;
   for (kept = x.saved_v; kept; kept &= kept - 1)
      x.frame += f->convention == CG_CALL_KEEPS ? 16 : 8;
   x.frame = (x.frame + 15) & ~15u;
   if (x.frame > CGA_FRAME)
      return 0;

   for (;;)
   {
      cga_emit(&x);
      cga_numbers(&x);
      if (x.failed)
         return 0;
      /* (a branch that asks, or a number's address, reaches 1 MiB) */
      if (x.is_far ? x.buf.a64_size < 0x7000000 : x.buf.a64_size < CGA_NEAR)
         return x.buf.a64_size;
      if (x.is_far)
         return 0;
      x.is_far         = 1;
      x.buf.a64_size   = 0;
      x.numbers_size   = 0;
      x.fixups_size    = 0;
      x.moves_size     = 0;
      f->relocs_size   = 0;
      for (i = 0; i < x.copies_size; i++)
         x.copies[i].cop_there = 0;
      for (i = x.copies_size; i--; )
         x.val[x.copies[x.sorted[i]].cop_value].val_copy = x.sorted[i];
   }
}
