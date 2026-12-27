/* The code generator (Emu/CPU/cg_ir.h): functions made at random - whole
 * numbers of every width, addresses, loads and stores either way around,
 * calls, branches and loops - run as machine code and worked out here step
 * by step. The registers, all memory and what was called with what have to
 * be the same, with and without the instructions not every processor has,
 * and with so many values at a time that they do not fit the registers. */

/* (MAP_ANONYMOUS) */
#define _DEFAULT_SOURCE
#include <string.h>

#include "../../Emu/CPU/cg_ir.h"
#include "../../Emu/CPU/x64_emit.h"
#include "test_common.h"

#if defined(__x86_64__) && defined(__unix__)
#include <sys/mman.h>
#include <cpuid.h>

#define MEMORY 256
#define CALLS  64

static uint64_t random_state;

static uint32_t rnd(uint32_t below)
{
   random_state ^= random_state << 13;
   random_state ^= random_state >> 7;
   random_state ^= random_state << 17;
   return (uint32_t)(random_state >> 11) % below;
}

static uint64_t rnd64(void)
{
   static const uint64_t edge[] = { 0, 1, 2, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF, 0x7FFFFFFF, 0x80000000u, 0xFFFFFFFFu };
   uint64_t v;
   rnd(2);
   v = random_state * (uint64_t)0x9E3779B9u ^ (random_state >> 29);
   switch (rnd(5))
   {
      case 0: return edge[rnd(12)];
      case 1: return (uint64_t)0 - edge[rnd(12)];
      case 2: return v & 0xFFFFFFFFu;
   }
   return v;
}

/* -- worked out ---------------------------------------------------------- */

struct world
{
   uint8_t  memory[MEMORY];
   uint64_t called[CALLS][4];
   uint32_t calls;
};

static struct world *now;

static uint64_t callee(uint64_t a, uint64_t b, uint64_t c)
{
   if (now->calls < CALLS)
   {
      now->called[now->calls][0] = a;
      now->called[now->calls][1] = b;
      now->called[now->calls][2] = c;
   }
   now->calls++;
   now->memory[a % MEMORY] ^= (uint8_t)b;
   return (a ^ (b << 7)) + c;
}

static int bits_of(int type)
{
   static const unsigned char bits[] = { 0, 1, 8, 16, 32, 64 };
   return bits[type];
}

static uint64_t cut(uint64_t v, int type)
{
   return type == CG_I64 ? v : v & (((uint64_t)1 << bits_of(type)) - 1);
}

static int64_t sign(uint64_t v, int type)
{
   const uint64_t top = (uint64_t)1 << (bits_of(type) - 1);
   return (int64_t)((cut(v, type) ^ top) - top);
}

static uint64_t swap(uint64_t v, int type)
{
   uint64_t out = 0;
   int i;
   for (i = 0; i < bits_of(type); i += 8)
      out = (out << 8) | ((v >> i) & 0xFF);
   return out;
}

