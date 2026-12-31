/* The code generator for x86-64: see cg_ir.h. C89.
 *
 * In order: values that are the same register under another name are made
 * one (cgx_names); from the end of the function on, what is needed is
 * marked, an operand that goes into its user's instruction not being
 * (cgx_need); how long each value lives (cgx_live); a register or a place
 * on the stack for each, once and for all of its life (cgx_allocate); for
 * those on the stack a register that is left, from call to call
 * (cgx_visits), or one of those that only some instructions can have
 * (cgx_high); and the instructions, in the order they came in (cgx_emit).
 *
 * RAX and R11 are never given to a value: they are there to put one in that
 * is on the stack, and to turn around in. Of the vector registers XMM0 and
 * XMM1 are that. */

#include <stdlib.h>
#include <string.h>

#include "cg_ir.h"
#include "x64_emit.h"

#define CGX_NONE   (-1)
#define CGX_X      16        /* a location from here up is a vector register, */
#define CGX_SLOTS  32        /* and from here up on the stack, 8 bytes each */
/* From here up, and so no register for whoever asks for one of the others, XMM16
 * to XMM31, by their numbers. They are used like the stack, and are there with
 * AVX-512: only its own instructions can have one of them */
#define CGX_HIGH   0x10000000
#define CGX_LOOP   32        /* where a loop begins, a multiple of this */
#define CGX_T0     X64_RAX
#define CGX_T1     X64_R11
#define CGX_BIT(r) (1u << (r))
#define CGX_FREE   (0xFFFFu & ~(CGX_BIT(X64_RSP) | CGX_BIT(CGX_T0) | CGX_BIT(CGX_T1)))
#define CGX_KEPT   (CGX_BIT(X64_RBX) | CGX_BIT(X64_RBP) | CGX_BIT(X64_R12) \
      | CGX_BIT(X64_R13) | CGX_BIT(X64_R14) | CGX_BIT(X64_R15))
#define CGX_FREE_X 0xFFFC0000u
#define CGX_X0     0         /* these two by their own numbers */
#define CGX_X1     1
/* and a third without AVX: one that is not to be kept for the caller */
#define CGX_X2     (((x->has & CG_WINDOWS) && x->f->convention == CG_CALL_C) ? 5 : 15)
#define CGX_KEPT_X 0xFFC00000u   /* on Windows; the lower half of them */
#define CGX_KEPT_WINDOWS (CGX_KEPT_X | CGX_KEPT | CGX_BIT(X64_RSI) | CGX_BIT(X64_RDI))

/* Flags of a value */
#define CGX_NEED   1u        /* in a register of its own */
#define CGX_FUSED  2u        /* a comparison, a swap or a load its one user makes */
#define CGX_SWAP   4u        /* a load that swaps its bytes */
#define CGX_LISTED 16u       /* cgx_uses was asked: val_uses is where what it said is */
#define CGX_SIGNED 8u        /* a load of less than 64 bits that has its sign above them */

struct cgx_value
{
   uint32_t val_name;        /* the value it is the same as, or itself */
   uint32_t val_uses;
   uint32_t val_wanted;      /* how many instructions read its register */
   uint32_t val_start;       /* 2 * instruction for what it uses, + 1 for what it gives */
   uint32_t val_end;
   uint32_t val_block;
   int32_t  val_at;          /* register, place on the stack or CGX_NONE */
   int32_t  val_home;        /* that, but for visits */
   int32_t  val_hint;
   uint32_t val_flags;
   uint32_t val_phi;         /* a phi it is on its way to, CG_NO: none */
   uint32_t val_visit;       /* the last time it was in a register, though it is on the stack */
};

/* Where a value that is on the stack is in a register for some time: from
 * where it is first read, or given, to the last place that reads it before
 * something is called or the code is come to from elsewhere. Its place on
 * the stack is as it should be all the while */
struct cgx_visit
{
   uint32_t vis_value;
   uint32_t vis_from;        /* as val_start: odd for what an instruction gives, */
   uint32_t vis_to;
   uint32_t vis_count;       /* how often it is read */
   int32_t  vis_at;          /* CGX_NONE: there was no register for it */
   uint32_t vis_ins;         /* the instruction it begins at */
   int      vis_made;        /* that one gives it, and it goes to the stack too */
};

struct cgx_clobber
{
   uint32_t clob_ins;
   uint32_t clob_mask;
};

/* What the code has that is another size when all of it is there: a jump, or
 * what does nothing before a loop. In the order of the code */
struct cgx_fixup
{
   uint32_t fix_at;          /* where it begins */
   uint32_t fix_block;       /* a jump to it, CG_NO: not a jump */
   uint32_t fix_from;        /* what moves on the way from this one: CG_NO when nothing does */
   uint32_t fix_to;          /* where to, */
   uint32_t fix_rank;        /* and how many of these are before that */
   uint32_t fix_size;
   uint32_t fix_now;         /* its size from now on */
   int32_t  fix_sum;         /* by how much those before it are smaller, or it and those are */
   int      fix_cond;
};

/* Where an instruction has the distance to a number after the code */
struct cgx_number_at
{
   uint32_t num_at;
   uint32_t num_list;        /* its words, */
   uint32_t num_words;       /* and how many */
   uint32_t num_symbols;     /* they are the addresses of symbols */
   uint32_t num_tail;        /* what of the instruction comes after */
};

struct cgx_move
{
   int32_t  move_to;
   int32_t  move_from;       /* CGX_NONE: the number below */
   uint32_t move_const;
   int      move_type;
};

struct cgx
{
   struct cg_function *f;
   struct cgx_value   *val;
   uint32_t           *order;      /* values by where they start */
   uint32_t           *lists;      /* what cgx_uses said of each: how many, and them */
   uint32_t           *preds;      /* pairs, two for each block */
   uint32_t           *stack;
   uint32_t           *seen;
   uint8_t            *aside;      /* blocks that cgx_aside is true for */
   uint8_t            *loops;      /* blocks that are come back to */
   uint32_t           *starts;     /* of blocks, in the code */
   struct cgx_clobber *clobbers;
   struct cgx_fixup   *fixups;
   struct cgx_move    *moves;
   struct cgx_number_at *numbers;
   struct cgx_visit   *visits;
   uint32_t            lists_size;
   uint32_t            visits_size;
   uint32_t            visits_room;
   uint32_t            visits_now;     /* the next to begin */
   uint32_t            visits_open;    /* the first of those that go on; vis_ins: the next */
   uint32_t            numbers_size;
   uint32_t            clobbers_size;
   uint32_t            fixups_size;
   uint32_t            moves_size;
   uint32_t            order_size;
   struct x64_buf      buf;
   unsigned int        has;
   uint32_t            slots;
   uint32_t            slots_at;   /* the first one's distance from RSP */
   uint32_t            frame;
   uint32_t            vectors_at; /* of a CG_CALL_KEEPS: where all of them are kept */
   uint32_t            saved;      /* registers to give back as they were */
   int                 calls;      /* something is called and comes back */
   int                 aligned;    /* something on the stack is to be where 16 bytes begin */
   int                 upper;      /* 256 bits are used: their upper halves are
                                    * cleared for who comes next */
   int                 failed;
};

static const signed char cgx_args_ghc[] =
{
   X64_R13, X64_RBP, X64_R12, X64_RBX, X64_R14, X64_RSI, X64_RDI, X64_R8, X64_R9, X64_R15
};
static const signed char cgx_args_unix[]    = { X64_RDI, X64_RSI, X64_RDX, X64_RCX, X64_R8, X64_R9 };
static const signed char cgx_args_windows[] = { X64_RCX, X64_RDX, X64_R8, X64_R9 };

/* The register of an argument, CGX_NONE when it is not in one */
static int cgx_arg(const struct cgx *x, int convention, uint32_t n)
{
   if (convention == CG_CALL_GHC)
      return n < sizeof(cgx_args_ghc) ? cgx_args_ghc[n] : CGX_NONE;
   if (convention == CG_CALL_KEEPS && n)
      return CGX_NONE;
   if (x->has & CG_WINDOWS)
      return n < sizeof(cgx_args_windows) ? cgx_args_windows[n] : CGX_NONE;
   return n < sizeof(cgx_args_unix) ? cgx_args_unix[n] : CGX_NONE;
}

/* Whether a call at the end of the function is a jump. On Windows a C
 * function has 32 bytes of its caller's stack to write to, which who called
 * a function of the other convention does not leave for it: a call then,
 * and a return */
static int cgx_jumps(const struct cgx *x, const struct cg_ins *ins)
{
   return (ins->ins_flags & CG_TAIL)
      && !((x->has & CG_WINDOWS) && x->f->convention == CG_CALL_GHC && ins->ins_aux == CG_CALL_C);
}

/* (cgx_names, which makes them, leaves none that has another) */
#define cgx_name(x, v) ((x)->val[v].val_name)

/* The same while that is not done yet */
static uint32_t cgx_root(const struct cgx *x, uint32_t v)
{
   while (x->val[v].val_name != v)
      v = x->val[v].val_name;
   return v;
}

static int cgx_is_const(const struct cgx *x, uint32_t v)
{
   return x->f->ins[v].ins_op == CG_CONST || x->f->ins[v].ins_op == CG_VCONST;
}

/* Whether a type is a vector register's */
static int cgx_is_x(int type)
{
   return type >= CG_F32;
}

static uint64_t cgx_number(const struct cgx *x, uint32_t v)
{
   return x->f->ins[v].ins_a | ((uint64_t)x->f->ins[v].ins_b << 32);
}

/* A constant as a signed number of its type */
static int64_t cgx_signed(const struct cgx *x, uint32_t v)
{
   const uint64_t n = cgx_number(x, v);
   switch (x->f->ins[v].ins_type)
   {
      case CG_I8:  return (int64_t)((n ^ 0x80) - 0x80);
      case CG_I16: return (int64_t)((n ^ 0x8000) - 0x8000);
      case CG_I32: return (int64_t)((n ^ 0x80000000u) - 0x80000000u);
   }
   return (int64_t)n;
}

static int cgx_fits(int64_t n)
{
   return n >= -(int64_t)0x7FFFFFFF - 1 && n <= 0x7FFFFFFF;
}

static int cgx_pure(int op)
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
static int cgx_clean(const struct cgx *x, uint32_t v)
{
   const uint32_t name = cgx_root(x, v);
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
         return !(x->val[name].val_flags & CGX_SIGNED) || x->f->ins[v].ins_type == CG_I64;
      case CG_VPART:
         return 1;
   }
   return ins->ins_type == CG_I1 || ins->ins_type == CG_I32 || ins->ins_type == CG_I64;
}

/* -- what an instruction uses ------------------------------------------- */

struct cgx_address
{
   uint32_t adr_base;        /* CG_NO: none */
   uint32_t adr_index;
   int      adr_scale;
   int32_t  adr_disp;
};

/* v as an address: as much of how it was added up as fits into one */
static void cgx_address(const struct cgx *x, uint32_t v, struct cgx_address *adr)
{
   const struct cg_ins *ins = x->f->ins;
   uint32_t term[2];
   int64_t disp = 0;
   int scaled = -1, scale = 0, count = 1, i, again;

   term[0] = cgx_name(x, v);
   term[1] = CG_NO;
   do
   {
      again = 0;
      for (i = 0; i < count; i++)
      {
         const struct cg_ins *t = &ins[term[i]];
         uint32_t a, b;

         if (i == scaled)
            continue;
         if (t->ins_op == CG_CONST && count == 2 && cgx_fits(disp + cgx_signed(x, term[i])))
         {
            disp += cgx_signed(x, term[i]);
            if (i == 0)
            {
               term[0] = term[1];
               scaled  = scaled == 1 ? 0 : -1;
            }
            count = 1;
            again = 1;
            break;
         }
         if (t->ins_type != CG_I64 || (t->ins_op != CG_ADD && t->ins_op != CG_SHL))
            continue;
         a = cgx_name(x, t->ins_a);
         b = cgx_name(x, t->ins_b);
         if (t->ins_op == CG_SHL)
         {
            if (scaled < 0 && cgx_is_const(x, b) && cgx_number(x, b) <= 3 && !cgx_is_const(x, a))
            {
               term[i] = a;
               scaled  = i;
               scale   = (int)cgx_number(x, b);
            }
            continue;
         }
         if (cgx_is_const(x, a))
         {
            const uint32_t swap = a;
            a = b;
            b = swap;
         }
         if (cgx_is_const(x, b))
         {
            if (!cgx_fits(disp + cgx_signed(x, b)))
               continue;
            disp   += cgx_signed(x, b);
            term[i] = a;
            again   = 1;
         }
         else if (count == 1)
         {
            term[0] = a;
            term[1] = b;
            count   = 2;
            again   = 1;
         }
      }
   } while (again);

   if (scaled < 0 && count == 2)
      scaled = 1;
   adr->adr_index = scaled < 0 ? CG_NO : term[scaled];
   adr->adr_scale = scale;
   adr->adr_base  = scaled < 0 ? term[0] : count == 2 ? term[1 - scaled] : CG_NO;
   adr->adr_disp  = (int32_t)disp;
}

/* The values instruction v wants in registers, to out (3 at most, but for a
 * call and a phi, which have a list). What it does not want is what it does
 * itself, and numbers */
static uint32_t cgx_uses(const struct cgx *x, uint32_t v, uint32_t *out)
{
   const struct cg_ins *ins = &x->f->ins[v];
   struct cgx_address adr;
   uint32_t n = 0, i, k = 0;

   switch (ins->ins_op)
   {
      case CG_ADD: case CG_SUB: case CG_MUL: case CG_AND: case CG_OR: case CG_XOR:
      case CG_SHL: case CG_LSHR: case CG_ASHR: case CG_ROTL: case CG_UDIV: case CG_SDIV: case CG_ICMP:
      case CG_UMULH: case CG_FCMP: case CG_V2: case CG_VINSERT:
         out[n++] = ins->ins_a;
         out[n++] = ins->ins_b;
         break;
      case CG_FMA: case CG_VBLEND:
         out[n++] = ins->ins_a;
         out[n++] = ins->ins_b;
         out[n++] = ins->ins_c;
         break;
      case CG_VX:
         out[n++] = ins->ins_a;
         if (ins->ins_b != CG_NO)
            out[n++] = ins->ins_b;
         if (ins->ins_c != CG_NO)
            out[n++] = ins->ins_c;
         break;
      case CG_VSHUF:
         out[n++] = ins->ins_a;
         if (ins->ins_b != CG_NO)
            out[n++] = ins->ins_b;
         break;
      case CG_V1: case CG_VSHIFT: case CG_VTEST: case CG_VPART: case CG_VTABLE:
      case CG_ZEXT: case CG_SEXT: case CG_TRUNC: case CG_BSWAP: case CG_CTLZ:
         out[n++] = ins->ins_a;
         break;
      case CG_SELECT:
      case CG_CONDBR:
         if (x->val[ins->ins_a].val_flags & CGX_FUSED)
         {
            const uint32_t with = x->f->ins[ins->ins_a].ins_a;
            if (x->f->ins[ins->ins_a].ins_op == CG_VTEST)
            {
               out[n++] = with;
               if (ins->ins_op == CG_SELECT)
               {
                  out[n++] = ins->ins_b;
                  out[n++] = ins->ins_c;
               }
               break;
            }
            if ((x->val[with].val_flags & CGX_FUSED) && x->f->ins[with].ins_op == CG_AND)
            {
               out[n++] = x->f->ins[with].ins_a;
               if (ins->ins_op == CG_SELECT)
               {
                  out[n++] = ins->ins_b;
                  out[n++] = ins->ins_c;
               }
               break;
            }
            if (x->val[with].val_flags & CGX_FUSED)
            {
               /* (with a number in memory) */
               cgx_address(x, x->f->ins[with].ins_a, &adr);
               if (adr.adr_base != CG_NO)
                  out[n++] = adr.adr_base;
               if (adr.adr_index != CG_NO)
                  out[n++] = adr.adr_index;
               break;
            }
            out[n++] = with;
            out[n++] = x->f->ins[ins->ins_a].ins_b;
         }
         else
            out[n++] = ins->ins_a;
         if (ins->ins_op == CG_SELECT)
         {
            out[n++] = ins->ins_b;
            out[n++] = ins->ins_c;
         }
         break;
      case CG_STORE:
      case CG_ATOMIC_OR:
         out[n] = ins->ins_b;
         if (x->val[ins->ins_b].val_flags & CGX_FUSED)
            out[n] = x->f->ins[ins->ins_b].ins_a;
         n++;
         /* fall through */
      case CG_LOAD:
         cgx_address(x, ins->ins_a, &adr);
         if (adr.adr_base != CG_NO)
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
      const uint32_t name = cgx_name(x, out[i]);
      if (!cgx_is_const(x, name))
         out[k++] = name;
   }
   return k;
}

/* The same, looked up from the second time on: once names are made and what
 * is fused is, it stays */
static uint32_t cgx_list(struct cgx *x, uint32_t v, const uint32_t **out)
{
   struct cgx_value *val = &x->val[v];
   uint32_t *list;
   if (!(val->val_flags & CGX_LISTED))
   {
      val->val_flags |= CGX_LISTED;
      val->val_uses   = x->lists_size;
      list            = x->lists + x->lists_size;
      list[0]         = cgx_uses(x, v, list + 1);
      x->lists_size  += list[0] + 1;
   }
   list = x->lists + val->val_uses;
   *out = list + 1;
   return list[0];
}

/* -- the passes ---------------------------------------------------------- */

/* The operands as the instruction has them: of the first kind the one it
 * goes to, a (in the middle) and b; of the second a, which it goes to, b and
 * c */
struct cgx_vx_row
{
   uint32_t vx_op;
   uint16_t vx_has;          /* one of these */
   uint8_t  vx_width;
   uint8_t  vx_own;          /* the second kind */
   uint8_t  vx_imm;          /* it has a number */
};

static const struct cgx_vx_row cgx_vx_rows[CG_VX_COUNT] =
{
   { X64_P66 | X64_0F38 | 0x8D, CG_HAS_VBMI, X64_EVEX, 0, 0 },
   { X64_P66 | X64_0F38 | 0x8D, CG_HAS_VBMI, X64_EVEX | X64_L, 0, 0 },
   { X64_P66 | X64_0F38 | 0x75, CG_HAS_VBMI, X64_EVEX, 1, 0 },
   { X64_P66 | X64_0F3A | 0x50, CG_HAS_AVX512, X64_EVEX, 0, 1 },
   { X64_P66 | X64_0F3A | 0x54, CG_HAS_AVX512, X64_EVEX, 1, 1 },
   { X64_P66 | X64_0F3A | 0x42, CG_HAS_AVX512, X64_EVEX, 0, 1 },
   { X64_P66 | X64_0F38 | 0x44, CG_HAS_AVX512, X64_EVEX, 0, 0 },
   { X64_0F | 0x78, CG_HAS_AVX512, X64_EVEX, 0, 0 },
   { X64_PF2 | X64_0F | 0x7A, CG_HAS_AVX512, X64_EVEX, 0, 0 },
   { X64_P66 | X64_0F3A | 0xCE, CG_HAS_GFNI, X64_W, 0, 1 },
   { X64_P66 | X64_0F38 | 0x50, CG_HAS_VNNI | CG_HAS_AVXVNNI, 0, 1, 0 }
};

static int cgx_check(const struct cgx *x, uint32_t v)
{
   return v < x->f->ins_size && x->f->ins[v].ins_type != CG_VOID;
}