static int holds(int cond, uint64_t a, uint64_t b, int type)
{
   const int64_t sa = sign(a, type), sb = sign(b, type);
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

static uint64_t *values;

static uint64_t work_out(const struct cg_function *f, const uint64_t *args)
{
   uint32_t b = 0, from = 0, v = 0, i;
   uint64_t phi[16];

   /* (a number is there before it is come to) */
   for (i = 0; i < f->ins_size; i++)
      if (f->ins[i].ins_op == CG_CONST)
         values[i] = f->ins[i].ins_a | ((uint64_t)f->ins[i].ins_b << 32);

   for (;;)
   {
      const struct cg_ins *ins;
      uint64_t a = 0, c = 0, r = 0;
      int t;

      for (v = f->blocks[b].block_first, i = 0; f->ins[v].ins_op == CG_PHI; v++, i++)
      {
         uint32_t k = 0;
         while (f->lists[f->ins[v].ins_c + k * 2] != from)
            k++;
         phi[i] = values[f->lists[f->ins[v].ins_c + k * 2 + 1]];
      }
      for (v = f->blocks[b].block_first, i = 0; f->ins[v].ins_op == CG_PHI; v++, i++)
         values[v] = phi[i];

      for (;; v++)
      {
         ins = &f->ins[v];
         t   = ins->ins_type;
         if (ins->ins_op != CG_CONST && ins->ins_op != CG_ARG && ins->ins_op != CG_BR && ins->ins_a != CG_NO)
         {
            if (ins->ins_op != CG_CALL)
               a = values[ins->ins_a];
            if (ins->ins_op >= CG_ADD && ins->ins_op != CG_LOAD && ins->ins_op != CG_CALL && ins->ins_b < f->ins_size)
               c = values[ins->ins_b];
         }
         switch (ins->ins_op)
         {
            case CG_CONST: r = ins->ins_a | ((uint64_t)ins->ins_b << 32); break;
            case CG_ARG:   r = args[ins->ins_a]; break;
            case CG_ADD:   r = a + c; break;
            case CG_SUB:   r = a - c; break;
            case CG_MUL:   r = a * c; break;
            case CG_AND:   r = a & c; break;
            case CG_OR:    r = a | c; break;
            case CG_XOR:   r = a ^ c; break;
            case CG_SHL:   r = a << c; break;
            case CG_LSHR:  r = a >> c; break;
            case CG_ASHR:  r = (uint64_t)(sign(a, t) >> c); break;
            case CG_UDIV:  r = a / c; break;
            case CG_SDIV:  r = (uint64_t)(sign(a, t) / sign(c, t)); break;
            case CG_ZEXT:
            case CG_TRUNC: r = a; break;
            case CG_SEXT:  r = (uint64_t)sign(a, f->ins[ins->ins_a].ins_type); break;
            case CG_BSWAP: r = swap(a, t); break;
            case CG_CTLZ:
               for (r = 0; r < (uint64_t)bits_of(t) && !((a >> (bits_of(t) - 1 - (int)r)) & 1); r++)
                  ;
               break;
            case CG_ICMP:  r = (uint64_t)holds(ins->ins_aux, a, c, f->ins[ins->ins_a].ins_type); break;
            case CG_SELECT: r = a ? c : values[ins->ins_c]; break;
            case CG_LOAD:
               memcpy(&r, (const void*)(size_t)a, (size_t)bits_of(t) / 8);
               break;
            case CG_STORE:
               memcpy((void*)(size_t)a, &c, (size_t)bits_of(t) / 8);
               continue;
            case CG_ATOMIC_OR:
               memcpy(&r, (const void*)(size_t)a, (size_t)bits_of(t) / 8);
               r |= c;
               memcpy((void*)(size_t)a, &r, (size_t)bits_of(t) / 8);
               continue;
            case CG_FENCE:
               continue;
            case CG_CALL:
               r = callee(values[f->lists[ins->ins_c]], values[f->lists[ins->ins_c + 1]], values[f->lists[ins->ins_c + 2]]);
               if (ins->ins_flags & CG_TAIL)
                  return r;
               break;
            case CG_BR:
               from = b;
               b    = ins->ins_a;
               break;
            case CG_CONDBR:
               from = b;
               b    = a ? ins->ins_b : ins->ins_c;
               break;
            case CG_RET:
               return a;
         }
         if (ins->ins_op == CG_BR || ins->ins_op == CG_CONDBR)
            break;
         values[v] = cut(r, t);
      }
   }
}

/* -- made ---------------------------------------------------------------- */

static uint32_t pool[4096], pool_size;

static uint32_t pick(struct cg_function *f, int type)
{
   int i;
   for (i = 0; i < 24 && pool_size; i++)
   {
      const uint32_t v = pool[rnd(2) ? rnd(pool_size) : pool_size - 1 - rnd(pool_size < 12 ? pool_size : 12)];
      if (f->ins[v].ins_type == type)
         return v;
   }
   if (pool_size && type != CG_I1 && rnd(3))
   {
      const uint32_t v = pool[rnd(pool_size)];
      const int t = f->ins[v].ins_type;
      if (t != type)
         return cg_add(f, t > type ? CG_TRUNC : rnd(2) ? CG_ZEXT : CG_SEXT, type, v, 0, 0);
   }
   return cg_const(f, type, rnd64());
}

/* An address in the memory of size bytes: the base, and an index that cannot
 * leave it */
static uint32_t address(struct cg_function *f, uint32_t base, uint32_t size)
{
   uint32_t v = base;
   const uint32_t off = rnd(MEMORY / 2);

   if (rnd(3))
   {
      const uint32_t scale = rnd(4);
      uint32_t i = cg_add(f, CG_AND, CG_I64, pick(f, CG_I64), cg_const(f, CG_I64, (MEMORY / 2 - 1) >> scale), 0);
      if (scale || rnd(4) == 0)
         i = cg_add(f, CG_SHL, CG_I64, i, cg_const(f, CG_I64, scale), 0);
      if (rnd(2))
         i = cg_add(f, CG_ADD, CG_I64, i, cg_const(f, CG_I64, off & ~15u), 0);
      v = rnd(2) ? cg_add(f, CG_ADD, CG_I64, v, i, 0) : cg_add(f, CG_ADD, CG_I64, i, v, 0);
      /* (with at most 127 + 112 + 8 of them) */
      (void)size;
      return v;
   }
   return cg_add(f, CG_ADD, CG_I64, v, cg_const(f, CG_I64, off), 0);
}

static void some(struct cg_function *f, uint32_t base, int count)
{
   static const unsigned char conds[] = { CG_ULT, CG_UGE, CG_EQ, CG_NE, CG_ULE, CG_UGT, CG_SLT, CG_SGE, CG_SLE, CG_SGT };
   while (count--)
   {
      const int type = CG_I8 + (int)rnd(8) % 4;
      const int wide = rnd(2) ? CG_I64 : CG_I32;
      uint32_t v, a, b, c;

      switch (rnd(17))
      {
         case 0: case 1: case 2: case 3:
            a = pick(f, type);
            b = pick(f, type);
            v = cg_add(f, CG_ADD + (int)rnd(6), type, a, b, 0);
            break;
         case 4:
            a = pick(f, type);
            v = cg_add(f, CG_SHL + (int)rnd(3), type, a, cg_const(f, type, rnd((uint32_t)bits_of(type))), 0);
            break;
         case 5:
            a = pick(f, wide);
            b = cg_add(f, CG_AND, wide, pick(f, wide), cg_const(f, wide, (uint64_t)bits_of(wide) - 1), 0);
            v = cg_add(f, CG_SHL + (int)rnd(3), wide, a, b, 0);
            break;
         case 6:
            /* (by what is not 0, and not -1 of the most negative) */
            a = pick(f, wide);
            b = cg_add(f, CG_OR, wide, cg_add(f, CG_LSHR, wide, pick(f, wide), cg_const(f, wide, 1 + rnd(20)), 0), cg_const(f, wide, 1), 0);
            v = cg_add(f, CG_UDIV + (int)rnd(2), wide, a, b, 0);
            break;
         case 7:
            a = pick(f, CG_I16 + (int)rnd(3));
            v = cg_add(f, CG_BSWAP, f->ins[a].ins_type, a, 0, 0);
            break;
         case 8:
            v = cg_add(f, CG_CTLZ, wide, pick(f, wide), 0, 0);
            break;
         case 9:
            a = pick(f, type);
            b = pick(f, type);
            v = cg_add(f, CG_ICMP, CG_I1, a, b, 0);
            f->ins[v].ins_aux = conds[rnd(10)];
            if (rnd(3))
            {
               a = pick(f, wide);
               b = pick(f, wide);
               v = cg_add(f, CG_SELECT, wide, v, a, b);
            }
            break;
         case 10: case 11:
            v = cg_add(f, CG_LOAD, type, address(f, base, 8), 0, 0);
            if (type != CG_I8 && rnd(3))
               v = cg_add(f, CG_BSWAP, type, v, 0, 0);
            break;
         case 12: case 13:
            b = pick(f, type);
            if (type != CG_I8 && rnd(3))
               b = cg_add(f, CG_BSWAP, type, b, 0, 0);
            a = address(f, base, 8);
            cg_add(f, CG_STORE, type, a, b, 0);
            continue;
         case 14:
            a = pick(f, CG_I1);
            v = cg_add(f, rnd(2) ? CG_ZEXT : CG_SEXT, wide, a, 0, 0);
            break;
         case 15:
            a = pick(f, type);
            v = type == CG_I64 ? cg_add(f, CG_AND, CG_I64, a, cg_const(f, CG_I64, 0xFFFFFFFFu), 0)
               : cg_add(f, rnd(2) ? CG_ZEXT : CG_SEXT, CG_I64, a, 0, 0);
            break;
         default:
            c = rnd(6);
            if (c > 1)
            {
               v = cg_add(f, CG_TRUNC, c == 2 ? CG_I1 : CG_I8 + (int)rnd(3), pick(f, CG_I64), 0, 0);
               break;
            }
            if (!c)
            {
               if (rnd(4) == 0)
               {
                  cg_add(f, CG_FENCE, CG_VOID, 0, 0, 0);
                  continue;
               }
               a = address(f, base, 8);
               b = rnd(2) ? cg_const(f, wide, rnd(200)) : pick(f, wide);
               cg_add(f, CG_ATOMIC_OR, wide, a, b, 0);
               continue;
            }
            {
               uint32_t args[3];
               args[0] = pick(f, CG_I64);
               args[1] = pick(f, CG_I64);
               args[2] = pick(f, CG_I64);
               /* (sometimes one that says yes or no: it is only that bit) */
               v = rnd(2) ? cg_call(f, rnd(3) ? CG_I64 : CG_I1, CG_CALL_C, 0, 0, 0, args, 3)
                  : cg_call(f, CG_I64, CG_CALL_C, 0, CG_NO, cg_const(f, CG_I64, (uint64_t)(size_t)callee), args, 3);
            }
            break;
      }
      pool[pool_size++] = v;
   }
}

/* entry -> [left | right] -> join, a loop of a few times around -> end */
static void make(struct cg_function *f, int convention, int size)
{
   uint32_t base, i, entry_size, cond, l[4], r[4], phi[4], loop[4], next[4], times, count, args[3];
   uint32_t e, left, right, join, end;

   cg_reset(f, convention);
   pool_size = 0;
   e     = cg_block_new(f);
   left  = cg_block_new(f);
   right = cg_block_new(f);
   join  = cg_block_new(f);
   end   = cg_block_new(f);

   cg_block_begin(f, e);
   base = cg_add(f, CG_ARG, CG_I64, 0, 0, 0);
   for (i = 1; i < 6; i++)
      pool[pool_size++] = cg_add(f, CG_ARG, CG_I64, i, 0, 0);
   some(f, base, size);
   if (rnd(4) == 0)
   {
      /* All of it in one block, and a call at the end */
      for (i = 0; i < 3; i++)
         args[i] = pick(f, CG_I64);
      f->blocks_size = 1;
      if (rnd(2))
         cg_call(f, CG_I64, CG_CALL_C, CG_TAIL, 0, 0, args, 3);
      else
         cg_add(f, CG_RET, CG_VOID, args[0], 0, 0);
      cg_block_finish(f, e);
      return;
   }
   cond = pick(f, CG_I1);
   if (rnd(2))
   {
      /* What is in memory with a number, and at times a store before the
       * branch is come to */
      const int type = CG_I8 + (int)rnd(4);
      const uint32_t v = cg_add(f, CG_LOAD, type, address(f, base, 8), 0, 0);
      const uint32_t n = cg_const(f, type, rnd64());
      if (rnd(3) == 0)
         cg_add(f, CG_STORE, type, f->ins[v].ins_a, n, 0);
      cond = cg_add(f, CG_ICMP, CG_I1, v, n, 0);
      f->ins[cond].ins_aux = (uint8_t)(rnd(2) ? CG_EQ : CG_SLT + rnd(4));
   }
   cg_add(f, CG_CONDBR, CG_VOID, cond, left, right);
   cg_block_finish(f, e);
   entry_size = pool_size;

   cg_block_begin(f, left);
   some(f, base, size / 3);
   for (i = 0; i < 4; i++)
      l[i] = pick(f, CG_I32 + (int)(i & 1));
   if (rnd(2))
      /* (a way that is not always taken, with something to move on it) */
      cg_add(f, CG_CONDBR, CG_VOID, pick(f, CG_I1), join, right);
   else
      cg_add(f, CG_BR, CG_VOID, join, 0, 0);
   cg_block_finish(f, left);
   pool_size = entry_size;

   cg_block_begin(f, right);
   some(f, base, size / 3);
   for (i = 0; i < 4; i++)
      r[i] = pick(f, CG_I32 + (int)(i & 1));
   cg_add(f, CG_BR, CG_VOID, join, 0, 0);
   cg_block_finish(f, right);
   pool_size = entry_size;

   cg_block_begin(f, join);
   for (i = 0; i < 4; i++)
      pool[pool_size++] = phi[i] = cg_phi(f, CG_I32 + (int)(i & 1), 3);
   times = cg_phi(f, CG_I32, 3);
   some(f, base, size / 2);
   for (i = 0; i < 4; i++)
      /* (around, some of them only change places) */
      next[i] = rnd(2) ? phi[(i + 2) & 3] : pick(f, CG_I32 + (int)(i & 1));
   for (i = 0; i < 4; i++)
      loop[i] = next[i];
   count = cg_add(f, CG_ADD, CG_I32, times, cg_const(f, CG_I32, 1), 0);
   cond  = cg_add(f, CG_ICMP, CG_I1, count, cg_const(f, CG_I32, 5), 0);
   f->ins[cond].ins_aux = CG_ULT;
   cg_add(f, CG_CONDBR, CG_VOID, cond, join, end);
   cg_block_finish(f, join);

   cg_block_begin(f, end);
   args[0] = cg_add(f, CG_ZEXT, CG_I64, pick(f, CG_I32), 0, 0);
   args[1] = phi[1];
   args[2] = pick(f, CG_I64);
   if (rnd(2))
      cg_call(f, CG_I64, CG_CALL_C, CG_TAIL, 0, 0, args, 3);
   else
      cg_add(f, CG_RET, CG_VOID, args[2], 0, 0);
   cg_block_finish(f, end);

   for (i = 0; i < 5; i++)
   {
      const uint32_t v = i < 4 ? phi[i] : times;
      cg_phi_set(f, v, 0, left, i < 4 ? l[i] : cg_const(f, CG_I32, 0));
      cg_phi_set(f, v, 1, right, i < 4 ? r[i] : 0);
      cg_phi_set(f, v, 2, join, i < 4 ? loop[i] : count);
   }
   /* (numbers made after the end have no place: the first one there is) */
   f->ins_size = f->blocks[end].block_end;
   {
      uint32_t zero;
      for (zero = 0; f->ins[zero].ins_op != CG_CONST || f->ins[zero].ins_type != CG_I32 || f->ins[zero].ins_a > 4 || f->ins[zero].ins_b; zero++)
         ;
      cg_phi_set(f, times, 0, left, zero);
      cg_phi_set(f, times, 1, right, zero);
   }
}

/* A caller for a function of the other convention: every register a C
 * function keeps is kept here */
static size_t gate(uint8_t *code, size_t room)
{
   static const signed char keep[] = { X64_RBX, X64_RBP, X64_R12, X64_R13, X64_R14, X64_R15 };
   struct x64_buf buf;
   struct x64_mem mem;
   int i;

   buf.x64_code  = code;
   buf.x64_size  = 0;
   buf.x64_room  = room;
   mem.x64_index = X64_NONE;
   mem.x64_scale = 0;
   mem.x64_base  = X64_RSP;
   x64_rr(&buf, 0x81, X64_W, 5, X64_RSP);
   x64_u32(&buf, 56);
   for (i = 0; i < 6; i++)
   {
      mem.x64_disp = i * 8;
      x64_rm(&buf, 0x89, X64_W, keep[i], &mem);
   }
   /* gate(function, args) */
   x64_rr(&buf, 0x8B, X64_W, X64_RAX, X64_RDI);
   x64_rr(&buf, 0x8B, X64_W, X64_R10, X64_RSI);
   mem.x64_base = X64_R10;
   for (i = 0; i < 6; i++)
   {
      static const signed char args[] = { X64_R13, X64_RBP, X64_R12, X64_RBX, X64_R14, X64_RSI };
      mem.x64_disp = i * 8;
      x64_rm(&buf, 0x8B, X64_W, args[i], &mem);
   }
   x64_rr(&buf, 0xFF, 0, 2, X64_RAX);
   mem.x64_base = X64_RSP;
   for (i = 0; i < 6; i++)
   {
      mem.x64_disp = i * 8;
      x64_rm(&buf, 0x8B, X64_W, keep[i], &mem);
   }
   x64_rr(&buf, 0x81, X64_W, 0, X64_RSP);
   x64_u32(&buf, 56);
   x64_byte(&buf, 0xC3);
   return buf.x64_size;
}

typedef uint64_t (*run_c)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
typedef uint64_t (*run_gate)(const void *function, const uint64_t *args);

int main(int argc, char **argv)
{
   const uint32_t rounds = argc > 1 ? (uint32_t)atoi(argv[1]) : 60000;
   const size_t   room   = 1 << 20;
   uint8_t *code = (uint8_t*)mmap(NULL, room, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
   static struct world start, want, got;
   struct cg_function f;
   unsigned int a, b, c, d, has = 0;
   size_t gate_size, bytes = 0;
   uint32_t n, tested = 0;

   if (code == (uint8_t*)MAP_FAILED)
      return 0;
   __cpuid(1, a, b, c, d);
   if (c & (1u << 22))
      has |= CG_HAS_MOVBE;
   __cpuid_count(7, 0, a, b, c, d);
   if (b & (1u << 8))
      has |= CG_HAS_BMI2;
   __cpuid(0x80000001u, a, b, c, d);
   if (c & (1u << 5))
      has |= CG_HAS_LZCNT;

   values    = (uint64_t*)malloc(65536 * sizeof(*values));
   gate_size = (gate(code, room) + 63) & ~(size_t)63;
   cg_init(&f);

   for (n = 0; n < rounds && test_failures < 5; n++)
   {
      const int convention = n & 1 ? CG_CALL_GHC : CG_CALL_C;
      const unsigned int with = n & 2 ? has : has & (n >> 2);
      uint64_t args[6], r, w;
      size_t size;
      uint32_t i;

      random_state = ((uint64_t)n + 1) * 0x9E3779B1u;
      for (i = 0; i < 8; i++)
         rnd(2);
      make(&f, convention, n % 50 == 0 ? 400 : 4 + (int)rnd(40));

      /* (every other time so small that it does not fit: nothing is written
       * past the end) */
      code[gate_size + 64] = 0xCC;
      size = cg_x64_compile(&f, with, code + gate_size, 64);
      TEST_CHECK(code[gate_size + 64] == 0xCC);
      TEST_CHECK(size == cg_x64_compile(&f, with, code + gate_size, room - gate_size - 64));
      TEST_CHECK(size > 0);
      if (!size || size > room - gate_size - 64)
         continue;
      bytes += size;

      /* What it calls is too far for it: a jump there */
      {
         struct x64_buf buf;
         const size_t stub = (size + 15) & ~(size_t)15;
         buf.x64_code = code + gate_size + stub;
         buf.x64_size = 0;
         buf.x64_room = 64;
         x64_mov_imm(&buf, X64_RAX, (uint64_t)(size_t)callee);
         x64_rr(&buf, 0xFF, 0, 4, X64_RAX);
         buf.x64_code = code + gate_size;
         buf.x64_room = size;
         for (i = 0; i < f.relocs_size; i++)
            x64_put_u32(&buf, f.relocs[i].reloc_at, (uint32_t)stub - (f.relocs[i].reloc_at + 4));
      }

      for (i = 0; i < MEMORY; i++)
         start.memory[i] = (uint8_t)rnd(256);
      for (i = 1; i < 6; i++)
         args[i] = rnd64();

      want    = start;
      now     = &want;
      args[0] = (uint64_t)(size_t)got.memory;
      /* (the same address for both: what is worked out is, and then moved) */
      got = start;
      now = &got;
      w   = work_out(&f, args);
      want = got;
      got  = start;
      if (convention == CG_CALL_GHC)
         r = ((run_gate)(size_t)code)(code + gate_size, args);
      else
         r = ((run_c)(size_t)(code + gate_size))(args[0], args[1], args[2], args[3], args[4], args[5]);
      tested++;
      if (r != w || memcmp(&want, &got, sizeof(got)))
      {
         fprintf(stderr, "function %u, processor %u: %lx and not %lx\n", (unsigned int)n, with, (unsigned long)r, (unsigned long)w);
         test_failures++;
      }
   }
   TEST_CHECK(tested == n);

   /* Not something it can do: it says so */
   cg_reset(&f, CG_CALL_GHC);
   TEST_CHECK(!cg_x64_compile(&f, has, code, room));
   cg_block_new(&f);
   cg_block_begin(&f, 0);
   cg_add(&f, CG_RET, CG_VOID, 7, 0, 0);
   cg_block_finish(&f, 0);
   TEST_CHECK(!cg_x64_compile(&f, has, code, room));
   cg_reset(&f, CG_CALL_GHC);
   cg_block_new(&f);
   cg_block_begin(&f, 0);
   cg_add(&f, CG_BR, CG_VOID, 3, 0, 0);
   cg_block_finish(&f, 0);
   TEST_CHECK(!cg_x64_compile(&f, has, code, room));

   cg_free(&f);
   free(values);
   munmap(code, room);
   if (test_failures)
      return 1;
   printf("PASS: test_cg (%u functions, %lu bytes)\n", (unsigned int)tested, (unsigned long)bytes);
   return 0;
}

#else
int main(void)
{
   printf("PASS: test_cg (not for this processor)\n");
   return 0;
}
#endif