static void cgx_names(struct cgx *x)
{
   const struct cg_function *f = x->f;
   uint32_t v, i, b = 0;

   for (v = 0; v < f->ins_size; v++)
   {
      const struct cg_ins *ins = &f->ins[v];
      struct cgx_value *val = &x->val[v];
      uint32_t op[3];
      int n = 0;

      while (b < f->blocks_size && v >= f->blocks[b].block_end)
         b++;
      val->val_name  = v;
      val->val_block = b;
      val->val_at    = CGX_NONE;
      val->val_hint  = CGX_NONE;
      val->val_start = CG_NO;
      val->val_visit = CG_NO;
      val->val_phi   = CG_NO;

      if (ins->ins_type == CG_V256 || ins->ins_op == CG_VTABLE)
         x->upper = 1;
      if ((cgx_is_x(ins->ins_type) && (!(x->has & CG_HAS_SSE41) || ins->ins_op == CG_ARG
                  || (ins->ins_op == CG_CALL && ins->ins_type > CG_F64)))
            || (ins->ins_type == CG_V256 && !(x->has & CG_HAS_AVX2))
            || (ins->ins_op == CG_VBLEND && ins->ins_aux && !(x->has & CG_HAS_AVX))
            || (ins->ins_op == CG_VTABLE && !(x->has & CG_HAS_AVX512))
            || (ins->ins_op == CG_VX && (ins->ins_aux >= CG_VX_COUNT || !(x->has & cgx_vx_rows[ins->ins_aux].vx_has)))
            || (ins->ins_op == CG_FMA && (x->has & (CG_HAS_FMA | CG_HAS_AVX)) != (CG_HAS_FMA | CG_HAS_AVX)))
      {
         /* (nothing asks for one as an argument of its own, or around) */
         x->failed = 1;
         return;
      }

      switch (ins->ins_op)
      {
         case CG_ARG:
            /* (one bit of an argument: nothing asks for it) */
            if (ins->ins_type == CG_I1)
               x->failed = 1;
            break;
         case CG_CONST: case CG_VCONST: case CG_DATA: case CG_FENCE: case CG_BR:
            break;
         case CG_ADD: case CG_SUB: case CG_MUL: case CG_AND: case CG_OR: case CG_XOR:
         case CG_SHL: case CG_LSHR: case CG_ASHR: case CG_ROTL: case CG_UDIV: case CG_SDIV: case CG_ICMP:
         case CG_STORE: case CG_ATOMIC_OR: case CG_UMULH: case CG_FCMP: case CG_V2: case CG_VINSERT:
            op[n++] = ins->ins_a;
            op[n++] = ins->ins_b;
            break;
         case CG_FMA: case CG_VBLEND:
            op[n++] = ins->ins_a;
            op[n++] = ins->ins_b;
            op[n++] = ins->ins_c;
            break;
         case CG_VX:
            op[n++] = ins->ins_a;
            if (ins->ins_b != CG_NO)
               op[n++] = ins->ins_b;
            if (ins->ins_c != CG_NO)
               op[n++] = ins->ins_c;
            break;
         case CG_VSHUF:
            op[n++] = ins->ins_a;
            if (ins->ins_b != CG_NO)
               op[n++] = ins->ins_b;
            break;
         case CG_V1: case CG_VSHIFT: case CG_VTEST: case CG_VPART: case CG_VTABLE:
            op[n++] = ins->ins_a;
            break;
         case CG_ZEXT: case CG_SEXT: case CG_TRUNC: case CG_BSWAP: case CG_CTLZ:
         case CG_LOAD: case CG_CONDBR:
            op[n++] = ins->ins_a;
            break;
         case CG_SELECT:
            op[n++] = ins->ins_a;
            op[n++] = ins->ins_b;
            op[n++] = ins->ins_c;
            break;
         case CG_RET:
            if (ins->ins_a != CG_NO)
               op[n++] = ins->ins_a;
            break;
         case CG_CALL:
            if (ins->ins_a == CG_NO)
               op[n++] = ins->ins_b;
            for (i = 0; i < ins->ins_count; i++)
            {
               if (!cgx_check(x, f->lists[ins->ins_c + i]) || cgx_arg(x, ins->ins_aux, i) < 0
                     || cgx_is_x(f->ins[f->lists[ins->ins_c + i]].ins_type) != cgx_is_x(f->ins[f->lists[ins->ins_c]].ins_type)
                     || f->ins[f->lists[ins->ins_c + i]].ins_type > CG_F64
                     || (cgx_is_x(f->ins[f->lists[ins->ins_c]].ins_type) && (i > 2 || (ins->ins_flags & CG_TAIL))))
               {
                  x->failed = 1;
                  return;
               }
               x->val[f->lists[ins->ins_c + i]].val_uses++;
            }
            break;
         case CG_PHI:
            for (i = 0; i < ins->ins_count; i++)
            {
               if (!cgx_check(x, f->lists[ins->ins_c + i * 2 + 1])
                     || cgx_is_x(f->ins[f->lists[ins->ins_c + i * 2 + 1]].ins_type) != cgx_is_x(ins->ins_type))
               {
                  x->failed = 1;
                  return;
               }
               x->val[f->lists[ins->ins_c + i * 2 + 1]].val_uses++;
            }
            break;
         default:
            x->failed = 1;
            return;
      }
      while (n--)
      {
         if (!cgx_check(x, op[n]))
         {
            x->failed = 1;
            return;
         }
         x->val[op[n]].val_uses++;
      }
   }

   for (v = 0; v < f->ins_size; v++)
   {
      const struct cg_ins *ins = &f->ins[v];
      const uint32_t a = ins->ins_a;

      switch (ins->ins_op)
      {
         case CG_TRUNC:
            if (ins->ins_type != CG_I1)
               x->val[v].val_name = cgx_root(x, a);
            break;
         case CG_SEXT:
            if (f->ins[a].ins_op == CG_LOAD && x->val[a].val_uses == 1 && f->ins[a].ins_type != CG_I1)
            {
               x->val[v].val_name   = a;
               x->val[a].val_flags |= CGX_SIGNED;
            }
            break;
         case CG_ZEXT:
            if (cgx_clean(x, a) && !cgx_is_const(x, a))
               x->val[v].val_name = cgx_root(x, a);
            break;
         case CG_AND:
            if (cgx_is_const(x, ins->ins_b) && ins->ins_type == CG_I64 && cgx_number(x, ins->ins_b) == 0xFFFFFFFFu
                  && !cgx_is_const(x, cgx_root(x, a)) && f->ins[cgx_root(x, a)].ins_type <= CG_I32 && cgx_clean(x, a)
                  && !(x->val[cgx_root(x, a)].val_flags & CGX_SIGNED))
               x->val[v].val_name = cgx_root(x, a);
            break;
         case CG_BSWAP:
            if (f->ins[a].ins_op == CG_LOAD && x->val[a].val_uses == 1)
            {
               x->val[v].val_name   = a;
               x->val[a].val_flags |= CGX_SWAP;
            }
            break;
         case CG_STORE:
            if (f->ins[ins->ins_b].ins_op == CG_BSWAP && x->val[ins->ins_b].val_uses == 1
                  && x->val[ins->ins_b].val_name == ins->ins_b && !cgx_is_const(x, cgx_root(x, f->ins[ins->ins_b].ins_a)))
               x->val[ins->ins_b].val_flags |= CGX_FUSED;
            break;
         case CG_SELECT:
         case CG_CONDBR:
            if (x->val[a].val_uses != 1)
               break;
            if ((f->ins[a].ins_op == CG_FCMP && f->ins[a].ins_aux < CG_F_OEQ) || f->ins[a].ins_op == CG_VTEST)
            {
               x->val[a].val_flags |= CGX_FUSED;
               break;
            }
            if (f->ins[a].ins_op != CG_ICMP)
               break;
            x->val[a].val_flags |= CGX_FUSED;
            {
               /* Whether some of its bits are set */
               const uint32_t all = f->ins[a].ins_a, with = f->ins[a].ins_b;
               if ((f->ins[a].ins_aux == CG_EQ || f->ins[a].ins_aux == CG_NE) && cgx_is_const(x, with) && !cgx_number(x, with)
                     && f->ins[all].ins_op == CG_AND && x->val[all].val_uses == 1 && x->val[all].val_name == all
                     && cgx_is_const(x, f->ins[all].ins_b) && !cgx_is_const(x, cgx_root(x, f->ins[all].ins_a))
                     && cgx_number(x, f->ins[all].ins_b) <= 0x7FFFFFFF)
               {
                  x->val[all].val_flags |= CGX_FUSED;
                  break;
               }
            }
            if (ins->ins_op == CG_CONDBR)
            {
               /* Something in memory with a number, when nothing goes on
                * in memory between there and here */
               const uint32_t load = f->ins[a].ins_a, with = f->ins[a].ins_b;
               if (f->ins[load].ins_op != CG_LOAD || x->val[load].val_uses != 1 || f->ins[load].ins_type < CG_I32
                     || load < f->blocks[x->val[v].val_block].block_first || !cgx_is_const(x, with) || !cgx_fits(cgx_signed(x, with)))
                  break;
               for (i = load + 1; i < v && cgx_pure(f->ins[i].ins_op); i++)
                  ;
               if (i == v)
                  x->val[load].val_flags |= CGX_FUSED;
            }
            break;
      }
   }

   /* (one that is made further down can have got its own name after) */
   for (v = 0; v < f->ins_size; v++)
      if (x->val[v].val_name > v)
         break;
   for (; v < f->ins_size; v++)
      x->val[v].val_name = cgx_root(x, v);
}

static void cgx_need(struct cgx *x)
{
   const struct cg_function *f = x->f;
   const uint32_t *use;
   uint32_t v, i, n;
   int again;

   do
   {
      again = 0;
      for (v = f->ins_size; v--; )
      {
         const struct cg_ins *ins = &f->ins[v];

         if ((cgx_pure(ins->ins_op) && !(x->val[v].val_flags & CGX_NEED)) || (x->val[v].val_flags & CGX_FUSED))
            continue;
         n = cgx_list(x, v, &use);
         for (i = 0; i < n; i++)
         {
            if (use[i] > v && !(x->val[use[i]].val_flags & CGX_NEED))
               again = 1;
            x->val[use[i]].val_flags |= CGX_NEED;
         }
         if (ins->ins_op == CG_CALL || ins->ins_op == CG_PHI)
         {
            const uint32_t step = ins->ins_op == CG_PHI ? 2 : 1;
            for (i = 0; i < ins->ins_count; i++)
            {
               const uint32_t u = cgx_name(x, f->lists[ins->ins_c + i * step + step - 1]);
               if (cgx_is_const(x, u))
                  continue;
               if (u > v && !(x->val[u].val_flags & CGX_NEED))
                  again = 1;
               x->val[u].val_flags |= CGX_NEED;
            }
         }
      }
   } while (again);
}

static int cgx_successors(const struct cgx *x, uint32_t b, uint32_t *to)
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

static void cgx_extend(struct cgx_value *val, uint32_t at)
{
   if (val->val_start == CG_NO || at < val->val_start)
      val->val_start = at;
   if (at > val->val_end)
      val->val_end = at;
}

/* Whether block b, which is come to from one other, has nothing to do with
 * vector registers: what is in one goes through it, and is in none's way
 * there that was not in its way before */
static int cgx_aside(const struct cgx *x, uint32_t b)
{
   const struct cg_function *f = x->f;
   uint32_t v;
   if (x->starts[b + 1] - x->starts[b] != 1)
      return 0;
   for (v = f->blocks[b].block_first; v < f->blocks[b].block_end; v++)
      if ((cgx_is_x(f->ins[v].ins_type) && (x->val[v].val_flags & CGX_NEED))
            || (f->ins[v].ins_op == CG_CALL && f->ins[v].ins_aux != CG_CALL_KEEPS))
         return 0;
   return 1;
}

/* v is used at a place in block b: it lives from where it is made to there,
 * whichever way that is */
static void cgx_used(struct cgx *x, uint32_t v, uint32_t b, uint32_t at)
{
   struct cgx_value *val = &x->val[v];
   uint32_t top = 0, i;

   val->val_wanted++;
   cgx_extend(val, at);
   if (b == val->val_block)
      return;
   x->stack[top++] = b;
   while (top)
   {
      const uint32_t now = x->stack[--top];
      const int aside = now != b && x->aside[now] && cgx_is_x(x->f->ins[v].ins_type);
      if (!aside)
         cgx_extend(val, x->f->blocks[now].block_first * 2);
      for (i = x->starts[now]; i < x->starts[now + 1]; i++)
      {
         const uint32_t from = x->preds[i];
         if (x->seen[from] == v + 1)
            continue;
         x->seen[from] = v + 1;
         if (!x->aside[from] || !cgx_is_x(x->f->ins[v].ins_type) || from == val->val_block)
            cgx_extend(val, x->f->blocks[from].block_end * 2 - 1);
         if (from != val->val_block)
            x->stack[top++] = from;
      }
   }
}

static void cgx_live(struct cgx *x)
{
   const struct cg_function *f = x->f;
   const uint32_t *use;
   uint32_t b, v, i, n, to[2];

   /* Who comes before a block, all in one list */
   memset(x->starts, 0, (f->blocks_size + 2) * sizeof(*x->starts));
   for (b = 0; b < f->blocks_size; b++)
      for (n = (uint32_t)cgx_successors(x, b, to); n--; )
         x->starts[to[n] + 2]++;
   for (b = 0; b < f->blocks_size; b++)
      x->starts[b + 2] += x->starts[b + 1];
   for (b = 0; b < f->blocks_size; b++)
      for (n = (uint32_t)cgx_successors(x, b, to); n--; )
         x->preds[x->starts[to[n] + 1]++] = b;

   for (b = 0; b < f->blocks_size; b++)
   {
      x->aside[b] = (uint8_t)cgx_aside(x, b);
      x->loops[b] = 0;
      for (i = x->starts[b]; i < x->starts[b + 1]; i++)
         if (x->preds[i] >= b)
            x->loops[b] = 1;
   }

   for (v = 0; v < f->ins_size; v++)
   {
      const struct cg_ins *ins = &f->ins[v];
      const uint32_t block = x->val[v].val_block;

      if ((cgx_pure(ins->ins_op) && !(x->val[v].val_flags & CGX_NEED)) || (x->val[v].val_flags & CGX_FUSED))
         continue;
      if (x->val[v].val_flags & CGX_NEED)
         cgx_extend(&x->val[v], ins->ins_op == CG_ARG ? 0 : ins->ins_op == CG_PHI
               ? f->blocks[block].block_first * 2 : v * 2 + 1);

      n = cgx_list(x, v, &use);
      for (i = 0; i < n; i++)
         /* (a division has the upper half of its register before it
          * has read all) */
         cgx_used(x, use[i], block, v * 2 + (ins->ins_op == CG_UDIV || ins->ins_op == CG_SDIV || ins->ins_op == CG_UMULH));

      if (ins->ins_op == CG_CALL)
         for (i = 0; i < ins->ins_count; i++)
         {
            const uint32_t u = cgx_name(x, f->lists[ins->ins_c + i]);
            if (cgx_is_const(x, u))
               continue;
            cgx_used(x, u, block, v * 2);
            if (x->val[u].val_hint < 0 && !cgx_is_x(f->ins[u].ins_type))
               x->val[u].val_hint = ins->ins_aux == CG_CALL_KEEPS ? CGX_NONE : cgx_arg(x, ins->ins_aux, i);
         }
      else if (ins->ins_op == CG_PHI)
         for (i = 0; i < ins->ins_count; i++)
         {
            const uint32_t from = f->lists[ins->ins_c + i * 2];
            const uint32_t u    = cgx_name(x, f->lists[ins->ins_c + i * 2 + 1]);
            if (from >= f->blocks_size)
            {
               x->failed = 1;
               return;
            }
            if (cgx_is_const(x, u))
               continue;
            cgx_used(x, u, from, f->blocks[from].block_end * 2 - 1);
            if (x->val[v].val_flags & CGX_NEED)
               x->val[u].val_phi = v;
         }

      switch (ins->ins_op)
      {
         case CG_ARG:
            x->val[v].val_hint = cgx_arg(x, f->convention, ins->ins_a);
            if (x->val[v].val_hint < 0)
               x->failed = 1;
            break;
         case CG_CALL:
            if (cgx_jumps(x, ins))
               break;
            x->calls = 1;
            x->clobbers[x->clobbers_size].clob_ins    = v;
            x->clobbers[x->clobbers_size++].clob_mask = ins->ins_aux == CG_CALL_GHC ? CGX_FREE | CGX_FREE_X
               : ins->ins_aux == CG_CALL_KEEPS ? CGX_BIT(cgx_arg(x, CG_CALL_C, 0))
               : (CGX_FREE | CGX_FREE_X) & ~((x->has & CG_WINDOWS) ? CGX_KEPT_WINDOWS : CGX_KEPT);
            break;
         case CG_UDIV: case CG_SDIV: case CG_UMULH:
            x->clobbers[x->clobbers_size].clob_ins    = v;
            x->clobbers[x->clobbers_size++].clob_mask = CGX_BIT(X64_RDX);
            break;
         case CG_SHL: case CG_LSHR: case CG_ASHR: case CG_ROTL:
            if (!cgx_is_const(x, cgx_name(x, ins->ins_b)) && (ins->ins_op == CG_ROTL || !(x->has & CG_HAS_BMI2)))
            {
               x->clobbers[x->clobbers_size].clob_ins    = v;
               x->clobbers[x->clobbers_size++].clob_mask = CGX_BIT(X64_RCX);
            }
            break;
      }
   }
}

/* How much is lost with a value on the stack: how often it is read for how
 * long it is in the way */
static uint32_t cgx_worth(const struct cgx_value *val)
{
   const uint32_t length = val->val_end - val->val_start + 1;
   return val->val_wanted >= 0x10000 ? 0xFFFFFFFFu : (val->val_wanted << 16) / length;
}

/* A place on the stack. A vector's is where 16 bytes begin, so that none is
 * in two lines of the cache */
static int32_t cgx_slot_new(struct cgx *x, int type)
{
   const uint32_t many = type == CG_V256 ? 4 : type == CG_V128 ? 2 : 1;
   uint32_t at;
   if (many > 1)
   {
      x->slots  += x->slots & 1;
      x->aligned = 1;
   }
   at        = x->slots;
   x->slots += many;
   return CGX_SLOTS + (int32_t)at;
}

static void cgx_allocate(struct cgx *x)
{
   static const signed char prefer[] =
   {
      /* no prefix and no use at the end of a function first */
      X64_RCX, X64_RDX, X64_RDI, X64_RSI, X64_R8, X64_R9, X64_R10, X64_RBX, X64_RBP, X64_R14, X64_R15, X64_R12, X64_R13,
      CGX_X + 2, CGX_X + 3, CGX_X + 4, CGX_X + 5, CGX_X + 6, CGX_X + 7, CGX_X + 8, CGX_X + 9, CGX_X + 10, CGX_X + 11,
      CGX_X + 12, CGX_X + 13, CGX_X + 14, CGX_X + 15
   };
   const struct cg_function *f = x->f;
   uint32_t active[CGX_SLOTS], first = 0, soonest = CG_NO, i, k, v;

   for (i = 0; i < CGX_SLOTS; i++)
      active[i] = CG_NO;

   /* By where they start. They come almost so: only what is used before it
    * is made, in a loop, is not */
   for (v = 0; v < f->ins_size; v++)
   {
      if (!(x->val[v].val_flags & CGX_NEED))
         continue;
      for (k = x->order_size++; k && x->val[x->order[k - 1]].val_start > x->val[v].val_start; k--)
         x->order[k] = x->order[k - 1];
      x->order[k] = v;
   }

   for (i = 0; i < x->order_size; i++)
   {
      const uint32_t now = x->order[i];
      struct cgx_value *val = &x->val[now];
      const struct cg_ins *ins = &f->ins[now];
      uint32_t can = cgx_is_x(ins->ins_type) ? CGX_FREE_X : CGX_FREE;
      const uint32_t wide = ins->ins_type == CG_V256 ? 4 : ins->ins_type == CG_V128 ? 2 : 1;
      int r = CGX_NONE;

      /* (not before the first of them ends) */
      if (soonest <= val->val_start)
      {
         soonest = CG_NO;
         for (k = 0; k < CGX_SLOTS; k++)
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
      {
         can &= ~x->clobbers[k].clob_mask;
         if (wide == 4 && (x->clobbers[k].clob_mask & CGX_FREE_X))
            can = 0;
      }
      if (!(x->has & CG_HAS_AVX))
         can &= ~CGX_BIT(CGX_X + CGX_X2);
      if ((x->has & CG_WINDOWS) && f->convention == CG_CALL_C)
         /* (it would have to give them back as they were) */
         can &= ~CGX_KEPT_X;

      if (ins->ins_op == CG_ARG)
         r = val->val_hint;
      else if (((ins->ins_op >= CG_ADD && ins->ins_op <= CG_CTLZ) || ins->ins_op >= CG_V1) && ins->ins_op != CG_DATA)
      {
         /* Where what it is made of was, when that is over */
         const uint32_t a = cgx_name(x, ins->ins_a);
         if (val->val_hint >= 0 && active[val->val_hint] == CG_NO)
            r = val->val_hint;
         else if (!cgx_is_const(x, a) && x->val[a].val_at >= 0 && x->val[a].val_at < CGX_SLOTS)
            r = x->val[a].val_at;
      }
      else
         r = val->val_hint;

      /* Where the phi is that it is to be, or where what a phi is was: then
       * there is nothing to be moved */
      if (ins->ins_op == CG_PHI)
      {
         for (k = 0; k < ins->ins_count && r < 0; k++)
         {
            const uint32_t u = cgx_name(x, f->lists[ins->ins_c + k * 2 + 1]);
            if (!cgx_is_const(x, u) && x->val[u].val_at >= 0 && x->val[u].val_at < CGX_SLOTS && active[x->val[u].val_at] == CG_NO)
               r = x->val[u].val_at;
         }
      }
      else if (val->val_phi != CG_NO && x->val[val->val_phi].val_at >= 0 && x->val[val->val_phi].val_at < CGX_SLOTS
            && active[x->val[val->val_phi].val_at] == CG_NO && ins->ins_op != CG_ARG)
         r = x->val[val->val_phi].val_at;

      if (r < 0 || active[r] != CG_NO || !(can & CGX_BIT(r)))
      {
         r = CGX_NONE;
         for (k = 0; k < sizeof(prefer); k++)
            if ((can & CGX_BIT(prefer[k])) && active[(int)prefer[k]] == CG_NO)
            {
               r = prefer[k];
               break;
            }
      }
      if (r < 0)
      {
         /* The one that is worth the least goes to the stack */
         uint32_t least = cgx_worth(val);
         for (k = 0; k < CGX_SLOTS; k++)
            if (active[k] != CG_NO && (can & CGX_BIT(k)) && cgx_worth(&x->val[active[k]]) < least)
            {
               least = cgx_worth(&x->val[active[k]]);
               r     = (int)k;
            }
         if (r < 0)
         {
            val->val_at = cgx_slot_new(x, ins->ins_type);
            continue;
         }
         x->val[active[r]].val_at = cgx_slot_new(x, f->ins[active[r]].ins_type);
      }
      val->val_at = r;
      active[r]   = now;
      if (val->val_end < soonest)
         soonest = val->val_end;
      x->saved   |= CGX_BIT(r);
   }
}

/* What was to go to the stack goes to one of 16 more registers instead, as
 * long as nothing is called that would not leave it there. Where there are
 * too many, what is worth the least stays on the stack */
static void cgx_high(struct cgx *x)
{
   uint32_t active[16], first = 0, i, k;
   int any = 0;

   if (!(x->has & CG_HAS_AVX512) || !x->slots)
      return;
   for (k = 0; k < 16; k++)
      active[k] = CG_NO;
   for (i = 0; i < x->order_size; i++)
   {
      const uint32_t now    = x->order[i];
      struct cgx_value *val = &x->val[now];
      uint32_t least, best  = CG_NO;

      while (first < x->clobbers_size && x->clobbers[first].clob_ins * 2 < val->val_start)
         first++;
      if (val->val_at < CGX_SLOTS || !cgx_is_x(x->f->ins[now].ins_type))
         continue;
      for (k = first; k < x->clobbers_size && x->clobbers[k].clob_ins * 2 < val->val_end; k++)
         if (x->clobbers[k].clob_mask & CGX_FREE_X)
            break;
      if (k < x->clobbers_size && x->clobbers[k].clob_ins * 2 < val->val_end)
         continue;
      least = cgx_worth(val);
      for (k = 0; k < 16; k++)
      {
         if (active[k] == CG_NO || x->val[active[k]].val_end <= val->val_start)
         {
            best = k;
            break;
         }
         if (cgx_worth(&x->val[active[k]]) < least)
         {
            least = cgx_worth(&x->val[active[k]]);
            best  = k;
         }
      }
      if (best == CG_NO)
         continue;
      if (active[best] != CG_NO && x->val[active[best]].val_end > val->val_start)
         x->val[active[best]].val_at = CGX_SLOTS;
      val->val_at  = CGX_HIGH + 16 + (int32_t)best;
      active[best] = now;
      any          = 1;
   }
   if (!any)
      return;

   /* The stack is only for what is left */
   x->slots   = 0;
   x->aligned = 0;
   for (i = 0; i < x->order_size; i++)
      if (x->val[x->order[i]].val_at >= CGX_SLOTS && x->val[x->order[i]].val_at < CGX_HIGH)
         x->val[x->order[i]].val_at = cgx_slot_new(x, x->f->ins[x->order[i]].ins_type);
}

/* v, which is on the stack, is read at a place */
static void cgx_visit_read(struct cgx *x, uint32_t v, uint32_t ins, uint32_t at, uint32_t since, int only_on)
{
   struct cgx_value *val = &x->val[v];
   struct cgx_visit *visit;

   if (val->val_at < CGX_SLOTS || val->val_at >= CGX_HIGH || (x->aside[x->val[ins].val_block] && cgx_is_x(x->f->ins[v].ins_type)))
      return;
   if (val->val_visit != CG_NO && x->visits[val->val_visit].vis_ins >= since)
   {
      visit = &x->visits[val->val_visit];
      visit->vis_count++;
      visit->vis_to = at;
      return;
   }
   if (only_on || x->visits_size == x->visits_room || !ins)
      return;
   visit            = &x->visits[x->visits_size];
   visit->vis_value = v;
   visit->vis_from  = ins * 2 - 1;
   visit->vis_to    = at;
   visit->vis_count = 1;
   visit->vis_ins   = ins;
   visit->vis_made  = 0;
   val->val_visit   = x->visits_size++;
}

static void cgx_visits(struct cgx *x)
{
   const struct cg_function *f = x->f;
   const uint32_t may = CGX_FREE | CGX_FREE_X;
   uint32_t next[CGX_SLOTS], until[CGX_SLOTS];
   const uint32_t *use;
   uint32_t b, v, i, k, n, to[2], since = 0, first = 0, held = 0;

   for (v = 0; v < f->ins_size; v++)
      x->val[v].val_home = x->val[v].val_at;
   if (!x->slots)
      return;
   for (b = 0; b < f->blocks_size; b++)
   {
      /* On from the block before it, when there is no other way here */
      if (b && (x->starts[b + 1] - x->starts[b] != 1 || x->preds[x->starts[b]] != b - 1 || x->aside[b] || x->aside[b - 1]))
         since = f->blocks[b].block_first;
      for (v = f->blocks[b].block_first; v < f->blocks[b].block_end; v++)
      {
         const struct cg_ins *ins = &f->ins[v];
         struct cgx_value *val = &x->val[v];

         if ((cgx_pure(ins->ins_op) && !(val->val_flags & CGX_NEED)) || (val->val_flags & CGX_FUSED))
            continue;
         n = cgx_list(x, v, &use);
         for (i = 0; i < n; i++)
            cgx_visit_read(x, use[i], v, v * 2 + (ins->ins_op == CG_UDIV || ins->ins_op == CG_SDIV || ins->ins_op == CG_UMULH), since, 0);
         if (ins->ins_op == CG_CALL)
         {
            for (i = 0; i < ins->ins_count; i++)
            {
               const uint32_t u = cgx_name(x, f->lists[ins->ins_c + i]);
               if (!cgx_is_const(x, u))
                  cgx_visit_read(x, u, v, v * 2, since, 0);
            }
            if (ins->ins_aux != CG_CALL_KEEPS)
               since = v + 1;
         }
         if ((val->val_flags & CGX_NEED) && val->val_at >= CGX_SLOTS && val->val_at < CGX_HIGH && x->visits_size < x->visits_room
               && ins->ins_op != CG_PHI && ins->ins_op != CG_ARG && ins->ins_op != CG_CALL)
         {
            struct cgx_visit *visit = &x->visits[x->visits_size];
            visit->vis_value = v;
            visit->vis_from  = v * 2 + 1;
            visit->vis_to    = v * 2 + 1;
            visit->vis_count = 0;
            visit->vis_ins   = v;
            visit->vis_made  = 1;
            val->val_visit   = x->visits_size++;
         }
      }
      /* What is on its way to a phi */
      n = (uint32_t)cgx_successors(x, b, to);
      while (n--)
         for (v = f->blocks[to[n]].block_first; f->ins[v].ins_op == CG_PHI || f->ins[v].ins_op == CG_CONST; v++)
            for (i = 0; f->ins[v].ins_op == CG_PHI && i < f->ins[v].ins_count && (x->val[v].val_flags & CGX_NEED); i++)
               if (f->lists[f->ins[v].ins_c + i * 2] == b)
               {
                  const uint32_t u = cgx_name(x, f->lists[f->ins[v].ins_c + i * 2 + 1]);
                  if (!cgx_is_const(x, u))
                     cgx_visit_read(x, u, f->blocks[b].block_end - 1, f->blocks[b].block_end * 2 - 1, since, 1);
               }
   }

   /* A register that is left, between the values that have it for good.
    * They are in the order in which those begin, as the visits are */
   for (k = 0; k < CGX_SLOTS; k++)
      next[k] = until[k] = 0;
   for (i = 0; i < x->order_size; i++)
      if (x->val[x->order[i]].val_at < CGX_SLOTS)
         held |= CGX_BIT(x->val[x->order[i]].val_at);
   for (i = 0; i < x->visits_size; i++)
   {
      struct cgx_visit *visit = &x->visits[i];
      const int type = f->ins[visit->vis_value].ins_type;
      uint32_t can = may & (cgx_is_x(type) ? CGX_FREE_X : CGX_FREE);

      visit->vis_at = CGX_NONE;
      if (visit->vis_count + (uint32_t)visit->vis_made < 2)
         continue;
      if (f->convention != CG_CALL_GHC)
         /* (none that would have to be kept for it) */
         can &= ~((x->has & CG_WINDOWS) ? CGX_KEPT_WINDOWS : CGX_KEPT) | (held & CGX_FREE);
      if (!(x->has & CG_HAS_AVX))
         can &= ~CGX_BIT(CGX_X + CGX_X2);
      while (first < x->clobbers_size && x->clobbers[first].clob_ins * 2 < visit->vis_from)
         first++;
      for (k = first; k < x->clobbers_size && x->clobbers[k].clob_ins * 2 < visit->vis_to; k++)
         can &= ~x->clobbers[k].clob_mask;
      for (k = 0; k < CGX_SLOTS && visit->vis_at < 0; k++)
      {
         uint32_t at;
         if (!(can & CGX_BIT(k)) || until[k] > visit->vis_from)
            continue;
         for (at = next[k]; at < x->order_size; at++)
         {
            const struct cgx_value *val = &x->val[x->order[at]];
            if (val->val_at != (int32_t)k)
               continue;
            if (val->val_end > visit->vis_from)
               break;
         }
         next[k] = at;
         if (at < x->order_size && x->val[x->order[at]].val_start < visit->vis_to)
            continue;
         visit->vis_at = (int32_t)k;
         until[k]      = visit->vis_to;
         x->saved     |= CGX_BIT(k);
      }
   }
}

/* -- instructions --------------------------------------------------------
 *
 * (BSWAP is 0F and C8 with the register added, which is what 0F with a digit
 * of 1 comes to) */

static unsigned int cgx_wide(int type)
{
   return type == CG_I64 ? X64_W : 0;
}

static struct x64_mem cgx_slot(const struct cgx *x, int32_t at)
{
   struct x64_mem mem;
   mem.x64_base  = at >= CGX_HIGH ? X64_XMM : X64_RSP;
   mem.x64_index = X64_NONE;
   mem.x64_scale = 0;
   mem.x64_disp  = at >= CGX_HIGH ? at - CGX_HIGH : (int32_t)(x->slots_at + (uint32_t)(at - CGX_SLOTS) * 8);
   return mem;
}

static void cgx_mov(struct cgx *x, unsigned int width, int to, int from)
{
   if (to != from)
      x64_rr(&x->buf, 0x8B, width, to, from);
}

/* A location to a register, all of it */
static void cgx_get(struct cgx *x, int to, int32_t from)
{
   if (from >= CGX_SLOTS)
   {
      const struct x64_mem mem = cgx_slot(x, from);
      x64_rm(&x->buf, 0x8B, X64_W, to, &mem);
   }
   else
      cgx_mov(x, X64_W, to, from);
}

static void cgx_put(struct cgx *x, int32_t to, int from)
{
   if (to >= CGX_SLOTS)
   {
      const struct x64_mem mem = cgx_slot(x, to);
      x64_rm(&x->buf, 0x89, X64_W, from, &mem);
   }
   else if (to >= 0)
      cgx_mov(x, X64_W, to, from);
}

/* The register v is in, which is spare when it was in none */
static int cgx_reg(struct cgx *x, uint32_t v, int spare)
{
   v = cgx_name(x, v);
   if (cgx_is_const(x, v))
   {
      x64_mov_imm(&x->buf, spare, cgx_number(x, v));
      return spare;
   }
   if (x->val[v].val_at < CGX_SLOTS)
      return x->val[v].val_at;
   cgx_get(x, spare, x->val[v].val_at);
   return spare;
}

/* As that, with nothing (or, for is_signed, its sign) above its bits */
static int cgx_reg_whole(struct cgx *x, uint32_t v, int spare, int is_signed)
{
   const int type = x->f->ins[v].ins_type;
   int r;

   if (cgx_is_const(x, v))
   {
      x64_mov_imm(&x->buf, spare, !is_signed ? cgx_number(x, v)
         : type == CG_I1 ? (uint64_t)0 - cgx_number(x, v) : (uint64_t)cgx_signed(x, v));
      return spare;
   }
   r = cgx_reg(x, v, spare);
   if (type != CG_I8 && type != CG_I16)
      return r;
   if (!is_signed && cgx_clean(x, v))
      return r;
   x64_rr(&x->buf, X64_0F | (is_signed ? 0xBEu : 0xB6u) | (type == CG_I16), type == CG_I8 ? X64_B : 0, spare, r);
   return spare;
}

/* One of the eight that are encoded alike: ADD 0, OR 1, AND 4, SUB 5, XOR 6
 * and CMP 7 with b, as it is */
static void cgx_alu(struct cgx *x, int which, unsigned int width, int to, uint32_t b)
{
   const uint32_t v = cgx_name(x, b);

   if (cgx_is_const(x, v))
   {
      int64_t n = cgx_signed(x, v);
      if (!(width & X64_W))
         n = (int32_t)(uint32_t)(uint64_t)n;
      if (n >= -128 && n <= 127)
      {
         x64_rr(&x->buf, 0x83, width, which, to);
         x64_byte(&x->buf, (unsigned int)((uint64_t)n & 0xFF));
         return;
      }
      if (cgx_fits(n))
      {
         x64_rr(&x->buf, 0x81, width, which, to);
         x64_u32(&x->buf, (uint32_t)(uint64_t)n);
         return;
      }
   }
   else if (x->val[v].val_at >= CGX_SLOTS)
   {
      const struct x64_mem mem = cgx_slot(x, x->val[v].val_at);
      x64_rm(&x->buf, (uint32_t)(which << 3) | 3, width, to, &mem);
      return;
   }
   x64_rr(&x->buf, (uint32_t)(which << 3) | 3, width, to, cgx_reg(x, v, CGX_T1));
}

/* The operand of a load or store. It can take RAX */
static struct x64_mem cgx_mem(struct cgx *x, uint32_t v)
{
   struct cgx_address adr;
   struct x64_mem mem;
   int32_t base = CGX_NONE, index = CGX_NONE;

   cgx_address(x, v, &adr);
   mem.x64_scale = adr.adr_scale;
   mem.x64_disp  = adr.adr_disp;
   if (adr.adr_base != CG_NO && cgx_is_const(x, adr.adr_base))
   {
      x64_mov_imm(&x->buf, CGX_T0, cgx_number(x, adr.adr_base));
      base = CGX_T0;
   }
   else if (adr.adr_base != CG_NO)
      base = x->val[adr.adr_base].val_at;
   if (adr.adr_index != CG_NO)
      index = x->val[adr.adr_index].val_at;

   if (index >= CGX_SLOTS)
   {
      cgx_get(x, CGX_T0, index);
      if (base >= CGX_SLOTS || base == CGX_T0)
      {
         /* Both: added up here */
         if (mem.x64_scale)
         {
            x64_rr(&x->buf, 0xC1, X64_W, 4, CGX_T0);
            x64_byte(&x->buf, (unsigned int)mem.x64_scale);
         }
         if (base >= CGX_SLOTS)
         {
            const struct x64_mem slot = cgx_slot(x, base);
            x64_rm(&x->buf, 0x03, X64_W, CGX_T0, &slot);
         }
         mem.x64_scale = 0;
         base          = CGX_T0;
         index         = CGX_NONE;
      }
      else
         index = CGX_T0;
   }
   else if (base >= CGX_SLOTS)
   {
      cgx_get(x, CGX_T0, base);
      base = CGX_T0;
   }
   mem.x64_base  = base;
   mem.x64_index = index;
   return mem;
}

/* Compares, and says which condition it is then */
static int cgx_compare(struct cgx *x, uint32_t v)
{
   static const unsigned char turned[] = { 0, 0, CG_UGT, CG_ULE, CG_EQ, CG_NE, CG_UGE, CG_ULT,
      0, 0, 0, 0, CG_SGT, CG_SLE, CG_SGE, CG_SLT };
   const struct cg_ins *ins = &x->f->ins[v];
   const int type = x->f->ins[ins->ins_a].ins_type;
   uint32_t a = ins->ins_a, b = ins->ins_b;
   int cond = ins->ins_aux, r;

   if ((x->val[a].val_flags & CGX_FUSED) && x->f->ins[a].ins_op == CG_AND)
   {
      const uint32_t n = (uint32_t)cgx_number(x, x->f->ins[a].ins_b);
      r = cgx_reg(x, x->f->ins[a].ins_a, CGX_T0);
      x64_rr(&x->buf, n <= 0xFF ? 0xF6 : 0xF7, n <= 0xFF ? X64_B : 0, 0, r);
      if (n <= 0xFF)
         x64_byte(&x->buf, n);
      else
         x64_u32(&x->buf, n);
      return cond;
   }
   if (x->val[a].val_flags & CGX_FUSED)
   {
      const struct x64_mem mem = cgx_mem(x, x->f->ins[a].ins_a);
      const int64_t n = cgx_signed(x, b);
      const int byte = n >= -128 && n <= 127;
      x64_rm(&x->buf, byte ? 0x83 : 0x81, cgx_wide(type), 7, &mem);
      if (byte)
         x64_byte(&x->buf, (unsigned int)((uint64_t)n & 0xFF));
      else
         x64_u32(&x->buf, (uint32_t)(uint64_t)n);
      return cond;
   }
   if (cgx_is_const(x, a) && !cgx_is_const(x, b))
   {
      a    = ins->ins_b;
      b    = ins->ins_a;
      cond = turned[cond];
   }
   if ((type == CG_I8 || type == CG_I16) && cgx_is_const(x, b) && !cgx_number(x, b))
   {
      /* (of as many bits as it has) */
      r = cgx_reg(x, a, CGX_T0);
      x64_rr(&x->buf, type == CG_I8 ? 0x84 : X64_P66 | 0x85, type == CG_I8 ? X64_B : 0, r, r);
      return cond;
   }
   if (type == CG_I8 || type == CG_I16)
   {
      const int is_signed = cond >= CG_SLT;
      r = cgx_reg_whole(x, a, CGX_T0, is_signed);
      if (cgx_is_const(x, b))
      {
         const int64_t n = is_signed ? cgx_signed(x, b) : (int64_t)cgx_number(x, b);
         x64_rr(&x->buf, 0x81, 0, 7, r);
         x64_u32(&x->buf, (uint32_t)(uint64_t)n);
      }
      else
         x64_rr(&x->buf, 0x3B, 0, r, cgx_reg_whole(x, b, CGX_T1, is_signed));
      return cond;
   }
   r = cgx_reg(x, a, CGX_T0);
   if (cgx_is_const(x, b) && !cgx_number(x, b))
      x64_rr(&x->buf, 0x85, cgx_wide(type), r, r);
   else
      cgx_alu(x, 7, cgx_wide(type), r, b);
   return cond;
}

static void cgx_move(struct cgx *x, int32_t to, uint32_t v)
{
   struct cgx_move *move = &x->moves[x->moves_size];
   v = cgx_name(x, v);
   move->move_to    = to;
   move->move_const = v;
   move->move_type  = x->f->ins[v].ins_type;
   move->move_from  = cgx_is_const(x, v) ? CGX_NONE : x->val[v].val_at;
   if (move->move_from != to)
      x->moves_size++;
}

static void cgx_vrr(struct cgx *x, uint32_t op, unsigned int width, int to, int third, int rm);
static int  cgx_x_reg(struct cgx *x, uint32_t v, int spare);
static void cgx_x_mov(struct cgx *x, unsigned int width, int to, int from);
static int  cgx_x_to(const struct cgx *x, uint32_t v);
static void cgx_x_put(struct cgx *x, uint32_t v);
static void cgx_x_slot(struct cgx *x, int type, int r, int32_t slot, int store);

/* One, which is no number and has nothing in its way */
static void cgx_move_one(struct cgx *x, int type, int32_t to, int32_t from)
{
   if (!cgx_is_x(type))
   {
      if (to < CGX_SLOTS)
         cgx_get(x, to, from);
      else if (from < CGX_SLOTS)
         cgx_put(x, to, from);
      else
      {
         cgx_get(x, CGX_T0, from);
         cgx_put(x, to, CGX_T0);
      }
      return;
   }
   if (to < CGX_SLOTS && from < CGX_SLOTS)
      cgx_x_mov(x, type == CG_V256 ? X64_L : 0, to - CGX_X, from - CGX_X);
   else if (to >= CGX_HIGH && from >= CGX_HIGH)
      cgx_vrr(x, X64_0F | 0x28, type == CG_V256 ? X64_L : 0, (int)(to - CGX_HIGH), X64_NONE, (int)(from - CGX_HIGH));
   else
   {
      const int r = to < CGX_SLOTS ? (int)to - CGX_X : from < CGX_SLOTS ? (int)from - CGX_X : CGX_X0;
      if (from >= CGX_SLOTS)
         cgx_x_slot(x, type, r, from, 0);
      if (to >= CGX_SLOTS)
         cgx_x_slot(x, type, r, to, 1);
   }
}

/* All of the moves at once. RAX is left alone unless something goes from
 * the stack, or a number, to the stack */
static void cgx_moves(struct cgx *x)
{
   struct cgx_move *m = x->moves;
   uint32_t i, k, left = 0;

   for (i = 0; i < x->moves_size; i++)
      left += m[i].move_from >= 0;
   while (left)
   {
      const uint32_t before = left;
      for (i = 0; i < x->moves_size; i++)
      {
         if (m[i].move_to < 0 || m[i].move_from < 0)
            continue;
         for (k = 0; k < x->moves_size; k++)
            if (k != i && m[k].move_to >= 0 && m[k].move_from == m[i].move_to)
               break;
         if (k < x->moves_size)
            continue;
         cgx_move_one(x, m[i].move_type, m[i].move_to, m[i].move_from);
         m[i].move_to = CGX_NONE;
         left--;
      }
      if (left == before)
      {
         /* In a circle: one of it steps aside, and is the last to arrive */
         int32_t from, aside;
         for (i = 0; m[i].move_to < 0 || m[i].move_from < 0; i++)
            ;
         from  = m[i].move_from;
         aside = cgx_is_x(m[i].move_type) ? CGX_X + CGX_X1 : CGX_T1;
         cgx_move_one(x, m[i].move_type, aside, from);
         for (i = 0; i < x->moves_size; i++)
            if (m[i].move_from == from)
               m[i].move_from = aside;
      }
   }

   for (i = 0; i < x->moves_size; i++)
   {
      if (m[i].move_to < 0)
         continue;
      if (cgx_is_x(m[i].move_type))
      {
         const int to = m[i].move_to < CGX_SLOTS ? (int)m[i].move_to - CGX_X : CGX_X0;
         cgx_x_reg(x, m[i].move_const, to);
         if (m[i].move_to >= CGX_SLOTS)
            cgx_x_slot(x, m[i].move_type, to, m[i].move_to, 1);
         continue;
      }
      x64_mov_imm(&x->buf, m[i].move_to < CGX_SLOTS ? m[i].move_to : CGX_T0, cgx_number(x, m[i].move_const));
      if (m[i].move_to >= CGX_SLOTS)
         cgx_put(x, m[i].move_to, CGX_T0);
   }
   x->moves_size = 0;
}

/* What the phis of block to are when it is come to from from. 0: nothing */
static int cgx_edge(struct cgx *x, uint32_t from, uint32_t to)
{
   const struct cg_function *f = x->f;
   uint32_t v, i;

   x->moves_size = 0;
   for (v = f->blocks[to].block_first; f->ins[v].ins_op == CG_PHI || f->ins[v].ins_op == CG_CONST; v++)
   {
      if (f->ins[v].ins_op == CG_CONST || !(x->val[v].val_flags & CGX_NEED))
         continue;
      for (i = 0; i < f->ins[v].ins_count; i++)
         if (f->lists[f->ins[v].ins_c + i * 2] == from)
            break;
      if (i == f->ins[v].ins_count)
      {
         x->failed = 1;
         return 0;
      }
      cgx_move(x, x->val[v].val_home, f->lists[f->ins[v].ins_c + i * 2 + 1]);
   }
   return x->moves_size != 0;
}

/* A jump, cond < 0 for always */
static void cgx_jump(struct cgx *x, int cond, uint32_t to, uint32_t from)
{
   struct cgx_fixup *fix = &x->fixups[x->fixups_size++];
   fix->fix_at    = (uint32_t)x->buf.x64_size;
   fix->fix_block = to;
   fix->fix_from  = from;
   fix->fix_cond  = cond;
   if (cond < 0)
      x64_byte(&x->buf, 0xE9);
   else
   {
      x64_byte(&x->buf, 0x0F);
      x64_byte(&x->buf, 0x80u | (unsigned int)cond);
   }
   x64_u32(&x->buf, 0);
   fix->fix_size  = (uint32_t)x->buf.x64_size - fix->fix_at;
   fix->fix_now   = fix->fix_size;
}

/* VZEROUPPER, when there is something */
static void cgx_upper(struct cgx *x)
{
   if (!x->upper)
      return;
   x64_byte(&x->buf, 0xC5);
   x64_byte(&x->buf, 0xF8);
   x64_byte(&x->buf, 0x77);
}

static void cgx_frame(struct cgx *x, int leave)
{
   uint32_t at = x->slots_at + x->slots * 8;
   int r;

   if (leave && x->f->convention != CG_CALL_KEEPS)
      cgx_upper(x);
   if (!x->frame)
      return;
   if (!leave)
   {
      x64_rr(&x->buf, 0x81, X64_W, 5, X64_RSP);
      x64_u32(&x->buf, x->frame);
   }
   for (r = 0; r < 16; r++)
      if (x->saved & CGX_BIT(r))
      {
         struct x64_mem mem;
         mem.x64_base  = X64_RSP;
         mem.x64_index = X64_NONE;
         mem.x64_scale = 0;
         mem.x64_disp  = (int32_t)at;
         x64_rm(&x->buf, leave ? 0x8B : 0x89, X64_W, r, &mem);
         at += 8;
      }
   for (r = 0; x->f->convention == CG_CALL_KEEPS && r < (x->has & CG_HAS_AVX512 ? 32 : 16); r++)
   {
      struct x64_mem mem;
      mem.x64_base  = X64_RSP;
      mem.x64_index = X64_NONE;
      mem.x64_scale = 0;
      mem.x64_disp  = (int32_t)x->vectors_at + r * 32;
      if (x->has & CG_HAS_AVX)
         x64_vex_rm(&x->buf, X64_0F | (leave ? 0x10 : 0x11), X64_L | (r < 16 ? 0 : X64_EVEX), r, X64_NONE, &mem);
      else
         x64_rm(&x->buf, X64_0F | (leave ? 0x10 : 0x11), 0, r, &mem);
   }
   if (leave)
   {
      x64_rr(&x->buf, 0x81, X64_W, 0, X64_RSP);
      x64_u32(&x->buf, x->frame);
   }
}

static void cgx_call(struct cgx *x, uint32_t v)
{
   struct cg_function *f = x->f;
   const struct cg_ins *ins = &f->ins[v];
   const int tail = cgx_jumps(x, ins);
   uint32_t i;

   if (ins->ins_a == CG_NO)
   {
      const int r = cgx_reg(x, ins->ins_b, CGX_T0);
      cgx_mov(x, X64_W, CGX_T0, r);
   }
   x->moves_size = 0;
   if (ins->ins_count && cgx_is_x(f->ins[f->lists[ins->ins_c]].ins_type))
      /* XMM0 and XMM1, where no value is, and then XMM2 */
      for (i = 0; i < ins->ins_count; i++)
         cgx_x_mov(x, 0, (int)i, cgx_x_reg(x, f->lists[ins->ins_c + i], (int)i));
   else
   {
      for (i = 0; i < ins->ins_count; i++)
         cgx_move(x, cgx_arg(x, ins->ins_aux, i), f->lists[ins->ins_c + i]);
      cgx_moves(x);
   }
   if (tail)
      cgx_frame(x, 1);
   else if (ins->ins_aux != CG_CALL_KEEPS)
      cgx_upper(x);

   if (ins->ins_a == CG_NO)
      x64_rr(&x->buf, 0xFF, 0, tail ? 4 : 2, CGX_T0);
   else
   {
      x64_byte(&x->buf, tail ? 0xE9 : 0xE8);
      f->relocs[f->relocs_size].reloc_whole    = 0;
      f->relocs[f->relocs_size].reloc_at       = (uint32_t)x->buf.x64_size;
      f->relocs[f->relocs_size++].reloc_symbol = ins->ins_a;
      x64_u32(&x->buf, 0);
   }
   if (!tail && (x->val[v].val_flags & CGX_NEED) && cgx_is_x(ins->ins_type))
   {
      cgx_x_mov(x, 0, cgx_x_to(x, v), CGX_X0);
      cgx_x_put(x, v);
   }
   else if (!tail && (x->val[v].val_flags & CGX_NEED))
   {
      if (ins->ins_type == CG_I1)
      {
         /* (there can be anything above it) */
         x64_rr(&x->buf, 0x83, 0, 4, CGX_T0);
         x64_byte(&x->buf, 1);
      }
      cgx_put(x, x->val[v].val_at, CGX_T0);
   }
   if (!tail && (ins->ins_flags & CG_TAIL))
   {
      cgx_frame(x, 1);
      x64_byte(&x->buf, 0xC3);
   }
}

static void cgx_shift(struct cgx *x, const struct cg_ins *ins, int to)
{
   static const uint32_t with[3]  = { X64_P66 | X64_0F38 | 0xF7, X64_PF2 | X64_0F38 | 0xF7, X64_PF3 | X64_0F38 | 0xF7 };
   static const int      digit[4] = { 4, 5, 7, 0 };
   const int which = ins->ins_op - CG_SHL;
   const uint32_t b = cgx_name(x, ins->ins_b);
   const unsigned int width = cgx_wide(ins->ins_type);
   const int a = which && which != 3
      ? cgx_reg_whole(x, ins->ins_a, CGX_T0, which == 2) : cgx_reg(x, ins->ins_a, CGX_T0);

   if (cgx_is_const(x, b))
   {
      const unsigned int n = (unsigned int)cgx_number(x, b) & (width ? 63 : 31);
      if (!n)
         /* (the upper half goes, also from where it is already) */
         x64_rr(&x->buf, 0x8B, width, to, a);
      else if (which == 3 && a != to && (x->has & CG_HAS_BMI2))
      {
         /* (RORX, to the right) */
         x64_vex_rr(&x->buf, X64_PF2 | X64_0F3A | 0xF0, width, to, X64_NONE, a);
         x64_byte(&x->buf, (width ? 64 : 32) - n);
      }
      else
      {
         cgx_mov(x, width, to, a);
         x64_rr(&x->buf, n == 1 ? 0xD1 : 0xC1, width, digit[which], to);
         if (n != 1)
            x64_byte(&x->buf, n);
      }
   }
   else if (which != 3 && (x->has & CG_HAS_BMI2))
      x64_vex_rr(&x->buf, with[which], width, to, cgx_reg(x, b, CGX_T1), a);
   else
   {
      cgx_mov(x, width, CGX_T0, a);
      cgx_mov(x, X64_W, X64_RCX, cgx_reg(x, b, CGX_T1));
      x64_rr(&x->buf, 0xD3, width, digit[which], CGX_T0);
      cgx_mov(x, X64_W, to, CGX_T0);
   }
}

static void cgx_two(struct cgx *x, const struct cg_ins *ins, int to)
{
   static const signed char which[] = { 0, 5, 0, 4, 1, 6 };
   uint32_t a = cgx_name(x, ins->ins_a), b = cgx_name(x, ins->ins_b);
   unsigned int width = cgx_wide(ins->ins_type);
   const int op = ins->ins_op;

   if (op != CG_SUB && (cgx_is_const(x, a) || (!cgx_is_const(x, b) && x->val[b].val_at == to)))
   {
      const uint32_t swap = a;
      a = b;
      b = swap;
   }

   if (op == CG_AND && cgx_is_const(x, b) && !(cgx_number(x, b) >> 32))
   {
      /* 32 bits of it are enough */
      width = 0;
      if ((uint32_t)cgx_number(x, b) == 0xFFFFFFFFu && ins->ins_type == CG_I64)
      {
         x64_rr(&x->buf, 0x8B, 0, to, cgx_reg(x, a, CGX_T0));
         return;
      }
   }

   if (op == CG_MUL)
   {
      const int64_t n = cgx_is_const(x, b) ? cgx_signed(x, b) : (int64_t)1 << 40;
      const int ra = cgx_reg(x, a, CGX_T0);
      if (cgx_fits(n))
      {
         x64_rr(&x->buf, 0x69, width, to, ra);
         x64_u32(&x->buf, (uint32_t)(uint64_t)n);
      }
      else
      {
         const int rb = cgx_reg(x, b, CGX_T1);
         cgx_mov(x, width, to, ra);
         x64_rr(&x->buf, X64_0F | 0xAF, width, to, rb);
      }
      return;
   }

   if (op == CG_ADD && !cgx_is_const(x, a) && x->val[a].val_at < CGX_SLOTS && x->val[a].val_at != to)
   {
      struct x64_mem mem;
      mem.x64_base  = x->val[a].val_at;
      mem.x64_index = X64_NONE;
      mem.x64_scale = 0;
      mem.x64_disp  = 0;
      if (cgx_is_const(x, b) && cgx_fits(cgx_signed(x, b)))
         mem.x64_disp = (int32_t)cgx_signed(x, b);
      else if (!cgx_is_const(x, b) && x->val[b].val_at < CGX_SLOTS)
         mem.x64_index = x->val[b].val_at;
      if (mem.x64_disp || mem.x64_index >= 0)
      {
         x64_rm(&x->buf, 0x8D, width, to, &mem);
         return;
      }
   }

   if (!cgx_is_const(x, b) && x->val[b].val_at == to && a != b)
   {
      /* (a subtraction from what goes where the other one is) */
      cgx_mov(x, X64_W, CGX_T1, to);
      cgx_mov(x, width, to, cgx_reg(x, a, to));
      x64_rr(&x->buf, 0x2B, width, to, CGX_T1);
      return;
   }
   cgx_mov(x, width, to, cgx_reg(x, a, to));
   cgx_alu(x, which[op - CG_ADD], width, to, b);
}

static void cgx_vector_store(struct cgx *x, const struct cg_ins *ins);
static struct x64_mem cgx_x_number(struct cgx *x, uint32_t list, uint32_t tail);
static void cgx_vector_load(struct cgx *x, const struct cg_ins *ins, int to);
static int  cgx_vector_flags(struct cgx *x, const struct cg_ins *ins);

/* The condition a branch or a select goes by */
static int cgx_condition(struct cgx *x, uint32_t v)
{
   int r;
   if (x->val[v].val_flags & CGX_FUSED)
      return x->f->ins[v].ins_op == CG_ICMP ? cgx_compare(x, v) : cgx_vector_flags(x, &x->f->ins[v]);
   r = cgx_reg(x, v, CGX_T0);
   x64_rr(&x->buf, 0x85, 0, r, r);
   return CG_NE;
}

static void cgx_store(struct cgx *x, const struct cg_ins *ins)
{
   const int type = ins->ins_type;
   const struct x64_mem mem = cgx_mem(x, ins->ins_a);
   const uint32_t v = cgx_name(x, ins->ins_b);
   const unsigned int width = type == CG_I16 ? X64_H : type == CG_I8 ? X64_B : cgx_wide(type);
   int r;

   if (x->val[ins->ins_b].val_flags & CGX_FUSED)
   {
      r = cgx_reg(x, x->f->ins[ins->ins_b].ins_a, CGX_T1);
      if (x->has & CG_HAS_MOVBE)
      {
         x64_rm(&x->buf, X64_0F38 | 0xF1, width, r, &mem);
         return;
      }
      cgx_mov(x, X64_W, CGX_T1, r);
      if (type == CG_I16)
      {
         x64_rr(&x->buf, 0xC1, X64_H, 0, CGX_T1);
         x64_byte(&x->buf, 8);
      }
      else
         x64_rr(&x->buf, 0x0F, width, 1, CGX_T1);
      x64_rm(&x->buf, 0x89, width, CGX_T1, &mem);
      return;
   }
   if (cgx_is_const(x, v))
   {
      const int64_t n = cgx_signed(x, v);
      if (cgx_fits(n))
      {
         x64_rm(&x->buf, type == CG_I8 ? 0xC6 : 0xC7, width & ~X64_B, 0, &mem);
         if (type == CG_I8 || type == CG_I16)
         {
            x64_byte(&x->buf, (unsigned int)((uint64_t)n & 0xFF));
            if (type == CG_I16)
               x64_byte(&x->buf, (unsigned int)(((uint64_t)n >> 8) & 0xFF));
         }
         else
            x64_u32(&x->buf, (uint32_t)(uint64_t)n);
         return;
      }
   }
   x64_rm(&x->buf, type == CG_I8 ? 0x88 : 0x89, width, cgx_reg(x, v, CGX_T1), &mem);
}

static void cgx_load(struct cgx *x, const struct cg_ins *ins, int to, int swap, int is_signed)
{
   const struct x64_mem mem = cgx_mem(x, ins->ins_a);
   const unsigned int width = cgx_wide(ins->ins_type);

   if (is_signed && ins->ins_type != CG_I64)
      x64_rm(&x->buf, ins->ins_type == CG_I32 ? 0x63 : X64_0F | (ins->ins_type == CG_I8 ? 0xBE : 0xBF), X64_W, to, &mem);
   else if (ins->ins_type == CG_I8 || ins->ins_type == CG_I16)
   {
      x64_rm(&x->buf, X64_0F | (ins->ins_type == CG_I8 ? 0xB6 : 0xB7), 0, to, &mem);
      if (swap)
      {
         x64_rr(&x->buf, 0xC1, X64_H, 0, to);
         x64_byte(&x->buf, 8);
      }
   }
   else if (swap && (x->has & CG_HAS_MOVBE))
      x64_rm(&x->buf, X64_0F38 | 0xF0, width, to, &mem);
   else
   {
      x64_rm(&x->buf, 0x8B, width, to, &mem);
      if (swap)
         x64_rr(&x->buf, 0x0F, width, 1, to);
   }
}

/* What gives a value and is not a load or a call */
static void cgx_value(struct cgx *x, uint32_t v, int to)
{
   const struct cg_ins *ins = &x->f->ins[v];
   const unsigned int width = cgx_wide(ins->ins_type);
   int r, cond;

   switch (ins->ins_op)
   {
      case CG_ADD: case CG_SUB: case CG_MUL: case CG_AND: case CG_OR: case CG_XOR:
         cgx_two(x, ins, to);
         break;
      case CG_SHL: case CG_LSHR: case CG_ASHR: case CG_ROTL:
         cgx_shift(x, ins, to);
         break;
      case CG_UDIV: case CG_SDIV:
         r = cgx_reg(x, ins->ins_b, CGX_T1);
         cgx_mov(x, X64_W, CGX_T0, cgx_reg(x, ins->ins_a, CGX_T0));
         if (ins->ins_op == CG_UDIV)
            x64_rr(&x->buf, 0x33, 0, X64_RDX, X64_RDX);
         else
         {
            if (width)
               x64_byte(&x->buf, 0x48);
            x64_byte(&x->buf, 0x99);
         }
         x64_rr(&x->buf, 0xF7, width, ins->ins_op == CG_UDIV ? 6 : 7, r);
         cgx_mov(x, X64_W, to, CGX_T0);
         break;
      case CG_DATA:
      {
         const struct x64_mem mem = cgx_x_number(x, ins->ins_c, 0);
         x64_rm(&x->buf, 0x8D, X64_W, to, &mem);
         x->numbers[x->numbers_size].num_words   = ins->ins_count;
         x->numbers[x->numbers_size].num_symbols = ins->ins_aux;
         x->numbers[x->numbers_size++].num_at  = (uint32_t)x->buf.x64_size - 4;
         break;
      }
      case CG_UMULH:
         r = cgx_reg(x, ins->ins_b, CGX_T1);
         cgx_mov(x, X64_W, CGX_T0, cgx_reg(x, ins->ins_a, CGX_T0));
         x64_rr(&x->buf, 0xF7, X64_W, 4, r);
         cgx_mov(x, X64_W, to, X64_RDX);
         break;
      case CG_VTEST:
         cond = cgx_vector_flags(x, ins);
         x64_rr(&x->buf, X64_0F | 0x90 | (uint32_t)cond, X64_B, 0, to);
         x64_rr(&x->buf, X64_0F | 0xB6, X64_B, to, to);
         break;
      case CG_FCMP:
         cond = cgx_vector_flags(x, ins);
         if (ins->ins_aux >= CG_F_OEQ)
         {
            /* Equal and (not equal or) both numbers: two of the flags */
            const int odd = ins->ins_aux == CG_F_OEQ ? 11 : 10;
            x64_rr(&x->buf, X64_0F | 0x90 | (uint32_t)odd, X64_B, 0, CGX_T0);
            x64_rr(&x->buf, X64_0F | 0x90 | (uint32_t)cond, X64_B, 0, CGX_T1);
            x64_rr(&x->buf, ins->ins_aux == CG_F_OEQ ? 0x22 : 0x0A, X64_B, CGX_T0, CGX_T1);
            x64_rr(&x->buf, X64_0F | 0xB6, X64_B, to, CGX_T0);
            break;
         }
         x64_rr(&x->buf, X64_0F | 0x90 | (uint32_t)cond, X64_B, 0, to);
         x64_rr(&x->buf, X64_0F | 0xB6, X64_B, to, to);
         break;
      case CG_ZEXT:
         r = cgx_reg_whole(x, ins->ins_a, to, 0);
         if (x->f->ins[ins->ins_a].ins_type == CG_I32 && !cgx_is_const(x, ins->ins_a))
            x64_rr(&x->buf, 0x8B, 0, to, r);
         else
            cgx_mov(x, 0, to, r);
         break;
      case CG_SEXT:
         if (!cgx_is_const(x, ins->ins_a) && (x->f->ins[ins->ins_a].ins_type == CG_I8 || x->f->ins[ins->ins_a].ins_type == CG_I16))
         {
            const int byte = x->f->ins[ins->ins_a].ins_type == CG_I8;
            r = cgx_reg(x, ins->ins_a, to);
            x64_rr(&x->buf, X64_0F | (byte ? 0xBE : 0xBF), width | (byte ? X64_B : 0), to, r);
            break;
         }
         r = cgx_reg_whole(x, ins->ins_a, to, 1);
         if (cgx_is_const(x, ins->ins_a))
         {
            if (!width)
               x64_rr(&x->buf, 0x8B, 0, to, to);
            break;
         }
         if (x->f->ins[ins->ins_a].ins_type == CG_I1)
         {
            cgx_mov(x, width, to, r);
            x64_rr(&x->buf, 0xF7, width, 3, to);
         }
         else if (x->f->ins[ins->ins_a].ins_type == CG_I32)
            x64_rr(&x->buf, 0x63, X64_W, to, r);
         break;
      case CG_TRUNC:
         r = cgx_reg(x, ins->ins_a, to);
         cgx_mov(x, 0, to, r);
         x64_rr(&x->buf, 0x83, 0, 4, to);
         x64_byte(&x->buf, 1);
         break;
      case CG_BSWAP:
         r = cgx_reg(x, ins->ins_a, to);
         cgx_mov(x, width, to, r);
         if (ins->ins_type == CG_I16)
         {
            x64_rr(&x->buf, 0xC1, X64_H, 0, to);
            x64_byte(&x->buf, 8);
         }
         else
            x64_rr(&x->buf, 0x0F, width, 1, to);
         break;
      case CG_CTLZ:
         r = cgx_reg(x, ins->ins_a, CGX_T0);
         if (x->has & CG_HAS_LZCNT)
            x64_rr(&x->buf, X64_PF3 | X64_0F | 0xBD, width, to, r);
         else
         {
            /* BSR leaves what it was given for 0: here, what turns into
             * the number of bits */
            const unsigned int bits = width ? 64 : 32;
            cgx_mov(x, width, CGX_T0, r);
            x64_mov_imm(&x->buf, CGX_T1, bits * 2 - 1);
            x64_rr(&x->buf, X64_0F | 0xBD, width, CGX_T0, CGX_T0);
            x64_rr(&x->buf, X64_0F | 0x44, X64_W, CGX_T0, CGX_T1);
            x64_rr(&x->buf, 0x83, 0, 6, CGX_T0);
            x64_byte(&x->buf, bits - 1);
            cgx_mov(x, X64_W, to, CGX_T0);
         }
         break;
      case CG_ICMP:
         cond = cgx_compare(x, v);
         x64_rr(&x->buf, X64_0F | 0x90 | (uint32_t)cond, X64_B, 0, to);
         x64_rr(&x->buf, X64_0F | 0xB6, X64_B, to, to);
         break;
      case CG_SELECT:
         cond = cgx_condition(x, ins->ins_a);
         {
            const uint32_t c = cgx_name(x, ins->ins_c);
            int32_t from = CGX_NONE;
            if (cgx_is_const(x, c))
               x64_mov_imm(&x->buf, CGX_T0, cgx_number(x, c));
            else
               from = x->val[c].val_at;
            if (from >= 0)
               cgx_get(x, CGX_T0, from);
         }
         r = cgx_reg(x, ins->ins_b, CGX_T1);
         x64_rr(&x->buf, X64_0F | 0x40 | (uint32_t)cond, width, CGX_T0, r);
         cgx_mov(x, X64_W, to, CGX_T0);
         break;
      default:
         x->failed = 1;
         break;
   }
}

/* -- floating point and vectors ------------------------------------------ */

/* What an instruction is an EVEX one with, which has the same operands and
 * does the same: X64_EVEX, with X64_W for those that have to have that there.
 * 0: there is none, or it gives something else */
static unsigned int cgx_evex(uint32_t op, unsigned int width)
{
   const uint32_t prefix = op >> 16;
   const unsigned int two = prefix == 0x66 || prefix == 0xF2 ? X64_EVEX | X64_W : X64_EVEX;   /* of 64 bits */

   if (width & X64_EVEX)
      return X64_EVEX | (width & X64_W);
   switch (op & 0x0FFF)
   {
      case 0x110: case 0x111: case 0x12E: case 0x151: case 0x157: case 0x158: case 0x159: case 0x15A:
      case 0x15C: case 0x15D: case 0x15E: case 0x15F: case 0x1C6: case 0x128: case 0x129:
         return two;
      case 0x15B:
         return prefix == 0xF2 ? 0 : X64_EVEX;
      case 0x160: case 0x161: case 0x162: case 0x163: case 0x168: case 0x169: case 0x16A: case 0x170: case 0x171: case 0x172:
      case 0x1D5: case 0x1D8: case 0x1D9: case 0x1DA: case 0x1DB: case 0x1DC: case 0x1DD: case 0x1DE: case 0x1DF:
      case 0x1E8: case 0x1E9: case 0x1EA: case 0x1EB: case 0x1EC: case 0x1ED: case 0x1EE: case 0x1EF:
      case 0x1F8: case 0x1F9: case 0x1FA: case 0x1FC: case 0x1FD: case 0x1FE:
      case 0x200: case 0x20C: case 0x220: case 0x223: case 0x225:
      case 0x238: case 0x239: case 0x23A: case 0x23B: case 0x23C: case 0x23D: case 0x23E: case 0x23F: case 0x240:
      case 0x245: case 0x246: case 0x247: case 0x308: case 0x30F: case 0x338:
         return X64_EVEX;
      case 0x16C: case 0x16D: case 0x173: case 0x1D4: case 0x1FB: case 0x30B:
         return X64_EVEX | X64_W;
      case 0x2A8: case 0x2A9: case 0x2B8: case 0x2B9: case 0x3CE:
         return X64_EVEX | (width & X64_W);
   }
   return 0;
}

/* The width of op when one of its registers is one of those */
static unsigned int cgx_width(struct cgx *x, uint32_t op, unsigned int width)
{
   const unsigned int evex = cgx_evex(op, width);
   if (!evex)
      x->failed = 1;
   return (width & ~(X64_W | X64_EVEX)) | evex;
}

/* op to, third, rm, of vector registers. Without AVX to is one of the two it
 * is made of: CGX_X2 is spare then, too */
static void cgx_vrr(struct cgx *x, uint32_t op, unsigned int width, int to, int third, int rm)
{
   if (x->has & CG_HAS_AVX)
   {
      if (to >= 16 || third >= 16 || rm >= 16)
         width = cgx_width(x, op, width);
      x64_vex_rr(&x->buf, op, width, to, third, rm);
      return;
   }
   if (third >= 0 && third != to)
   {
      if (rm == to)
      {
         x64_rr(&x->buf, X64_0F | 0x28, 0, CGX_X2, rm);
         rm = CGX_X2;
      }
      x64_rr(&x->buf, X64_0F | 0x28, 0, to, third);
   }
   x64_rr(&x->buf, op, width, to, rm);
}

/* As that, from memory that is at a multiple of 16 when op reads as much */
static void cgx_vrm(struct cgx *x, uint32_t op, unsigned int width, int to, int third, const struct x64_mem *mem)
{
   if (x->has & CG_HAS_AVX)
   {
      if (mem->x64_base == X64_XMM && ((op & 0x0FFF) == 0x110 || (op & 0x0FFF) == 0x111))
         /* (all of it, whatever is in it) */
         op = X64_0F | 0x28 | (op & 1);
      if (to >= 16 || third >= 16 || mem->x64_base == X64_XMM)
         width = cgx_width(x, op, width);
      x64_vex_rm(&x->buf, op, width, to, third, mem);
      return;
   }
   if (third >= 0 && third != to)
      x64_rr(&x->buf, X64_0F | 0x28, 0, to, third);
   x64_rm(&x->buf, op, width, to, mem);
}

/* Which way an instruction's operands are */
#define CGX_XX 0             /* vector registers */
#define CGX_XG 1             /* from another one to a vector register */
#define CGX_GX 2             /* and back */

struct cgx_v1_row
{
   uint32_t v1_op;
   uint8_t  v1_width;
   uint8_t  v1_way;
   uint8_t  v1_imm;          /* 0xFF: none */
   uint8_t  v1_same;         /* the rest of it comes from another operand */
};

static const struct cgx_v1_row cgx_v1_rows[CG_V1_COUNT] =
{
   { X64_PF3 | X64_0F | 0x5A, 0, CGX_XX, 0xFF, 1 },              /* CG_F32_F64 */
   { X64_PF2 | X64_0F | 0x5A, 0, CGX_XX, 0xFF, 1 },
   { X64_0F | 0x5A, X64_L, CGX_XX, 0xFF, 0 },
   { X64_P66 | X64_0F | 0x5A, X64_L, CGX_XX, 0xFF, 0 },
   { X64_0F | 0x5B, 0, CGX_XX, 0xFF, 0 },                        /* CG_4I32_4F32 */
   { X64_PF3 | X64_0F | 0x5B, 0, CGX_XX, 0xFF, 0 },
   { X64_PF3 | X64_0F | 0x51, 0, CGX_XX, 0xFF, 1 },              /* CG_SQRT_F32 */
   { X64_PF2 | X64_0F | 0x51, 0, CGX_XX, 0xFF, 1 },
   { X64_0F | 0x51, 0, CGX_XX, 0xFF, 0 },
   { X64_0F | 0x53, 0, CGX_XX, 0xFF, 0 },                        /* CG_NEAR_INV_4F32 */
   { X64_0F | 0x52, 0, CGX_XX, 0xFF, 0 },
   { X64_P66 | X64_0F3A | 0x08, 0, CGX_XX, 8, 0 },               /* CG_NEAR_4F32 */
   { X64_P66 | X64_0F3A | 0x08, 0, CGX_XX, 9, 0 },
   { X64_P66 | X64_0F3A | 0x08, 0, CGX_XX, 10, 0 },
   { X64_P66 | X64_0F3A | 0x08, 0, CGX_XX, 11, 0 },
   { X64_P66 | X64_0F3A | 0x0B, 0, CGX_XX, 8, 1 },               /* CG_NEAR_F64 */
   { X64_P66 | X64_0F3A | 0x0B, 0, CGX_XX, 9, 1 },
   { X64_P66 | X64_0F3A | 0x0B, 0, CGX_XX, 10, 1 },
   { X64_P66 | X64_0F3A | 0x0B, 0, CGX_XX, 11, 1 },
   { X64_P66 | X64_0F | 0x57, X64_L, CGX_XX, 0xFF, 1 },          /* CG_NEG_4F64 */
   { X64_P66 | X64_0F38 | 0x20, 0, CGX_XX, 0xFF, 0 },            /* CG_I8_I16 */
   { X64_P66 | X64_0F38 | 0x23, 0, CGX_XX, 0xFF, 0 },
   { X64_P66 | X64_0F38 | 0x25, 0, CGX_XX, 0xFF, 0 },
   { X64_0F | 0x5A, 0, CGX_XX, 0xFF, 0 },                        /* CG_2F32_2F64 */
   { X64_P66 | X64_0F | 0x5A, 0, CGX_XX, 0xFF, 0 },
   { X64_0F | 0x28, 0, CGX_XX, 0xFF, 0 },                        /* CG_LOWER_V256 */
   { X64_P66 | X64_0F3A | 0x39, X64_L, CGX_XX, 1, 0 },
   { X64_P66 | X64_0F | 0x6E, 0, CGX_XG, 0xFF, 0 },              /* CG_BITS_I32_F32 */
   { X64_P66 | X64_0F | 0x6E, X64_W, CGX_XG, 0xFF, 0 },
   { X64_P66 | X64_0F | 0x7E, 0, CGX_GX, 0xFF, 0 },
   { X64_P66 | X64_0F | 0x7E, X64_W, CGX_GX, 0xFF, 0 },
   { X64_PF2 | X64_0F | 0x2A, X64_W, CGX_XG, 0xFF, 1 },          /* CG_I64_F64 */
   { X64_PF2 | X64_0F | 0x2C, 0, CGX_GX, 0xFF, 0 },
   { X64_PF2 | X64_0F | 0x2C, X64_W, CGX_GX, 0xFF, 0 },
   { X64_P66 | X64_0F | 0xD7, 0, CGX_GX, 0xFF, 0 },              /* CG_SIGNS_16I8 */
   { X64_0F | 0x50, 0, CGX_GX, 0xFF, 0 },
   { X64_P66 | X64_0F | 0x50, 0, CGX_GX, 0xFF, 0 }
};

struct cgx_v2_row
{
   uint32_t v2_op;
   uint8_t  v2_width;
   uint8_t  v2_imm;          /* 0xFF: none */
   uint8_t  v2_turns;        /* the operands can change places */
};

#define CGX_CMP(imm, turns) { X64_0F | 0xC2, 0, imm, turns }

static const struct cgx_v2_row cgx_v2_rows[CG_V2_COUNT] =
{
   { X64_P66 | X64_0F | 0xFC, 0, 0xFF, 1 }, { X64_P66 | X64_0F | 0xFD, 0, 0xFF, 1 },          /* CG_ADD_8 */
   { X64_P66 | X64_0F | 0xFE, 0, 0xFF, 1 }, { X64_P66 | X64_0F | 0xD4, 0, 0xFF, 1 },
   { X64_P66 | X64_0F | 0xF8, 0, 0xFF, 0 }, { X64_P66 | X64_0F | 0xF9, 0, 0xFF, 0 },          /* CG_SUB_8 */
   { X64_P66 | X64_0F | 0xFA, 0, 0xFF, 0 }, { X64_P66 | X64_0F | 0xFB, 0, 0xFF, 0 },
   { X64_P66 | X64_0F | 0xD5, 0, 0xFF, 1 }, { X64_P66 | X64_0F38 | 0x40, 0, 0xFF, 1 },        /* CG_MUL_16 */
   { X64_P66 | X64_0F | 0xDB, 0, 0xFF, 1 }, { X64_P66 | X64_0F | 0xDF, 0, 0xFF, 0 },          /* CG_AND_X */
   { X64_P66 | X64_0F | 0xEB, 0, 0xFF, 1 }, { X64_P66 | X64_0F | 0xEF, 0, 0xFF, 1 },
   { X64_P66 | X64_0F | 0xEC, 0, 0xFF, 1 }, { X64_P66 | X64_0F | 0xED, 0, 0xFF, 1 },          /* CG_ADDS_S8 */
   { X64_P66 | X64_0F | 0xDC, 0, 0xFF, 1 }, { X64_P66 | X64_0F | 0xDD, 0, 0xFF, 1 },
   { X64_P66 | X64_0F | 0xE8, 0, 0xFF, 0 }, { X64_P66 | X64_0F | 0xE9, 0, 0xFF, 0 },          /* CG_SUBS_S8 */
   { X64_P66 | X64_0F | 0xD8, 0, 0xFF, 0 }, { X64_P66 | X64_0F | 0xD9, 0, 0xFF, 0 },
   { X64_P66 | X64_0F | 0x74, 0, 0xFF, 1 }, { X64_P66 | X64_0F | 0x75, 0, 0xFF, 1 },          /* CG_EQ_8 */
   { X64_P66 | X64_0F | 0x76, 0, 0xFF, 1 }, { X64_P66 | X64_0F38 | 0x29, 0, 0xFF, 1 },
   { X64_P66 | X64_0F | 0x64, 0, 0xFF, 0 }, { X64_P66 | X64_0F | 0x65, 0, 0xFF, 0 },          /* CG_GT_S8 */
   { X64_P66 | X64_0F | 0x66, 0, 0xFF, 0 }, { X64_P66 | X64_0F38 | 0x37, 0, 0xFF, 0 },
   { X64_P66 | X64_0F38 | 0x38, 0, 0xFF, 1 }, { X64_P66 | X64_0F | 0xEA, 0, 0xFF, 1 },        /* CG_MIN_S8 */
   { X64_P66 | X64_0F38 | 0x39, 0, 0xFF, 1 }, { X64_P66 | X64_0F | 0xDA, 0, 0xFF, 1 },
   { X64_P66 | X64_0F38 | 0x3A, 0, 0xFF, 1 }, { X64_P66 | X64_0F38 | 0x3B, 0, 0xFF, 1 },
   { X64_P66 | X64_0F38 | 0x3C, 0, 0xFF, 1 }, { X64_P66 | X64_0F | 0xEE, 0, 0xFF, 1 },        /* CG_MAX_S8 */
   { X64_P66 | X64_0F38 | 0x3D, 0, 0xFF, 1 }, { X64_P66 | X64_0F | 0xDE, 0, 0xFF, 1 },
   { X64_P66 | X64_0F38 | 0x3E, 0, 0xFF, 1 }, { X64_P66 | X64_0F38 | 0x3F, 0, 0xFF, 1 },
   { X64_P66 | X64_0F38 | 0x00, 0, 0xFF, 0 },                                                 /* CG_BYTES */
   { X64_P66 | X64_0F38 | 0x0C, 0, 0xFF, 0 },                                                 /* CG_WORDS */
   { X64_P66 | X64_0F38 | 0x47, 0, 0xFF, 0 }, { X64_P66 | X64_0F38 | 0x45, 0, 0xFF, 0 },      /* CG_SHL_32 */
   { X64_P66 | X64_0F38 | 0x46, 0, 0xFF, 0 },
   { X64_P66 | X64_0F3A | 0x38, X64_L, 1, 0 },                                                /* CG_JOIN_V256 */
   { X64_P66 | X64_0F | 0x63, 0, 0xFF, 0 },                                                   /* CG_PACKS_S16 */
   { X64_P66 | X64_0F | 0x67, 0, 0xFF, 0 }, { X64_P66 | X64_0F | 0x6B, 0, 0xFF, 0 },
   { X64_P66 | X64_0F38 | 0x2B, 0, 0xFF, 0 }, { X64_P66 | X64_0F | 0xF5, 0, 0xFF, 1 },
   { X64_P66 | X64_0F | 0xE0, 0, 0xFF, 1 }, { X64_P66 | X64_0F | 0xE3, 0, 0xFF, 1 },          /* CG_AVG_U8 */
   /* (of two that are not numbers the first stays: they keep their places) */
   { X64_0F | 0x58, 0, 0xFF, 0 }, { X64_0F | 0x5C, 0, 0xFF, 0 },                              /* CG_FADD_4F32 */
   { X64_0F | 0x59, 0, 0xFF, 0 }, { X64_0F | 0x5E, 0, 0xFF, 0 },
   { X64_P66 | X64_0F | 0x58, X64_L, 0xFF, 0 }, { X64_P66 | X64_0F | 0x5C, X64_L, 0xFF, 0 },  /* CG_FADD_4F64 */
   { X64_P66 | X64_0F | 0x59, X64_L, 0xFF, 0 }, { X64_P66 | X64_0F | 0x5E, X64_L, 0xFF, 0 },
   { X64_P66 | X64_0F | 0x58, 0, 0xFF, 0 }, { X64_P66 | X64_0F | 0x5C, 0, 0xFF, 0 },          /* CG_FADD_2F64 */
   { X64_P66 | X64_0F | 0x59, 0, 0xFF, 0 }, { X64_P66 | X64_0F | 0x5E, 0, 0xFF, 0 },
   { X64_PF3 | X64_0F | 0x58, 0, 0xFF, 0 }, { X64_PF3 | X64_0F | 0x5C, 0, 0xFF, 0 },          /* CG_FADD_F32 */
   { X64_PF3 | X64_0F | 0x59, 0, 0xFF, 0 }, { X64_PF3 | X64_0F | 0x5E, 0, 0xFF, 0 },
   { X64_PF2 | X64_0F | 0x58, 0, 0xFF, 0 }, { X64_PF2 | X64_0F | 0x5C, 0, 0xFF, 0 },          /* CG_FADD_F64 */
   { X64_PF2 | X64_0F | 0x59, 0, 0xFF, 0 }, { X64_PF2 | X64_0F | 0x5E, 0, 0xFF, 0 },
   { X64_P66 | X64_0F | 0x5D, 0, 0xFF, 0 },                                                   /* CG_FMIN_2F64 */
   CGX_CMP(0x1E, 0), CGX_CMP(0x1D, 0), CGX_CMP(0x19, 0), CGX_CMP(0x1A, 0), CGX_CMP(3, 1),     /* CG_OGT_4F32 */
   CGX_CMP(7, 1), CGX_CMP(12, 1), CGX_CMP(8, 1), CGX_CMP(0, 1), CGX_CMP(4, 1),
   CGX_CMP(0x11, 0), CGX_CMP(0x12, 0), CGX_CMP(0x16, 0), CGX_CMP(0x15, 0)                     /* CG_OLT_4F32 */
};

static uint32_t cgx_x_move_op(int type, unsigned int *width)
{
   *width = type == CG_V256 ? X64_L : 0;
   return type == CG_F32 ? X64_PF3 | X64_0F | 0x10 : type == CG_F64 ? X64_PF2 | X64_0F | 0x10 : X64_0F | 0x10;
}

/* A constant after the code, as the operand of an instruction that has tail
 * bytes more after it */
static struct x64_mem cgx_x_number(struct cgx *x, uint32_t list, uint32_t tail)
{
   struct cgx_number_at *num = &x->numbers[x->numbers_size];
   struct x64_mem mem;
   num->num_list  = list;
   num->num_words = 4;
   num->num_symbols = 0;
   num->num_tail  = tail;
   mem.x64_base   = X64_RIP;
   mem.x64_index  = X64_NONE;
   mem.x64_scale  = 0;
   mem.x64_disp   = 0;
   return mem;
}

/* op to, third, the four words there are in the lists from list */
static void cgx_x_op_list(struct cgx *x, uint32_t op, unsigned int width, int to, int third, uint32_t list, uint32_t tail)
{
   const struct x64_mem mem = cgx_x_number(x, list, tail);
   cgx_vrm(x, op, width, to, third, &mem);
   x->numbers[x->numbers_size++].num_at = (uint32_t)x->buf.x64_size - 4;
}

/* op to, third, v: v from where it is */
static void cgx_x_op(struct cgx *x, uint32_t op, unsigned int width, int to, int third, uint32_t v, uint32_t tail)
{
   v = cgx_name(x, v);
   if (cgx_is_const(x, v))
   {
      cgx_x_op_list(x, op, width, to, third, x->f->ins[v].ins_c, tail);
      if (x->f->ins[v].ins_type == CG_V256)
         x->numbers[x->numbers_size - 1].num_words = 8;
   }
   else if (x->val[v].val_at >= CGX_SLOTS)
   {
      const struct x64_mem mem = cgx_slot(x, x->val[v].val_at);
      if (mem.x64_base == X64_XMM && !cgx_evex(op, width))
      {
         /* (none of those that are so has XMM1 for something else) */
         if (third == CGX_X1)
            x->failed = 1;
         cgx_x_slot(x, x->f->ins[v].ins_type, CGX_X1, x->val[v].val_at, 0);
         cgx_vrr(x, op, width, to, third, CGX_X1);
      }
      else if (x->has & CG_HAS_AVX)
         cgx_vrm(x, op, width, to, third, &mem);
      else
      {
         /* (the stack is not where it could be read from right away) */
         unsigned int wide;
         const uint32_t move = cgx_x_move_op(x->f->ins[v].ins_type, &wide);
         cgx_vrm(x, move, wide, CGX_X2, X64_NONE, &mem);
         cgx_vrr(x, op, width, to, third, CGX_X2);
      }
   }
   else
      cgx_vrr(x, op, width, to, third, x->val[v].val_at - CGX_X);
}

/* The operand of an operation: a constant 0 is made and not read */
static int cgx_x_zero(const struct cgx *x, uint32_t v)
{
   const uint32_t *w;
   if (!cgx_is_const(x, v))
      return 0;
   w = x->f->lists + x->f->ins[v].ins_c;
   return !(w[0] | w[1] | w[2] | w[3] | w[4] | w[5] | w[6] | w[7]);
}

/* The register v is in, which is spare when it was in none */
static int cgx_x_reg(struct cgx *x, uint32_t v, int spare)
{
   unsigned int width;
   uint32_t op;

   v = cgx_name(x, v);
   if (cgx_x_zero(x, v))
   {
      cgx_vrr(x, X64_0F | 0x57, 0, spare, spare, spare);
      return spare;
   }
   if (!cgx_is_const(x, v) && x->val[v].val_at < CGX_SLOTS)
      return x->val[v].val_at - CGX_X;
   op = cgx_x_move_op(x->f->ins[v].ins_type, &width);
   cgx_x_op(x, op, width, spare, X64_NONE, v, 0);
   return spare;
}

/* As that, for op, which can have one of the high ones as it is */
static int cgx_x_any(struct cgx *x, uint32_t v, int spare, uint32_t op, unsigned int width)
{
   const uint32_t name = cgx_name(x, v);
   if (!cgx_is_const(x, name) && x->val[name].val_at >= CGX_HIGH && cgx_evex(op, width))
      return (int)(x->val[name].val_at - CGX_HIGH);
   return cgx_x_reg(x, v, spare);
}

/* The location that vector register r is */
static int32_t cgx_x_at(int r)
{
   return r < 16 ? CGX_X + r : CGX_HIGH + r;
}

/* Where v is made by op: its register, a high one too, or XMM0 for the stack */
static int cgx_x_made(const struct cgx *x, uint32_t v, uint32_t op, unsigned int width)
{
   if ((x->val[v].val_flags & CGX_NEED) && x->val[v].val_at >= CGX_HIGH && cgx_evex(op, width))
      return (int)(x->val[v].val_at - CGX_HIGH);
   return cgx_x_to(x, v);
}

static void cgx_x_mov(struct cgx *x, unsigned int width, int to, int from)
{
   if (to == from)
      return;
   if (from & 8 && !(to & 8))
      /* (the other way around is a byte shorter) */
      cgx_vrr(x, X64_0F | 0x29, width & X64_L, from, X64_NONE, to);
   else
      cgx_vrr(x, X64_0F | 0x28, width & X64_L, to, X64_NONE, from);
}

/* Where v is made: its register, or XMM0 for the stack */
static int cgx_x_to(const struct cgx *x, uint32_t v)
{
   const int32_t at = x->val[v].val_at;
   return (x->val[v].val_flags & CGX_NEED) && at >= CGX_X && at < CGX_SLOTS ? (int)at - CGX_X : CGX_X0;
}

static void cgx_x_slot(struct cgx *x, int type, int r, int32_t slot, int store)
{
   const struct x64_mem mem = cgx_slot(x, slot);
   unsigned int width;
   const uint32_t op = cgx_x_move_op(type, &width);
   cgx_vrm(x, op + (uint32_t)store, width, r, X64_NONE, &mem);
}

static void cgx_x_put(struct cgx *x, uint32_t v)
{
   if ((x->val[v].val_flags & CGX_NEED) && x->val[v].val_at >= CGX_SLOTS)
      cgx_x_slot(x, x->f->ins[v].ins_type, CGX_X0, x->val[v].val_at, 1);
}

static void cgx_vector_load(struct cgx *x, const struct cg_ins *ins, int to)
{
   const struct x64_mem mem = cgx_mem(x, ins->ins_a);
   unsigned int width;
   const uint32_t op = cgx_x_move_op(ins->ins_type, &width);
   cgx_vrm(x, op, width, to, X64_NONE, &mem);
}

static void cgx_vector_store(struct cgx *x, const struct cg_ins *ins)
{
   const struct x64_mem mem = cgx_mem(x, ins->ins_a);
   unsigned int width;
   const uint32_t op = cgx_x_move_op(ins->ins_type, &width);
   const int r = cgx_x_any(x, ins->ins_b, CGX_X1, op + 1, width);
   cgx_vrm(x, op + 1, width, r, X64_NONE, &mem);
}

/* Compares for a CG_FCMP or CG_VTEST, and says which condition it is then */
static int cgx_vector_flags(struct cgx *x, const struct cg_ins *ins)
{
   static const unsigned char conds[] = { CG_UGT, CG_UGE, CG_ULT, CG_ULE, 10, 11, CG_NE, CG_EQ, CG_EQ, CG_NE };
   const int a = cgx_x_reg(x, ins->ins_a, CGX_X0);

   if (ins->ins_op == CG_VTEST)
   {
      const unsigned int width = x->f->ins[cgx_name(x, ins->ins_a)].ins_type == CG_V256 ? X64_L : 0;
      if (ins->ins_aux)
      {
         cgx_vrr(x, X64_P66 | X64_0F | 0x76, width, CGX_X1, CGX_X1, CGX_X1);
         cgx_vrr(x, X64_P66 | X64_0F38 | 0x17, width, a, X64_NONE, CGX_X1);
         return CG_ULT;
      }
      cgx_vrr(x, X64_P66 | X64_0F38 | 0x17, width, a, X64_NONE, a);
      return CG_EQ;
   }
   cgx_x_op(x, (x->f->ins[ins->ins_a].ins_type == CG_F64 ? X64_P66 : 0) | X64_0F | 0x2E, 0, a, X64_NONE, ins->ins_b, 0);
   return conds[ins->ins_aux];
}

/* to: of the kind that it gives */
static void cgx_v1(struct cgx *x, const struct cg_ins *ins, int to)
{
   const struct cgx_v1_row *row = &cgx_v1_rows[ins->ins_aux];
   const uint32_t tail = row->v1_imm != 0xFF;

   if (ins->ins_aux == CG_NEG_4F64)
   {
      /* The highest bit of each 64: all of them, moved up */
      const int r = cgx_x_reg(x, ins->ins_a, CGX_X0);
      cgx_vrr(x, X64_P66 | X64_0F | 0x76, X64_L, CGX_X1, CGX_X1, CGX_X1);
      cgx_vrr(x, X64_P66 | X64_0F | 0x73, X64_L, 6, CGX_X1, CGX_X1);
      x64_byte(&x->buf, 63);
      cgx_vrr(x, row->v1_op, row->v1_width, to, CGX_X1, r);
      return;
   }
   if (ins->ins_aux == CG_LOWER_V256 || ins->ins_aux == CG_UPPER_V256)
   {
      const int r = cgx_x_reg(x, ins->ins_a, CGX_X0);
      if (ins->ins_aux == CG_LOWER_V256)
         cgx_x_mov(x, 0, to, r);
      else
      {
         /* (the one it comes from is where others have the one it goes to) */
         cgx_vrr(x, row->v1_op, row->v1_width, r, X64_NONE, to);
         x64_byte(&x->buf, 1);
      }
      return;
   }
   if (row->v1_way == CGX_XG)
   {
      const int r = cgx_reg(x, ins->ins_a, CGX_T0);
      if (row->v1_same)
      {
         /* (nothing is waited for that is not wanted) */
         const int none = x->has & CG_HAS_AVX ? CGX_X1 : to;
         cgx_vrr(x, X64_0F | 0x57, 0, none, none, none);
         cgx_vrr(x, row->v1_op, row->v1_width, to, none, r);
      }
      else
         cgx_vrr(x, row->v1_op, row->v1_width, to, X64_NONE, r);
   }
   else if (row->v1_way == CGX_GX)
   {
      const int r = cgx_x_reg(x, ins->ins_a, CGX_X0);
      if ((row->v1_op & 0xFF) == 0x7E)
         cgx_vrr(x, row->v1_op, row->v1_width, r, X64_NONE, to);
      else
         cgx_vrr(x, row->v1_op, row->v1_width, to, X64_NONE, r);
   }
   else if (row->v1_same)
   {
      const int r = cgx_x_reg(x, ins->ins_a, CGX_X0);
      cgx_vrr(x, row->v1_op, row->v1_width, to, r, r);
   }
   else if (cgx_x_zero(x, cgx_name(x, ins->ins_a)))
      cgx_vrr(x, row->v1_op, row->v1_width | (ins->ins_type == CG_V256 ? X64_L : 0), to, X64_NONE, cgx_x_reg(x, ins->ins_a, CGX_X0));
   else
      cgx_x_op(x, row->v1_op, row->v1_width | (ins->ins_type == CG_V256 ? X64_L : 0), to, X64_NONE, ins->ins_a, tail);
   if (tail)
      x64_byte(&x->buf, row->v1_imm);
}

/* Without AVX there are eight ways to compare. The others are those with the
 * operands turned around, or two of them */
static void cgx_sse_compare(struct cgx *x, const struct cg_ins *ins, int to)
{
   static const uint8_t how[]  = { 1, 2, 6, 5, 3, 7, 4, 0, 0, 4, 1, 2, 6, 5 };
   const int which   = ins->ins_aux - CG_OGT_4F32;
   const int turned  = which < 4;
   const uint32_t op = X64_0F | 0xC2;
   const int ra      = cgx_x_reg(x, turned ? ins->ins_b : ins->ins_a, CGX_X0);

   if (ins->ins_aux == CG_ONE_4F32 || ins->ins_aux == CG_UEQ_4F32)
   {
      const int rb = cgx_x_reg(x, ins->ins_b, CGX_X1);
      cgx_vrr(x, op, 0, CGX_X2, ra, rb);
      x64_byte(&x->buf, how[which]);
      cgx_vrr(x, op, 0, CGX_X0, ra, rb);
      x64_byte(&x->buf, ins->ins_aux == CG_ONE_4F32 ? 7 : 3);
      cgx_vrr(x, X64_0F | (ins->ins_aux == CG_ONE_4F32 ? 0x54 : 0x56), 0, CGX_X0, CGX_X0, CGX_X2);
      cgx_x_mov(x, 0, to, CGX_X0);
      return;
   }
   cgx_vrr(x, op, 0, to, ra, cgx_x_reg(x, turned ? ins->ins_a : ins->ins_b, CGX_X1));
   x64_byte(&x->buf, how[which]);
}

static void cgx_v2(struct cgx *x, const struct cg_ins *ins, int to)
{
   const struct cgx_v2_row *row = &cgx_v2_rows[ins->ins_aux];
   const uint32_t tail = row->v2_imm != 0xFF;
   const unsigned int width = row->v2_width | (ins->ins_type == CG_V256 ? X64_L : 0);
   uint32_t a = cgx_name(x, ins->ins_a), b = cgx_name(x, ins->ins_b);
   int ra;

   if (row->v2_turns && (cgx_is_const(x, a) || (!cgx_is_const(x, b) && x->val[a].val_at >= CGX_SLOTS)))
   {
      const uint32_t swap = a;
      a = b;
      b = swap;
   }
   if (!(x->has & CG_HAS_AVX))
   {
      if (ins->ins_aux >= CG_OGT_4F32)
      {
         cgx_sse_compare(x, ins, to);
         return;
      }
      if ((ins->ins_aux >= CG_SHL_32 && ins->ins_aux <= CG_ASHR_32) || ins->ins_aux == CG_GT_S64 || ins->ins_aux == CG_WORDS)
      {
         x->failed = 1;
         return;
      }
      if (row->v2_turns && !cgx_is_const(x, b) && x->val[b].val_at == CGX_X + to)
      {
         const uint32_t swap = a;
         a = b;
         b = swap;
      }
   }
   else if (ins->ins_aux >= CG_SHL_32 && ins->ins_aux <= CG_ASHR_32 && !(x->has & CG_HAS_AVX2))
   {
      x->failed = 1;
      return;
   }
   if (ins->ins_aux == CG_XOR_X && !cgx_is_const(x, a) && cgx_is_const(x, b))
   {
      const uint32_t *w = x->f->lists + x->f->ins[b].ins_c;
      if ((w[0] & w[1] & w[2] & w[3]) == 0xFFFFFFFFu && (ins->ins_type != CG_V256 || (w[4] & w[5] & w[6] & w[7]) == 0xFFFFFFFFu))
      {
         /* All bits the other way: made here too */
         ra = cgx_x_any(x, a, CGX_X0, row->v2_op, width);
         cgx_vrr(x, X64_P66 | X64_0F | 0x76, width, CGX_X1, CGX_X1, CGX_X1);
         cgx_vrr(x, row->v2_op, width, to, CGX_X1, ra);
         return;
      }
   }
   ra = cgx_x_any(x, a, CGX_X0, row->v2_op, width);
   if (cgx_x_zero(x, b))
      cgx_vrr(x, row->v2_op, width, to, ra, cgx_x_reg(x, b, CGX_X1));
   else
      cgx_x_op(x, row->v2_op, width, to, ra, b, tail);
   if (tail)
      x64_byte(&x->buf, row->v2_imm);
}

static void cgx_fma(struct cgx *x, const struct cg_ins *ins, int to)
{
   const uint32_t c = cgx_name(x, ins->ins_c);
   const unsigned int width = (ins->ins_type == CG_V256 ? X64_L : 0) | (ins->ins_aux ? 0 : X64_W);
   const uint32_t one = ins->ins_type == CG_F32 || ins->ins_type == CG_F64;   /* only the first */
   const uint32_t op  = X64_P66 | X64_0F38;
   uint32_t a = cgx_name(x, ins->ins_a), b = cgx_name(x, ins->ins_b);
   int ra, rb;

   if (cgx_is_const(x, a) || x->val[a].val_at != cgx_x_at(to))
   {
      const uint32_t swap = a;
      a = b;
      b = swap;
   }
   if (!cgx_is_const(x, a) && x->val[a].val_at == cgx_x_at(to) && !(!cgx_is_const(x, c) && x->val[c].val_at == cgx_x_at(to)))
   {
      /* to = b * to + c */
      rb = cgx_x_any(x, b, CGX_X0, op | 0xA8, width);
      if (cgx_x_zero(x, c))
         cgx_vrr(x, op | (0xA8 + one), width, to, rb, cgx_x_reg(x, c, CGX_X1));
      else
         cgx_x_op(x, op | (0xA8 + one), width, to, rb, c, 0);
      return;
   }
   /* to = a * b + to */
   ra = cgx_x_any(x, a, CGX_X0, op | 0xA8, width);
   if (!cgx_is_const(x, c) && x->val[c].val_at == cgx_x_at(to))
   {
      rb = cgx_x_any(x, b, CGX_X1, op | 0xA8, width);
      cgx_vrr(x, op | (0xB8 + one), width, to, ra, rb);
      return;
   }
   if (ra == to || to == CGX_X0)
   {
      /* (it is made in XMM1, not where one of them is) */
      cgx_x_mov(x, width, CGX_X1, cgx_x_reg(x, c, CGX_X1));
      if (cgx_x_zero(x, b))
      {
         x->failed = 1;
         return;
      }
      cgx_x_op(x, op | (0xB8 + one), width, CGX_X1, ra, b, 0);
      cgx_x_mov(x, width, to, CGX_X1);
      return;
   }
   if (!cgx_is_const(x, b) && x->val[b].val_at == cgx_x_at(to))
   {
      x->failed = 1;
      return;
   }
   rb = cgx_x_any(x, b, CGX_X1, op | 0xA8, width);
   cgx_x_mov(x, width, to, cgx_x_reg(x, c, to));
   cgx_vrr(x, op | (0xB8 + one), width, to, ra, rb);
}

/* The bytes of an instruction's list */
static uint8_t cgx_x_byte(const struct cgx *x, const struct cg_ins *ins, uint32_t i)
{
   return (uint8_t)(x->f->lists[ins->ins_c + i / 4] >> (i % 4 * 8));
}

static int cgx_x_fits(const struct cgx *x, const struct cg_ins *ins, uint32_t i, uint32_t byte)
{
   const uint8_t has = cgx_x_byte(x, ins, i);
   return has == byte || has == CG_ANY;
}

/* Which 32 bits each 32 bits of it are, 0-7, -1 when some are not that */
static int cgx_x_words(const struct cgx *x, const struct cg_ins *ins, int *words)
{
   uint32_t i, k;
   for (i = 0; i < 4; i++)
   {
      words[i] = -1;
      for (k = 0; k < 4; k++)
      {
         const uint8_t byte = cgx_x_byte(x, ins, i * 4 + k);
         if (byte == CG_ANY)
            continue;
         if (byte >= 32 || (byte & 3) != k || (words[i] >= 0 && words[i] != byte / 4))
            return 0;
         words[i] = byte / 4;
      }
      if (words[i] < 0)
         words[i] = (int)i;
   }
   return 1;
}

static void cgx_shuffle(struct cgx *x, const struct cg_ins *ins, int to)
{
   static const uint32_t low[]  = { 0x60, 0x61, 0x62, 0x6C };
   static const uint32_t high[] = { 0x68, 0x69, 0x6A, 0x6D };
   const uint32_t a = ins->ins_a, b = ins->ins_b;
   uint32_t i, k, w;
   int words[4], ra;

   if (b == CG_NO)
   {
      if (cgx_x_words(x, ins, words) && words[0] < 4 && words[1] < 4 && words[2] < 4 && words[3] < 4)
      {
         if (cgx_x_zero(x, cgx_name(x, a)))
            cgx_x_mov(x, 0, to, cgx_x_reg(x, a, to));
         else
         {
            cgx_x_op(x, X64_P66 | X64_0F | 0x70, 0, to, X64_NONE, a, 1);
            x64_byte(&x->buf, (unsigned int)(words[0] | (words[1] << 2) | (words[2] << 4) | (words[3] << 6)));
         }
         return;
      }
      /* (CG_ANY has its highest bit set: 0) */
      ra = cgx_x_any(x, a, CGX_X0, X64_P66 | X64_0F38 | 0x00, 0);
      cgx_x_op_list(x, X64_P66 | X64_0F38 | 0x00, 0, to, ra, ins->ins_c, 0);
      return;
   }

   /* One after the other, from somewhere in the middle */
   for (w = 0; w < 2; w++)
   {
      const uint32_t first = w ? b : a, second = w ? a : b;
      for (k = 1; k < 16; k++)
      {
         for (i = 0; i < 16 && cgx_x_fits(x, ins, i, w ? (k + i) ^ 16 : k + i); i++)
            ;
         if (i == 16)
         {
            ra = cgx_x_any(x, second, CGX_X0, X64_P66 | X64_0F3A | 0x0F, 0);
            cgx_vrr(x, X64_P66 | X64_0F3A | 0x0F, 0, to, ra, cgx_x_any(x, first, CGX_X1, X64_P66 | X64_0F3A | 0x0F, 0));
            x64_byte(&x->buf, k);
            return;
         }
      }
      /* By turns */
      for (k = 0; k < 4; k++)
      {
         const uint32_t each = 1u << k;
         uint32_t half;
         for (half = 0; half < 16; half += 8)
         {
            for (i = 0; i < 16; i++)
            {
               const uint32_t part = i / each;
               const uint32_t from = half + part / 2 * each + i % each + ((part & 1) ? 16 : 0);
               if (!cgx_x_fits(x, ins, i, w ? from ^ 16 : from))
                  break;
            }
            if (i == 16)
            {
               const uint32_t op = X64_P66 | X64_0F | (half ? high[k] : low[k]);
               ra = cgx_x_any(x, first, CGX_X0, op, 0);
               cgx_vrr(x, op, 0, to, ra, cgx_x_any(x, second, CGX_X1, op, 0));
               return;
            }
         }
      }
   }
   if (cgx_x_words(x, ins, words))
      for (w = 0; w < 2; w++)
      {
         const int turn = w ? 4 : 0;
         for (i = 0; i < 4; i++)
            if ((words[i] ^ turn) / 4 != (int)i / 2)
               break;
         if (i == 4)
         {
            /* Two of one, and two of the other */
            ra = cgx_x_any(x, w ? b : a, CGX_X0, X64_0F | 0xC6, 0);
            cgx_vrr(x, X64_0F | 0xC6, 0, to, ra, cgx_x_any(x, w ? a : b, CGX_X1, X64_0F | 0xC6, 0));
            x64_byte(&x->buf, (unsigned int)((words[0] & 3) | ((words[1] & 3) << 2) | ((words[2] & 3) << 4) | ((words[3] & 3) << 6)));
            return;
         }
      }
   /* What is of each, and both together */
   ra = cgx_x_any(x, a, CGX_X0, X64_P66 | X64_0F38 | 0x00, 0);
   cgx_x_op_list(x, X64_P66 | X64_0F38 | 0x00, 0, CGX_X0, ra, ins->ins_c + 4, 0);
   ra = cgx_x_any(x, b, CGX_X1, X64_P66 | X64_0F38 | 0x00, 0);
   cgx_x_op_list(x, X64_P66 | X64_0F38 | 0x00, 0, CGX_X1, ra, ins->ins_c + 8, 0);
   cgx_vrr(x, X64_P66 | X64_0F | 0xEB, 0, to, CGX_X0, CGX_X1);
}

static void cgx_vpart(struct cgx *x, const struct cg_ins *ins, int to)
{
   static const uint32_t parts[] = { X64_P66 | X64_0F3A | 0x14, X64_P66 | X64_0F | 0xC5, X64_P66 | X64_0F3A | 0x16, X64_P66 | X64_0F3A | 0x16 };
   const int r = cgx_x_reg(x, ins->ins_a, CGX_X0);
   const int which = ins->ins_aux >> 4;
   if (which == 1)
      cgx_vrr(x, parts[which], 0, to, X64_NONE, r);
   else
      cgx_vrr(x, parts[which], which == 3 ? X64_W : 0, r, X64_NONE, to);
   x64_byte(&x->buf, ins->ins_aux & 15u);
}

static void cgx_vx(struct cgx *x, const struct cg_ins *ins, int to)
{
   const struct cgx_vx_row *row = &cgx_vx_rows[ins->ins_aux];
   unsigned int width = row->vx_width | (ins->ins_type == CG_V256 ? X64_L : 0);

   if (ins->ins_aux == CG_VX_DOT_U8S8 && (x->has & CG_HAS_VNNI))
      width |= X64_EVEX;
   if (row->vx_own)
   {
      const uint32_t c = cgx_name(x, ins->ins_c);
      const int b = cgx_x_any(x, ins->ins_b, CGX_X1, row->vx_op, width);
      /* (what it goes to is not to be what is read after it) */
      const int own = to == b || (!cgx_is_const(x, c) && x->val[c].val_at == cgx_x_at(to)) ? CGX_X0 : to;
      cgx_x_mov(x, 0, own, cgx_x_reg(x, ins->ins_a, own));
      cgx_x_op(x, row->vx_op, width, own, b, c, row->vx_imm);
      if (row->vx_imm)
         x64_byte(&x->buf, ins->ins_count);
      cgx_x_mov(x, 0, to, own);
      return;
   }
   if (ins->ins_b == CG_NO)
      cgx_x_op(x, row->vx_op, width, to, X64_NONE, ins->ins_a, row->vx_imm);
   else
      cgx_x_op(x, row->vx_op, width, to, cgx_x_any(x, ins->ins_a, CGX_X0, row->vx_op, width), ins->ins_b, row->vx_imm);
   if (row->vx_imm)
      x64_byte(&x->buf, ins->ins_count);
}

static void cgx_vector(struct cgx *x, uint32_t v, int to)
{
   static const struct { uint32_t shift_op; int shift_digit; } shifts[] =
   {
      { 0x71, 2 }, { 0x71, 4 }, { 0x71, 6 }, { 0x72, 2 }, { 0x72, 4 }, { 0x72, 6 }, { 0x73, 2 }, { 0x73, 6 }, { 0x73, 3 }, { 0x73, 7 }
   };
   const struct cg_ins *ins = &x->f->ins[v];
   const unsigned int width = ins->ins_type == CG_V256 ? X64_L : 0;
   int ra, rb;

   switch (ins->ins_op)
   {
      case CG_V1:
         cgx_v1(x, ins, to);
         break;
      case CG_V2:
         cgx_v2(x, ins, to);
         break;
      case CG_VSHIFT:
         ra = cgx_x_any(x, ins->ins_a, CGX_X0, X64_P66 | X64_0F | shifts[ins->ins_aux].shift_op, width);
         if (x->has & CG_HAS_AVX)
            cgx_vrr(x, X64_P66 | X64_0F | shifts[ins->ins_aux].shift_op, width, shifts[ins->ins_aux].shift_digit, to, ra);
         else
         {
            cgx_x_mov(x, 0, to, ra);
            x64_rr(&x->buf, X64_P66 | X64_0F | shifts[ins->ins_aux].shift_op, 0, shifts[ins->ins_aux].shift_digit, to);
         }
         x64_byte(&x->buf, ins->ins_b);
         break;
      case CG_VINSERT:
      {
         static const uint32_t parts[] = { X64_P66 | X64_0F3A | 0x20, X64_P66 | X64_0F | 0xC4, X64_P66 | X64_0F3A | 0x22, X64_P66 | X64_0F3A | 0x22 };
         const int r = cgx_reg(x, ins->ins_b, CGX_T0);
         ra = cgx_x_reg(x, ins->ins_a, CGX_X0);
         if (!(x->has & CG_HAS_AVX))
         {
            cgx_x_mov(x, 0, to, ra);
            ra = X64_NONE;
         }
         cgx_vrr(x, parts[ins->ins_aux >> 4], ins->ins_aux >> 4 == 3 ? X64_W : 0, to, ra, r);
         x64_byte(&x->buf, ins->ins_aux & 15u);
         break;
      }
      case CG_VX:
         cgx_vx(x, ins, to);
         break;
      case CG_VTABLE:
         /* Both halves of the table are 64 bytes */
         ra = cgx_x_reg(x, ins->ins_a, CGX_X1);
         cgx_x_op_list(x, X64_0F | 0x10, X64_EVEX | X64_LL, CGX_X0, X64_NONE, ins->ins_c, 0);
         x->numbers[x->numbers_size - 1].num_words = 16;
         cgx_x_op_list(x, X64_P66 | X64_0F38 | 0x7E, X64_EVEX | X64_LL, CGX_X0, ra, ins->ins_c + 16, 0);
         x->numbers[x->numbers_size - 1].num_words = 16;
         cgx_x_mov(x, 0, to, CGX_X0);
         break;
      case CG_FMA:
         cgx_fma(x, ins, to);
         break;
      case CG_VBLEND:
         /* The mask is an operand of its own, a register always */
         if (cgx_x_zero(x, cgx_name(x, ins->ins_b)) && !ins->ins_aux)
         {
            ra = cgx_x_any(x, ins->ins_a, CGX_X0, X64_P66 | X64_0F | 0xDF, width);
            cgx_x_op(x, X64_P66 | X64_0F | 0xDF, width, to, ra, ins->ins_c, 0);
            break;
         }
         if ((x->has & CG_HAS_AVX512) && !ins->ins_aux)
         {
            /* VPTERNLOGD, what it goes to being the mask: 0xCA is b where it is
             * set and c where it is not */
            const uint32_t op = X64_P66 | X64_0F3A | 0x25;
            const uint32_t c  = cgx_name(x, ins->ins_c);
            const int own     = (!cgx_is_const(x, c) && x->val[c].val_at == cgx_x_at(to))
               || (!cgx_is_const(x, cgx_name(x, ins->ins_b)) && x->val[cgx_name(x, ins->ins_b)].val_at == cgx_x_at(to)) ? CGX_X0 : to;
            cgx_x_mov(x, width, own, cgx_x_reg(x, ins->ins_a, own));
            rb = cgx_x_any(x, ins->ins_b, CGX_X1, op, X64_EVEX);
            cgx_x_op(x, op, width | X64_EVEX, own, rb, c, 1);
            x64_byte(&x->buf, 0xCA);
            cgx_x_mov(x, width, to, own);
            break;
         }
         if (!cgx_is_const(x, cgx_name(x, ins->ins_b)) && x->val[cgx_name(x, ins->ins_b)].val_at >= CGX_HIGH)
         {
            /* The highest bit of each to K1, and by that */
            ra = cgx_x_reg(x, ins->ins_a, CGX_X0);
            cgx_vrr(x, X64_PF3 | X64_0F38 | 0x29, width | X64_EVEX, 1, X64_NONE, ra);
            rb = cgx_x_any(x, ins->ins_c, CGX_X1, X64_P66 | X64_0F38 | 0x66, X64_EVEX);
            cgx_x_op(x, X64_P66 | X64_0F38 | 0x66, width | X64_EVEX | X64_K1, to, rb, ins->ins_b, 0);
            break;
         }
         ra = cgx_x_reg(x, ins->ins_a, CGX_X0);
         rb = cgx_x_reg(x, ins->ins_c, CGX_X1);
         if (!(x->has & CG_HAS_AVX))
         {
            /* ((b ^ c) & a) ^ c */
            cgx_x_mov(x, 0, CGX_X2, cgx_x_reg(x, ins->ins_b, CGX_X2));
            cgx_vrr(x, X64_P66 | X64_0F | 0xEF, 0, CGX_X2, CGX_X2, rb);
            cgx_vrr(x, X64_P66 | X64_0F | 0xDB, 0, CGX_X2, CGX_X2, ra);
            cgx_vrr(x, X64_P66 | X64_0F | 0xEF, 0, CGX_X2, CGX_X2, rb);
            cgx_x_mov(x, 0, to, CGX_X2);
            break;
         }
         cgx_x_op(x, X64_P66 | X64_0F3A | 0x4C, width, to, rb, ins->ins_b, 1);
         x64_byte(&x->buf, (unsigned int)ra << 4);
         break;
      case CG_VSHUF:
         cgx_shuffle(x, ins, to);
         break;
      case CG_SELECT:
      {
         const int cond = cgx_condition(x, ins->ins_a);
         size_t at;
         /* Around one of them, when it is the other */
         rb = cgx_x_reg(x, ins->ins_b, CGX_X0);
         ra = cgx_x_reg(x, ins->ins_c, CGX_X1);
         cgx_x_mov(x, width, CGX_X0, rb);
         x64_byte(&x->buf, 0x70u | (unsigned int)cond);
         at = x->buf.x64_size;
         x64_byte(&x->buf, 0);
         cgx_x_mov(x, width, CGX_X0, ra);
         if (at < x->buf.x64_room)
            x->buf.x64_code[at] = (uint8_t)(x->buf.x64_size - at - 1);
         cgx_x_mov(x, width, to, CGX_X0);
         break;
      }
      default:
         x->failed = 1;
         break;
   }
}

/* Where instruction v, which gives a vector, can make it at once: cgx_x_made,
 * for those that write there only when they have read all */
static int cgx_vector_to(const struct cgx *x, uint32_t v)
{
   const struct cg_ins *ins = &x->f->ins[v];
   const unsigned int width = ins->ins_type == CG_V256 ? X64_L : 0;

   switch (ins->ins_op)
   {
      case CG_V1:
         if (ins->ins_aux == CG_UPPER_V256 || cgx_v1_rows[ins->ins_aux].v1_way != CGX_XX)
            break;
         return cgx_x_made(x, v, cgx_v1_rows[ins->ins_aux].v1_op, cgx_v1_rows[ins->ins_aux].v1_width);
      case CG_V2:
         return cgx_x_made(x, v, cgx_v2_rows[ins->ins_aux].v2_op, width);
      case CG_VSHIFT:
      case CG_VSHUF:
      case CG_FMA:
         return cgx_x_made(x, v, X64_0F | 0x28, width);
      case CG_VBLEND:
         if (!ins->ins_aux)
            return cgx_x_made(x, v, X64_0F | 0x28, width);
         break;
   }
   return cgx_x_to(x, v);
}

/* The visits that begin at instruction v. What it gives is to go to the
 * place that is returned too, CGX_NONE: nowhere */
static int32_t cgx_visit_begin(struct cgx *x, uint32_t v)
{
   int32_t made = CGX_NONE;
   for (; x->visits_now < x->visits_size && x->visits[x->visits_now].vis_ins <= v; x->visits_now++)
   {
      struct cgx_visit *visit = &x->visits[x->visits_now];
      struct cgx_value *val = &x->val[visit->vis_value];
      const int32_t slot = val->val_at;
      if (visit->vis_at < 0)
         continue;
      if (visit->vis_made)
         made = slot;
      else
         cgx_move_one(x, x->f->ins[visit->vis_value].ins_type, visit->vis_at, slot);
      val->val_at    = visit->vis_at;
      visit->vis_at  = slot;
      visit->vis_ins = x->visits_open;
      x->visits_open = x->visits_now;
   }
   return made;
}

static void cgx_visit_store(struct cgx *x, uint32_t v, int32_t slot)
{
   cgx_move_one(x, x->f->ins[v].ins_type, slot, x->val[v].val_at);
}

/* Those that are over after instruction v */
static void cgx_visit_end(struct cgx *x, uint32_t v)
{
   uint32_t i = x->visits_open, *from = &x->visits_open;
   while (i != CG_NO)
   {
      struct cgx_visit *visit = &x->visits[i];
      i = visit->vis_ins;
      if (visit->vis_to > v * 2 + 1)
      {
         from = &visit->vis_ins;
         continue;
      }
      x->val[visit->vis_value].val_at = visit->vis_at;
      *from = i;
   }
}

/* What does nothing, as few instructions as it can be, up to where a loop is
 * best begun: it is read by as much at once */
static void cgx_nothing(struct cgx *x)
{
   uint32_t left = (uint32_t)(0 - x->buf.x64_size) & (CGX_LOOP - 1);
   while (left)
   {
      /* 66, more often than not, 0F 1F /0 with the longest address */
      static const uint8_t nops[9][9] =
      {
         { 0x90 }, { 0x66, 0x90 }, { 0x0F, 0x1F, 0x00 }, { 0x0F, 0x1F, 0x40, 0 }, { 0x0F, 0x1F, 0x44, 0, 0 },
         { 0x66, 0x0F, 0x1F, 0x44, 0, 0 }, { 0x0F, 0x1F, 0x80, 0, 0, 0, 0 }, { 0x0F, 0x1F, 0x84, 0, 0, 0, 0, 0 },
         { 0x66, 0x0F, 0x1F, 0x84, 0, 0, 0, 0, 0 }
      };
      const uint32_t now = left > 9 ? 9 : left;
      uint32_t i;
      for (i = 0; i < now; i++)
         x64_byte(&x->buf, nops[now - 1][i]);
      left -= now;
   }
}

static void cgx_align(struct cgx *x)
{
   struct cgx_fixup *fix = &x->fixups[x->fixups_size++];
   fix->fix_at    = (uint32_t)x->buf.x64_size;
   fix->fix_block = CG_NO;
   cgx_nothing(x);
   fix->fix_size  = (uint32_t)x->buf.x64_size - fix->fix_at;
   fix->fix_now   = fix->fix_size;
}

/* How many of the jumps and gaps are before at */
static uint32_t cgx_rank(const struct cgx *x, uint32_t at)
{
   uint32_t low = 0, high = x->fixups_size;
   while (low < high)
   {
      const uint32_t mid = low + (high - low) / 2;
      if (x->fixups[mid].fix_at < at)
         low = mid + 1;
      else
         high = mid;
   }
   return low;
}

/* Where what was at is, when rank of the jumps and gaps are before it */
static uint32_t cgx_moved(const struct cgx *x, uint32_t at, uint32_t rank)
{
   return rank ? at - (uint32_t)x->fixups[rank - 1].fix_sum : at;
}

/* Jumps get their distance, in one byte where it fits: the code is moved
 * together, within itself, and what was said of places in it is made true
 * again */
static void cgx_squeeze(struct cgx *x)
{
   struct cg_function *f = x->f;
   const uint32_t size = (uint32_t)x->buf.x64_size;
   uint8_t *code = x->buf.x64_code;
   uint32_t from = 0, to = 0, i;
   /* (or it is asked for again, with more room: how much is still said) */
   const int whole = size <= x->buf.x64_room;
   int more, turns;

   for (i = 0; i < x->fixups_size; i++)
   {
      struct cgx_fixup *fix = &x->fixups[i];
      fix->fix_sum = 0;
      if (fix->fix_block == CG_NO)
         continue;
      fix->fix_rank = cgx_rank(x, fix->fix_to);
      /* (a gap with nothing in it yet is before the loop too) */
      if (fix->fix_rank < x->fixups_size)
      {
         const struct cgx_fixup *gap = &x->fixups[fix->fix_rank];
         if (gap->fix_at == fix->fix_to && gap->fix_block == CG_NO && !gap->fix_size)
            fix->fix_rank++;
      }
      /* (to what comes next anyway) */
      if (fix->fix_rank == i + 1 && fix->fix_to == fix->fix_at + fix->fix_size)
         fix->fix_now = 0;
   }

   for (more = 1, turns = 0; more && turns < 4; turns++)
   {
      int32_t sum = 0;
      for (i = 0; i < x->fixups_size; i++)
      {
         struct cgx_fixup *fix = &x->fixups[i];
         fix->fix_sum = sum;
         /* a gap can be as large as any, once it is somewhere else */
         sum += (int32_t)fix->fix_size - (int32_t)(fix->fix_block == CG_NO ? CGX_LOOP - 1 : fix->fix_now);
      }
      for (more = 0, i = 0; i < x->fixups_size; i++)
      {
         struct cgx_fixup *fix = &x->fixups[i];
         int32_t far_off, least;
         if (fix->fix_block == CG_NO || fix->fix_now <= 2)
            continue;
         least = fix->fix_rank < x->fixups_size ? x->fixups[fix->fix_rank].fix_sum : sum;
         if (fix->fix_rank > i)
            far_off = (int32_t)(fix->fix_to - (fix->fix_at + fix->fix_size))
               - (least - (fix->fix_sum + (int32_t)(fix->fix_size - fix->fix_now)));
         else
            far_off = (int32_t)(fix->fix_at - fix->fix_to) - (fix->fix_sum - least) + 2 - 1;
         if (far_off <= 127)
         {
            fix->fix_now = 2;
            more         = 1;
         }
      }
   }

   for (i = 0; i < x->fixups_size; i++)
   {
      struct cgx_fixup *fix = &x->fixups[i];
      const uint32_t part = fix->fix_at - from;
      if (whole && to != from)
         memmove(code + to, code + from, part);
      to   += part;
      from += part + fix->fix_size;
      x->buf.x64_size = to;
      if (fix->fix_block == CG_NO)
      {
         cgx_nothing(x);
         fix->fix_now = (uint32_t)x->buf.x64_size - to;
      }
      else if (whole && fix->fix_now == 2)
         code[to] = (uint8_t)(fix->fix_cond < 0 ? 0xEB : 0x70 | fix->fix_cond);
      else if (whole && fix->fix_now && to != fix->fix_at)
         memmove(code + to, code + fix->fix_at, fix->fix_size);
      to          += fix->fix_now;
      fix->fix_sum = (int32_t)(from - to);
   }
   if (whole && to != from)
      memmove(code + to, code + from, size - from);
   x->buf.x64_size = to + (size - from);

   for (i = 0; i < f->relocs_size; i++)
      f->relocs[i].reloc_at = cgx_moved(x, f->relocs[i].reloc_at, cgx_rank(x, f->relocs[i].reloc_at));
   for (i = 0; i < x->numbers_size; i++)
      x->numbers[i].num_at  = cgx_moved(x, x->numbers[i].num_at, cgx_rank(x, x->numbers[i].num_at));

   if (!whole)
      return;
   for (i = 0; i < x->fixups_size; i++)
   {
      const struct cgx_fixup *fix = &x->fixups[i];
      uint32_t end, away;
      if (fix->fix_block == CG_NO || !fix->fix_now)
         continue;
      end  = fix->fix_at + fix->fix_size - (uint32_t)fix->fix_sum;
      away = cgx_moved(x, fix->fix_to, fix->fix_rank) - end;
      if (fix->fix_now == 2)
         code[end - 1] = (uint8_t)away;
      else
         x64_put_u32(&x->buf, end - 4, away);
   }
}

static void cgx_emit(struct cgx *x)
{
   struct cg_function *f = x->f;
   uint32_t b, v, i;

   cgx_frame(x, 0);
   x->moves_size = 0;
   for (v = 0; v < f->blocks[0].block_end; v++)
      if (f->ins[v].ins_op == CG_ARG && (x->val[v].val_flags & CGX_NEED))
      {
         struct cgx_move *move = &x->moves[x->moves_size];
         move->move_to    = x->val[v].val_at;
         move->move_from  = cgx_arg(x, f->convention, f->ins[v].ins_a);
         move->move_const = 0;
         move->move_type  = CG_I64;
         if (move->move_to != move->move_from)
            x->moves_size++;
      }
   cgx_moves(x);

   for (b = 0; b < f->blocks_size && !x->failed; b++)
   {
      if (x->loops[b])
         cgx_align(x);
      x->starts[b] = (uint32_t)x->buf.x64_size;
      for (v = f->blocks[b].block_first; v < f->blocks[b].block_end; v++)
      {
         const struct cg_ins *ins = &f->ins[v];
         const struct cgx_value *val = &x->val[v];
         const int need = (int)(val->val_flags & CGX_NEED);
         const int32_t made = cgx_visit_begin(x, v);
         const int to   = need && val->val_at >= 0 && val->val_at < CGX_SLOTS ? (int)val->val_at : CGX_T0;
         struct x64_mem mem;
         int cond, r;

         switch (ins->ins_op)
         {
            case CG_CONST:
            case CG_VCONST:
            case CG_ARG:
            case CG_PHI:
               break;
            case CG_LOAD:
               if (val->val_flags & CGX_FUSED)
                  break;
               if (cgx_is_x(ins->ins_type))
               {
                  const int high = cgx_x_made(x, v, X64_0F | 0x10, 0);
                  cgx_vector_load(x, ins, high);
                  if (high < 16)
                     cgx_x_put(x, v);
                  break;
               }
               cgx_load(x, ins, to, (int)(val->val_flags & CGX_SWAP), (int)(val->val_flags & CGX_SIGNED));
               if (need && val->val_at >= CGX_SLOTS)
                  cgx_put(x, val->val_at, to);
               break;
            case CG_STORE:
               if (cgx_is_x(ins->ins_type))
                  cgx_vector_store(x, ins);
               else
                  cgx_store(x, ins);
               break;
            case CG_ATOMIC_OR:
               mem = cgx_mem(x, ins->ins_a);
               if (cgx_is_const(x, cgx_name(x, ins->ins_b)) && cgx_number(x, cgx_name(x, ins->ins_b)) <= 127)
               {
                  x64_byte(&x->buf, 0xF0);
                  x64_rm(&x->buf, 0x83, cgx_wide(ins->ins_type), 1, &mem);
                  x64_byte(&x->buf, (unsigned int)cgx_number(x, cgx_name(x, ins->ins_b)));
                  break;
               }
               r   = cgx_reg(x, ins->ins_b, CGX_T1);
               x64_byte(&x->buf, 0xF0);
               x64_rm(&x->buf, 0x09, cgx_wide(ins->ins_type), r, &mem);
               break;
            case CG_FENCE:
               /* (as good as an MFENCE for memory like the guest's, and
                * faster. Nothing is there to be changed, and it is not) */
               mem.x64_base  = X64_RSP;
               mem.x64_index = X64_NONE;
               mem.x64_scale = 0;
               mem.x64_disp  = -64;
               x64_byte(&x->buf, 0xF0);
               x64_rm(&x->buf, 0x83, 0, 1, &mem);
               x64_byte(&x->buf, 0);
               break;
            case CG_CALL:
               cgx_call(x, v);
               break;
            case CG_BR:
               if (cgx_edge(x, b, ins->ins_a))
                  cgx_moves(x);
               if (ins->ins_a != b + 1)
                  cgx_jump(x, -1, ins->ins_a, CG_NO);
               break;
            case CG_CONDBR:
               cond = cgx_condition(x, ins->ins_a);
               if (ins->ins_b == b + 1 && !cgx_edge(x, b, ins->ins_b))
               {
                  cgx_jump(x, cond ^ 1, ins->ins_c, cgx_edge(x, b, ins->ins_c) ? b : CG_NO);
                  break;
               }
               cgx_jump(x, cond, ins->ins_b, cgx_edge(x, b, ins->ins_b) ? b : CG_NO);
               if (cgx_edge(x, b, ins->ins_c))
                  cgx_moves(x);
               if (ins->ins_c != b + 1)
                  cgx_jump(x, -1, ins->ins_c, CG_NO);
               break;
            case CG_RET:
               if (ins->ins_a != CG_NO)
                  cgx_mov(x, X64_W, CGX_T0, cgx_reg(x, ins->ins_a, CGX_T0));
               cgx_frame(x, 1);
               x64_byte(&x->buf, 0xC3);
               break;
            default:
               if (!need || val->val_name != v)
                  break;
               if (cgx_is_x(ins->ins_type))
               {
                  const int high = cgx_vector_to(x, v);
                  cgx_vector(x, v, high);
                  if (high < 16)
                     cgx_x_put(x, v);
                  break;
               }
               if (ins->ins_op == CG_V1 || ins->ins_op == CG_VPART)
               {
                  if (ins->ins_op == CG_V1)
                     cgx_v1(x, ins, to);
                  else
                     cgx_vpart(x, ins, to);
                  if (val->val_at >= CGX_SLOTS)
                     cgx_put(x, val->val_at, to);
                  break;
               }
               cgx_value(x, v, to);
               if (val->val_at >= CGX_SLOTS)
                  cgx_put(x, val->val_at, to);
               break;
         }
         if (made != CGX_NONE)
            cgx_visit_store(x, v, made);
         cgx_visit_end(x, v);
      }
   }

   /* Moves on the way of a jump that is not always taken come after it all */
   for (i = 0, v = x->fixups_size; i < v && !x->failed; i++)
   {
      struct cgx_fixup *fix = &x->fixups[i];
      if (fix->fix_block == CG_NO)
         continue;
      if (fix->fix_from != CG_NO)
      {
         fix->fix_to = (uint32_t)x->buf.x64_size;
         cgx_edge(x, fix->fix_from, fix->fix_block);
         cgx_moves(x);
         cgx_jump(x, -1, fix->fix_block, CG_NO);
      }
      else
         fix->fix_to = x->starts[fix->fix_block];
   }
   for (i = v; i < x->fixups_size && !x->failed; i++)
      x->fixups[i].fix_to = x->starts[x->fixups[i].fix_block];
   if (!x->failed)
      cgx_squeeze(x);
}

/* The numbers instructions are to find after the code, each once */
static void cgx_numbers(struct cgx *x)
{
   uint32_t i, k, w;

   if (!x->numbers_size)
      return;
   while (x->buf.x64_size & 15)
      x64_byte(&x->buf, 0xCC);
   for (i = 0; i < x->numbers_size; i++)
   {
      struct cgx_number_at *num = &x->numbers[i];
      const uint32_t *words = x->f->lists + num->num_list;
      const uint32_t end = num->num_at + 4 + num->num_tail;
      for (k = 0; k < i; k++)
         if (x->numbers[k].num_words == num->num_words && x->numbers[k].num_symbols == num->num_symbols
               && !memcmp(x->f->lists + x->numbers[k].num_list, words, num->num_words * sizeof(*words)))
            break;
      if (k == i)
      {
         num->num_tail = (uint32_t)x->buf.x64_size;   /* where it is, from now on */
         if (num->num_symbols)
            for (w = 0; w < num->num_words; w += 2)
            {
               struct cg_reloc *reloc = &x->f->relocs[x->f->relocs_size++];
               reloc->reloc_at     = (uint32_t)x->buf.x64_size;
               reloc->reloc_symbol = words[w];
               reloc->reloc_whole  = 1;
               x64_u32(&x->buf, 0);
               x64_u32(&x->buf, 0);
            }
         else
            for (w = 0; w < num->num_words; w++)
               x64_u32(&x->buf, words[w]);
      }
      else
         num->num_tail = x->numbers[k].num_tail;
      x64_put_u32(&x->buf, num->num_at, num->num_tail - end);
   }
}

static void *cgx_room(uint8_t **at, size_t size)
{
   void *p = *at;
   *at += (size + 15) & ~(size_t)15;
   return p;
}

size_t cg_x64_compile(struct cg_function *f, unsigned int has, uint8_t *code, size_t room)
{
   size_t n = f->ins_size, blocks = f->blocks_size;
   size_t need, most = 0, symbols = 0, phis = 0, i;
   uint32_t kept;
   struct cgx x;
   uint8_t *at;

   if (f->failed || !n || n > 0x1000000 || !blocks || blocks > n)
      return 0;
   x.f = f;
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

   need = n * (sizeof(struct cgx_value) + sizeof(uint32_t) * 9 + sizeof(struct cgx_clobber))
      + (blocks + 2) * (sizeof(uint32_t) * 8 + sizeof(struct cgx_fixup) * 5)
      + (most + 1) * sizeof(struct cgx_move) + (n * 3 + phis) * sizeof(struct cgx_number_at)
      + n * sizeof(struct cgx_visit) + 16 * 21;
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
   x.has          = has;
   x.upper        = f->convention == CG_CALL_KEEPS && (has & CG_HAS_AVX);
   x.buf.x64_code = code;
   x.buf.x64_room = room;
   at             = (uint8_t*)f->work;
   x.val          = (struct cgx_value*)cgx_room(&at, n * sizeof(*x.val));
   x.order        = (uint32_t*)cgx_room(&at, n * sizeof(uint32_t));
   /* (four of one at the most: of what is stored, or chosen, and where) */
   x.lists        = (uint32_t*)cgx_room(&at, n * 5 * sizeof(uint32_t) + 32);
   x.clobbers     = (struct cgx_clobber*)cgx_room(&at, n * sizeof(*x.clobbers));
   x.preds        = (uint32_t*)cgx_room(&at, blocks * 2 * sizeof(uint32_t));
   x.stack        = (uint32_t*)cgx_room(&at, (blocks + 1) * sizeof(uint32_t));
   x.seen         = (uint32_t*)cgx_room(&at, blocks * sizeof(uint32_t));
   x.aside        = (uint8_t*)cgx_room(&at, blocks);
   x.loops        = (uint8_t*)cgx_room(&at, blocks);
   x.starts       = (uint32_t*)cgx_room(&at, (blocks + 2) * sizeof(uint32_t));
   x.fixups       = (struct cgx_fixup*)cgx_room(&at, blocks * 5 * sizeof(*x.fixups));
   x.moves        = (struct cgx_move*)cgx_room(&at, (most + 1) * sizeof(*x.moves));
   x.numbers      = (struct cgx_number_at*)cgx_room(&at, (n * 3 + phis) * sizeof(*x.numbers));
   x.visits       = (struct cgx_visit*)cgx_room(&at, n * sizeof(*x.visits));
   x.visits_room  = (uint32_t)n;
   x.visits_open  = CG_NO;
   memset(x.val, 0, n * sizeof(*x.val));
   memset(x.seen, 0, blocks * sizeof(*x.seen));

   cgx_names(&x);
   if (x.failed)
      return 0;
   cgx_need(&x);
   cgx_live(&x);
   if (x.failed)
      return 0;
   cgx_allocate(&x);
   cgx_high(&x);
   cgx_visits(&x);

   kept     = f->convention == CG_CALL_GHC ? 0 : f->convention == CG_CALL_KEEPS ? 0xFFFFu & ~(CGX_BIT(X64_RSP) | CGX_BIT(X64_R11)) : (has & CG_WINDOWS) ? CGX_KEPT_WINDOWS : CGX_KEPT;
   x.saved &= kept;
   if (f->convention == CG_CALL_KEEPS)
      /* (what it calls keeps the others) */
      x.saved |= kept & ~CGX_KEPT;
   x.slots_at = x.calls && (has & CG_WINDOWS) ? 32 : 0;
   x.frame    = x.slots_at + x.slots * 8;
   for (kept = x.saved; kept; kept &= kept - 1)
      x.frame += 8;
   if (f->convention == CG_CALL_KEEPS)
   {
      x.vectors_at = x.frame;
      x.frame     += (has & CG_HAS_AVX512 ? 32 : 16) * 32;
   }
   if ((x.calls || x.aligned) && x.frame % 16 != 8)
      x.frame += 8;

   cgx_emit(&x);
   cgx_numbers(&x);
   return x.failed ? 0 : x.buf.x64_size;
}
