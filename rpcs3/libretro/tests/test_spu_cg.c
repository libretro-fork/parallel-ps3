/* SPU code through the core's own code generator (rpcs3/Emu/Cell/spu_cg.c):
 * programs made up here, with branches and loops in them, against the
 * reference SPU (spu_ref.c), and what is in the registers and in local
 * storage after. C89, and the processor's own code to get there. */

#define _DEFAULT_SOURCE 1

#include <stddef.h>
#include <stdlib.h>

#include "test_common.h"
#include "spu_ref.h"
#include "spu_ref_ops.inc"
#include "../../Emu/Cell/spu_cg.h"

#if (defined(__x86_64__) || defined(__aarch64__)) && !defined(_WIN32)
#include <sys/mman.h>
#ifdef __aarch64__
#include "a64_call.h"
#define compile(f, has, code, room) cg_a64_compile(f, code, room)
#else
#include <xmmintrin.h>
#define compile(f, has, code, room) cg_x64_compile(f, has, code, room)
#endif

#define ROOM       0x100000
#define STUBS      0x1000
#define TO         0x40000
#define LS_SIZE    0x40000
#define PROGRAM    0x1000u
#define MOST_WORDS 256
#define MOST_BLOCKS 8

enum { AT_GPR = 256, AT_MIRROR = 8192, CTX_SIZE = 8192 + 0x40010 };

/* Registers: these are worked with, these are in the way of nothing */
enum { FIRST = 2, COUNT = 10, LOOPS = 40, NEAR_BY = 41, STEP = 42, MORE = 43, TABLE = 44, FLOATS = 50 };

struct piece
{
   uint32_t from, count;               /* words */
   uint32_t to[MOST_BLOCKS + 1];       /* pieces it goes on with; MOST_BLOCKS: out of it */
   uint32_t to_count;
   uint8_t  writes[SPU_CG_REGS];
   uint32_t table[MOST_BLOCKS * 2], table_count; /* and by a jump table: addresses */
   uint32_t preds[MOST_BLOCKS * 2], preds_count;
   uint32_t origin[SPU_CG_REGS];
   int      begins;                    /* a function */
   uint32_t of;                        /* of which one it is a piece */
};

static struct piece pieces[MOST_BLOCKS];
static int whole;                       /* programs have functions, which are called */
static uint32_t table_at;               /* which has a jump table: one of them, or none */
static uint32_t pieces_count;
static uint32_t words[MOST_WORDS], swapped[MOST_WORDS], words_count;

static uint8_t *code, *ls;
static union { uint64_t align[CTX_SIZE / 8]; uint8_t at[CTX_SIZE]; } ctx;
static spu_ref_t *ref;
static struct spu_cg *spu;
static struct cg_object obj;
static struct spu_cg_input input;
static uint32_t called;
static int floats;                      /* half of them are of floats */
static uint32_t around;                 /* and phis of doubles there were */
static int waits;                       /* a pattern: what the RCHCNTs are */
static struct spu_cg_writes put;        /* and where there is one, the WRCHs */

/* (not in C89's own) */
extern double fma(double, double, double);
static uint32_t seed = 1;

static uint32_t any(void)
{
   seed ^= seed << 13;
   seed ^= seed >> 17;
   seed ^= seed << 5;
   return seed * 0x9E3779B1u;
}

static uint32_t below(uint32_t n)
{
   return (any() >> 8) % n;
}

/* Values as programs have them */
static uint32_t value(void)
{
   switch (below(8))
   {
      case 0:  return below(64);
      case 1:  return 0u - below(64);
      case 2:  return below(2) ? 0 : 0xFFFFFFFFu;
      case 3:  return below(16) * 0x01010101u + 0x00010203u;
      case 4:  return below(0x4000) * 16;
      case 5:  return below(2) ? 0x80000000u : 0x7FFFFFFFu;
      default: return any();
   }
}

/* A few bits of it, so that nothing is rounded twice on the way */
static uint32_t real(void)
{
   const float f = (float)((int)below(513) - 256) / (float)(1 << below(8));
   uint32_t v;
   memcpy(&v, &f, 4);
   return v;
}

static int is_real(uint32_t op)
{
   switch (op)
   {
      case SPU_OP_FA: case SPU_OP_FS: case SPU_OP_FM: case SPU_OP_FMA: case SPU_OP_FMS: case SPU_OP_FNMS:
      case SPU_OP_FCGT: case SPU_OP_FCEQ: case SPU_OP_FCMGT: case SPU_OP_FCMEQ:
      case SPU_OP_CFLTS: case SPU_OP_CFLTU: case SPU_OP_FREST: case SPU_OP_FRSQEST:
         return 1;
      default: return 0;
   }
}

/* What a program is made of here: no way out of it, and nothing of where
 * it is in the machine */
static int is_plain(uint32_t op)
{
   switch (op)
   {
      case SPU_OP_NONE: case SPU_OP_SYNC: case SPU_OP_STOP: case SPU_OP_STOPD: case SPU_OP_MFSPR: case SPU_OP_MTSPR: case SPU_OP_RDCH: case SPU_OP_RCHCNT:
      case SPU_OP_WRCH: case SPU_OP_BIZ: case SPU_OP_BINZ: case SPU_OP_BIHZ: case SPU_OP_BIHNZ: case SPU_OP_BI: case SPU_OP_BISL:
      case SPU_OP_IRET: case SPU_OP_BISLED: case SPU_OP_HBR: case SPU_OP_HBRA: case SPU_OP_HBRR: case SPU_OP_HGT: case SPU_OP_HLGT:
      case SPU_OP_HEQ: case SPU_OP_HGTI: case SPU_OP_HLGTI: case SPU_OP_HEQI: case SPU_OP_BRZ: case SPU_OP_BRNZ: case SPU_OP_BRHZ:
      case SPU_OP_BRHNZ: case SPU_OP_BR: case SPU_OP_BRA: case SPU_OP_BRSL: case SPU_OP_BRASL: case SPU_OP_STQX: case SPU_OP_STQD:
      case SPU_OP_STQA: case SPU_OP_STQR: case SPU_OP_DFCGT: case SPU_OP_DFCMGT: case SPU_OP_DFA: case SPU_OP_DFS: case SPU_OP_DFM:
      case SPU_OP_DFMA: case SPU_OP_DFMS: case SPU_OP_DFNMS: case SPU_OP_DFNMA: case SPU_OP_DFCEQ: case SPU_OP_DFCMEQ: case SPU_OP_DFTSV:
      case SPU_OP_FESD: case SPU_OP_FRDS: case SPU_OP_FSCRRD: case SPU_OP_FSCRWR: case SPU_OP_FI:
      case SPU_OP_CSFLT: case SPU_OP_CUFLT:
         return 0;
      default: return !is_real(op);
   }
}

static uint32_t reg(void)
{
   return FIRST + below(COUNT);
}

static void emit(struct piece *at, uint32_t word, uint32_t writes)
{
   words[words_count++] = word;
   if (writes < SPU_CG_REGS)
      at->writes[writes] = 1;
}

static void plain(struct piece *at)
{
   uint32_t word, op;

   if (floats && below(2))
   {
      static const uint32_t ops[7] = { 0x2C4, 0x2C5, 0x2C6, 0x2C2, 0x2CA, 0x3C2, 0x3CA };
      const uint32_t to = reg(), which = below(12);
      if (which < 6)
         emit(at, (0xDu + which % 3) << 28 | to << 21 | reg() << 14 | reg() << 7 | reg(), to);
      else
         emit(at, ops[which < 11 ? which % 3 : below(7)] << 21 | reg() << 14 | reg() << 7 | to, to);
      return;
   }
   if (!below(12))
   {
      /* stqd, stqx where the program is not */
      if (below(2))
         emit(at, 0x24000000u | below(1024) << 14 | NEAR_BY << 7 | reg(), SPU_CG_REGS);
      else
         emit(at, 0x144u << 21 | STEP << 14 | NEAR_BY << 7 | reg(), SPU_CG_REGS);
      return;
   }
   do
   {
      word = any() ^ any() >> 9;
      op   = spu_ref_op[word >> 21];
   }
   while (!is_plain(op));
   word &= 0xFFFFFF80u;
   /* The opcodes of 4 bits have where it goes in front */
   if (word >> 31 && (word >> 28 == 8 || word >> 28 >= 11))
   {
      const uint32_t to = reg();
      emit(at, (word & 0xF0000000u) | to << 21 | reg() << 14 | reg() << 7 | reg(), to);
   }
   else
   {
      const uint32_t to = reg();
      const uint32_t kind = op == SPU_OP_IL || op == SPU_OP_ILH || op == SPU_OP_ILHU || op == SPU_OP_IOHL || op == SPU_OP_ILA || op == SPU_OP_FSMBI
            || op == SPU_OP_LQA || op == SPU_OP_LQR;
      if (!kind)
         word = (word & ~0x3F80u) | reg() << 7;
      /* (a register there or a number: the low bits are both) */
      if (!kind && !(word >> 24 & 0xF0 & ~0x50) && below(4))
         word = (word & ~0x1FC000u) | reg() << 14;
      emit(at, word | to, op == SPU_OP_NOP || op == SPU_OP_LNOP || op == SPU_OP_DSYNC ? SPU_CG_REGS : to);
   }
}

static void lead(uint32_t from, uint32_t to)
{
   struct piece *p = &pieces[from];
   uint32_t i;

   p->to[p->to_count++] = to;
   if (to >= pieces_count)
      return;
   for (i = 0; i < pieces[to].preds_count; i++)
      if (pieces[to].preds[i] == from)
         return;
   pieces[to].preds[pieces[to].preds_count++] = from;
}

/* Where each register is from, as the analyser has that */
static void origins(void)
{
   static uint32_t out[MOST_BLOCKS][SPU_CG_REGS];
   uint32_t i, k, r, again;

   memset(out, 0, sizeof(out));      /* 0: not known yet */
   do
      for (again = 0, i = 0; i < pieces_count; i++)
         for (r = 0; r < SPU_CG_REGS; r++)
         {
            const uint32_t here = PROGRAM + pieces[i].from * 4;
            uint32_t in = i && !(whole && pieces[i].begins) ? 0 : SPU_CG_BEFORE, end;
            for (k = 0; k < pieces[i].preds_count; k++)
            {
               const uint32_t is = out[pieces[i].preds[k]][r];
               if (is && in && is != in)
                  in = SPU_CG_BEFORE + 1;
               else if (is)
                  in = is;
            }
            if (pieces[i].origin[r] > SPU_CG_BEFORE)
               in = SPU_CG_BEFORE + 1;
            end = pieces[i].writes[r] || in > SPU_CG_BEFORE ? here : in;
            again |= in != pieces[i].origin[r] || end != out[i][r];
            pieces[i].origin[r] = in;
            out[i][r]           = end;
         }
   while (again);
   for (i = 0; i < pieces_count; i++)
      for (k = 0; k < pieces[i].preds_count; k++)
         pieces[i].preds[k] = PROGRAM + pieces[pieces[i].preds[k]].from * 4;
}

/* Which pieces are a function's: what is called, what a call comes back to,
 * and what is come to from two of them. Nothing leads to one of those as to
 * a block */
static void functions(void)
{
   uint32_t i, k, n, again;

   do
      for (again = 0, i = 0; i < pieces_count; i++)
      {
         uint32_t of = MOST_BLOCKS;
         int more = 0;
         if (!pieces[i].begins)
            for (n = 0; n < pieces_count; n++)
               for (k = 0; k < pieces[n].to_count; k++)
                  if (pieces[n].to[k] == i && pieces[n].of < MOST_BLOCKS)
                  {
                     more |= of < MOST_BLOCKS && of != pieces[n].of;
                     of    = pieces[n].of;
                  }
         if (more)
            pieces[i].begins = 1;
         if (pieces[i].begins)
            of = i;
         again       |= more || of != pieces[i].of;
         pieces[i].of = of;
      }
   while (again);
   for (i = 0; i < pieces_count; i++)
      if (pieces[i].begins)
         pieces[i].preds_count = 0;
}

/* Pieces one after the other, each with a branch at its end: on with a later
 * one, or back a few times */
static void make(uint32_t count, uint32_t each)
{
   static uint32_t branches[MOST_BLOCKS][2];
   uint32_t i, k, main_count;

   memset(pieces, 0, sizeof(pieces));
   pieces_count = count;
   table_at     = MOST_BLOCKS;
   words_count  = 0;
   main_count = whole && count > 3 ? count - 1 - below(count / 2) : count;
   for (i = 0; i < count; i++)
   {
      struct piece *const p = &pieces[i];
      const uint32_t back   = i < main_count && i > 1 && !below(3) ? 1 + below(i - 1) : 0;
      p->from = words_count;
      for (k = 1 + below(each); k; k--)
         plain(p);
      branches[i][0] = words_count;
      branches[i][1] = MOST_BLOCKS;
      if (i >= main_count)
      {
         /* bi lr, or biz and on, which is one too */
         branches[i][1] = MOST_BLOCKS + 2;
         if (i + 1 < count && below(2))
         {
            emit(p, 0x25000000u | reg(), SPU_CG_REGS);
            branches[i][1] = MOST_BLOCKS;
         }
         else
            emit(p, 0x35000000u, SPU_CG_REGS);
      }
      else if (main_count < count && (i + 1 == main_count || !below(3)))
      {
         if (i + 1 == main_count)
         {
            /* br, out of it */
            branches[i][1] = MOST_BLOCKS + 3;
            emit(p, 0x32000000u, SPU_CG_REGS);
         }
         else
         {
            /* brsl lr */
            branches[i][1] = MOST_BLOCKS + 4 + main_count + below(count - main_count);
            pieces[branches[i][1] - MOST_BLOCKS - 4].begins = 1;
            pieces[i + 1].begins = 1;
            emit(p, 0x33000000u, 0);
         }
      }
      else if (back)
      {
         /* ai loops, loops, -1; cgti more, loops, 0; brnz more, back */
         emit(p, 0x1C000000u | 0x3FFu << 14 | LOOPS << 7 | LOOPS, LOOPS);
         emit(p, 0x4C000000u | LOOPS << 7 | MORE, MORE);
         branches[i][0] = words_count;
         branches[i][1] = back;
         emit(p, 0x21000000u | MORE, SPU_CG_REGS);
      }
      else if (i + 2 < main_count && table_at == MOST_BLOCKS && !below(4))
      {
         /* bi table: to one of a few of the later ones, said in no order and twice */
         uint32_t n = 2 + below(main_count - i - 1);
         table_at = i;
         branches[i][0] = words_count;
         branches[i][1] = MOST_BLOCKS + 1;
         emit(p, 0x35000000u | TABLE << 7, SPU_CG_REGS);
         while (n--)
            p->table[p->table_count++] = i + 1 + below(main_count - i - 1);
      }
      else if (i + 1 < main_count && below(4))
      {
         static const uint32_t ops[4] = { 0x20000000u, 0x21000000u, 0x22000000u, 0x23000000u };
         branches[i][1] = i + 1 + below(main_count - i - 1);
         emit(p, ops[below(4)] | reg(), SPU_CG_REGS);
      }
      p->count = words_count - p->from;
   }
   pieces[0].begins = 1;
   for (i = 0; i < count; i++)
      pieces[i].of = MOST_BLOCKS;
   for (i = 0; i < count; i++)
   {
      if (branches[i][1] >= MOST_BLOCKS + 4)
      {
         const uint32_t to = branches[i][1] - MOST_BLOCKS - 4;
         words[branches[i][0]] |= ((pieces[to].from - branches[i][0]) & 0xFFFFu) << 7;
         lead(i, to);
         continue;
      }
      if (branches[i][1] == MOST_BLOCKS + 3)
         words[branches[i][0]] |= ((words_count - branches[i][0]) & 0xFFFFu) << 7;
      if (branches[i][1] >= MOST_BLOCKS + 2)
      {
         lead(i, MOST_BLOCKS);
         continue;
      }
      if (branches[i][1] > MOST_BLOCKS)
      {
         for (k = 0; k < pieces[i].table_count; k++)
         {
            uint32_t j;
            for (j = 0; j < pieces[i].to_count && pieces[i].to[j] != pieces[i].table[k]; j++)
               ;
            if (j == pieces[i].to_count)
               lead(i, pieces[i].table[k]);
         }
         for (k = 0; k < pieces[i].table_count; k++)
            pieces[i].table[k] = PROGRAM + pieces[pieces[i].table[k]].from * 4;
         continue;
      }
      if (branches[i][1] < count)
      {
         words[branches[i][0]] |= ((pieces[branches[i][1]].from - branches[i][0]) & 0xFFFFu) << 7;
         lead(i, branches[i][1]);
      }
      if (branches[i][1] != i + 1)
         lead(i, i + 1 < count ? i + 1 : MOST_BLOCKS);
   }
   if (whole)
      functions();
   origins();
}

static uint32_t piece_at(uint32_t addr)
{
   uint32_t i;
   for (i = 0; i < pieces_count && PROGRAM + pieces[i].from * 4 != addr; i++)
      ;
   return i;
}

static int at_block(void *user, uint32_t addr, struct spu_cg_info *info)
{
   const uint32_t i = piece_at(addr);
   (void)user;
   if (i >= pieces_count)
      return 0;
   info->inf_preds   = pieces[i].preds;
   info->inf_origin  = pieces[i].origin;
   info->preds_count = pieces[i].preds_count;
   return 1;
}

static int at_begins(void *user, uint32_t addr)
{
   const uint32_t i = piece_at(addr);
   (void)user;
   return i < pieces_count ? !i || (whole && pieces[i].begins) ? 3 : 1 : 0;
}

static int at_leads(void *user, uint32_t addr, uint32_t pos)
{
   const uint32_t to = piece_at(addr);
   uint32_t i, k;

   (void)user;
   if (whole && to < pieces_count && pieces[to].begins)
      return 0;
   for (i = 0; i < pieces_count; i++)
      if (pos == PROGRAM + (pieces[i].from + pieces[i].count - 1) * 4)
         for (k = 0; k < pieces[i].to_count; k++)
            if (pieces[i].to[k] == to)
               return 1;
   return 0;
}

static uint32_t at_targets(void *user, uint32_t pos, const uint32_t **to)
{
   uint32_t i;
   (void)user;
   for (i = 0; i < pieces_count; i++)
      if (pieces[i].table_count && pos == PROGRAM + (pieces[i].from + pieces[i].count - 1) * 4)
      {
         *to = pieces[i].table;
         return pieces[i].table_count;
      }
   return 0;
}

static int at_pattern(void *user, uint32_t pos, struct spu_cg_writes *writes)
{
   const uint32_t kind = words[(pos - PROGRAM) / 4] >> 21;
   (void)user;
   if (waits && kind == 0x00F)
      return SPU_CG_WAITS;
   if (waits && kind == 0x10D)
   {
      *writes = put;
      return SPU_CG_WRITES_16;
   }
   return SPU_CG_NOTHING;
}

#ifdef __x86_64__
/* mov rax, &called; mov dword [rax], id; mov eax, id; ret */
static void stub(uint8_t *to, uint32_t id)
{
   uint32_t *const where = &called;

   to[0] = 0x48;
   to[1] = 0xB8;
   memcpy(to + 2, &where, 8);
   to[10] = 0xC7;
   to[11] = 0x00;
   memcpy(to + 12, &id, 4);
   to[16] = 0xB8;
   memcpy(to + 17, &id, 4);
   to[21] = 0xC3;
}

/* Keeps what a C function has to and goes where rsi is with the arguments
 * at rdi in the registers they are in */
static const uint8_t enter_code[] =
{
   0x53, 0x55, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x08,
   0x48, 0x89, 0xF0,
   0x4C, 0x8B, 0x2F,             /* r13: spu_thread */
   0x48, 0x8B, 0x6F, 0x08,       /* rbp: local storage */
   0x4C, 0x8B, 0x67, 0x10,       /* r12: where the program is */
   0xFF, 0xD0,
   0x48, 0x83, 0xC4, 0x08, 0x41, 0x5F, 0x41, 0x5E, 0x41, 0x5D, 0x41, 0x5C, 0x5D, 0x5B, 0xC3
};

/* mov rax, fma; jmp rax */
static void stub_fma(uint8_t *to)
{
   double (*const where)(double, double, double) = fma;

   to[0] = 0x48;
   to[1] = 0xB8;
   memcpy(to + 2, &where, 8);
   to[10] = 0xFF;
   to[11] = 0xE0;
}
#else
/* ldr x16, &called; ldr w0, id; str w0, [x16]; ret */
static void stub(uint8_t *to, uint32_t id)
{
   static const uint32_t words[] = { 0x58000090u, 0x180000A0u, 0xB9000200u, 0xD65F03C0u };
   uint32_t *const where = &called;

   memcpy(to, words, sizeof(words));
   memcpy(to + 16, &where, 8);
   memcpy(to + 24, &id, 4);
}

static void stub_fma(uint8_t *to)
{
   double (*const where)(double, double, double) = fma;
   uint64_t address;
   memcpy(&address, &where, 8);
   onward(to, address);
}
#endif

static void go(const uint64_t *args, const uint8_t *start)
{
#ifdef __x86_64__
   void (*enter)(const uint64_t *args, const uint8_t *to);
   memcpy(&enter, &code, sizeof(enter));
   enter(args, start);
#else
   gate_a64(start, args);
#endif
}

static uint32_t swap(uint32_t v)
{
   return v >> 24 | (v >> 8 & 0xFF00u) | (v & 0xFF00u) << 8 | v << 24;
}

/* Its code in place. 0: not one it does */
static uint8_t *place(void)
{
   uint32_t i, k, count, symbol;
   uint8_t *to = code + TO, *start = NULL;
   uint8_t *where[24];
   uint32_t whose[24];
   int inside;

   for (i = 0; i < words_count; i++)
      swapped[i] = swap(words[i]);
   input.code       = swapped;
   input.code_count = words_count;
   cg_object_reset(&obj);
   if (!spu_cg_translate(spu, &obj, &input))
      return NULL;
   count = spu_cg_count(spu);
   TEST_CHECK(count && count <= 24);
   if (!count || count > 24)
      return NULL;
   for (k = 0; k < 2; k++)
      for (i = 0; i < count; i++)
      {
         struct cg_function *const f = spu_cg_function(spu, i, &symbol, &inside);
         uint32_t n, m;
         size_t size;

         if (!k)
         {
            const int good = cg_check(f) && cg_optimize(f);
            for (n = 0; n < f->ins_size; n++)
               around += f->ins[n].ins_op == CG_PHI && f->ins[n].ins_type == CG_V256;
            TEST_CHECK(good);
            size = good ? compile(f, input.has, to, (size_t)(code + ROOM - to)) : 0;
            TEST_CHECK(size && size <= (size_t)(code + ROOM - to));
            if (!size || size > (size_t)(code + ROOM - to))
               return NULL;
            where[i] = to;
            whose[i] = symbol;
            to      += (size + 63) & ~(size_t)63;
            if (!strcmp(obj.obj_names + obj.obj_symbols[symbol].sym_name, "spu-test"))
               start = where[i];
            continue;
         }
         for (n = 0; n < f->relocs_size; n++)
         {
            uint8_t *at = code + STUBS + f->relocs[n].reloc_symbol * 32;
            uint8_t *const from = where[i] + f->relocs[n].reloc_at;
            for (m = 0; m < count && whose[m] != f->relocs[n].reloc_symbol; m++)
               ;
            if (m < count)
               at = where[m];
            else if (!strcmp(obj.obj_names + obj.obj_symbols[f->relocs[n].reloc_symbol].sym_name, "spu_segment_base"))
               at = code;
            else if (!strcmp(obj.obj_names + obj.obj_symbols[f->relocs[n].reloc_symbol].sym_name, "fma"))
               stub_fma(at);
            else
               stub(at, f->relocs[n].reloc_symbol);
            if (f->relocs[n].reloc_whole)
               memcpy(from, &at, 8);
            else
            {
#ifdef __x86_64__
               const int32_t by = (int32_t)(at - (from + 4));
               memcpy(from, &by, 4);
#else
               branch_to(from, at);
#endif
            }
         }
      }
#ifdef __aarch64__
   __builtin___clear_cache((char*)code + STUBS, (char*)to);
#endif
   TEST_CHECK(start != NULL);
   return start;
}

static void set(uint32_t r, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
   ref->gpr[r].w[0] = a;
   ref->gpr[r].w[1] = b;
   ref->gpr[r].w[2] = c;
   ref->gpr[r].w[3] = d;
}

/* What is in FIRST after, when the reference cannot tell */
static uint32_t expected[4];
static int expects;

/* Of one and of the other: the same after */
static int same(const uint8_t *start, int ulps)
{
   uint64_t args[7];
   uint32_t i, k, good = 1;
   const uint32_t at = PROGRAM;
   int ended;

   for (i = 0; i < words_count; i++)
      spu_ref_set_ls32(ref, PROGRAM + i * 4, words[i]);
   memset(&ctx, 0, sizeof(ctx));
   memcpy(ctx.at + input.at[SPU_CG_AT_PC], &at, 4);
   memcpy(ls, ref->ls, LS_SIZE);
   for (i = 0; i < 128; i++)
      for (k = 0; k < 4; k++)
         memcpy(ctx.at + AT_GPR + i * 16 + (3 - k) * 4, &ref->gpr[i].w[k], 4);
   ref->pc = PROGRAM;
   if (expects)
   {
      memcpy(ref->gpr[FIRST].w, expected, sizeof(expected));
      ref->pc = PROGRAM + words_count * 4;
   }
   ended   = spu_ref_run(ref, PROGRAM + words_count * 4, 100000);
   if (ended != SPU_REF_RETURNED)
   {
      printf("the reference ended with %d at %x: %08x\n", ended, (unsigned)ref->pc, (unsigned)spu_ref_ls32(ref, ref->pc));
      return 0;
   }
   args[0] = (uint64_t)(size_t)ctx.at;
   args[1] = (uint64_t)(size_t)ls;
   args[2] = PROGRAM;
   memset(&args[3], 0, sizeof(args) - 3 * sizeof(args[0]));
   called  = CG_NO;
   go(args, start);
   for (i = 0; i < 128; i++)
      for (k = 0; k < 4; k++)
      {
         uint32_t v, by;
         memcpy(&v, ctx.at + AT_GPR + i * 16 + (3 - k) * 4, 4);
         by = v - ref->gpr[i].w[k];
         if (by && by != (uint32_t)ulps && by != 0u - (uint32_t)ulps && !(ulps && !((v | ref->gpr[i].w[k]) << 1)))
         {
            if (good)
               printf("r%u[%u]: %08x, and is %08x\n", (unsigned)i, (unsigned)k, (unsigned)v, (unsigned)ref->gpr[i].w[k]);
            good = 0;
         }
      }
   if (!good)
      printf("left by %s\n", called < obj.symbols_size ? obj.obj_names + obj.obj_symbols[called].sym_name : "nothing");
   if (input.flags & SPU_CG_SAYS_WHERE)
   {
      /* (one of the pieces that begin as a chunk, or have two ways to them) */
      uint32_t is[2], part;
      memcpy(is, ctx.at + input.at[SPU_CG_AT_WHERE], 8);
      part = (is[0] - input.where[0]) * 4;
      if (is[1] != input.where[1] || piece_at(part) >= pieces_count)
      {
         printf("is in %08x%08x\n", (unsigned)is[1], (unsigned)is[0]);
         good = 0;
      }
   }
   if (memcmp(ls, ref->ls, LS_SIZE))
   {
      printf("local storage\n");
      good = 0;
   }
   return (int)good;
}

static void show(void)
{
   uint32_t i;
   for (i = 0; i < words_count; i++)
      printf("%s%08x", i && i % 8 == 0 ? "\n" : " ", (unsigned)words[i]);
   printf("\n");
}

static void values(void)
{
   uint32_t i, k;

   for (i = 0; i < 128; i++)
      for (k = 0; k < 4; k++)
         ref->gpr[i].w[k] = i >= FLOATS && i < FLOATS + 8 ? real() : value();
   /* (the same everywhere, often) */
   for (i = FIRST; i < FIRST + COUNT; i++)
      if (!below(4))
         set(i, ref->gpr[i].w[0], ref->gpr[i].w[0], ref->gpr[i].w[0], ref->gpr[i].w[0]);
   set(LOOPS, 1 + below(6), 0, 0, 0);
   set(NEAR_BY, 0x9000 + below(0x1000), 1, 2, 3);
   {
      /* one of those of the table, or past the program's end */
      const uint32_t some = table_at < pieces_count && pieces[table_at].table_count && below(4) ? pieces[table_at].table[below(pieces[table_at].table_count)] : PROGRAM + words_count * 4;
      set(TABLE, some, 1, 2, 3);
   }
   set(STEP, below(2) ? below(256) : 0u - below(256), 1, 2, 3);
   for (i = 0; i < 64; i++)
      spu_ref_set_ls32(ref, below(LS_SIZE / 4) * 4, value());
}

static void programs(uint32_t times)
{
   uint32_t n, k, bad = 0, done = 0;

   for (n = 0; n < times && bad < 4; n++)
   {
      const uint8_t *start;
      make(1 + (n % 3 ? below(MOST_BLOCKS) : 0), n % 5 ? 12 : 3);
      start = place();
      TEST_CHECK(start != NULL);
      if (!start)
      {
         show();
         bad++;
         continue;
      }
      for (k = 0; k < 4; k++)
      {
         values();
         if (!same(start, 0))
         {
            printf("program %u of %u, has %x\n", (unsigned)n, (unsigned)pieces_count, input.has);
            show();
            bad++;
            break;
         }
      }
      done++;
   }
   TEST_CHECK(!bad);
   TEST_CHECK(done == times || bad);
}

/* One at a time, of numbers that are exact enough for any way there is */
static void reals(void)
{
   uint32_t n, k, bad = 0, op;

   for (n = 0; n < 2048; n++)
   {
      const uint8_t *start;
      uint32_t word = n << 21;
      op = spu_ref_op[n];
      if (!is_real(op) && op != SPU_OP_CSFLT && op != SPU_OP_CUFLT)
         continue;
      memset(pieces, 0, sizeof(pieces));
      pieces_count = 1;
      words_count  = 0;
      if (word >> 28 > 7 && word >> 31)
      {
         if (n & 0x7F)
            continue;
         word = (word & 0xF0000000u) | FIRST << 21 | (FLOATS + 1) << 14 | FLOATS << 7 | (FLOATS + 2);
      }
      else if (op == SPU_OP_CSFLT || op == SPU_OP_CUFLT || op == SPU_OP_CFLTS || op == SPU_OP_CFLTU)
         word |= (op == SPU_OP_CSFLT || op == SPU_OP_CUFLT ? 155u : 173u) << 14 | FLOATS << 7 | FIRST;
      else
         word |= (op == SPU_OP_FREST || op == SPU_OP_FRSQEST ? 0u : FLOATS + 1u) << 14 | FLOATS << 7 | FIRST;
      emit(&pieces[0], word, FIRST);
      pieces[0].count = 1;
      lead(0, MOST_BLOCKS);
      origins();
      start = place();
      TEST_CHECK(start != NULL);
      for (k = 0; start && k < 200; k++)
      {
         values();
         if (op == SPU_OP_CSFLT || op == SPU_OP_CUFLT)
            set(FLOATS, value(), value(), any(), 0);
         if (!same(start, 1))
         {
            show();
            bad++;
            break;
         }
      }
   }
   TEST_CHECK(!bad);
}

static double double_of(const spu_ref_reg_t *v, int i)
{
   const uint64_t bits = (uint64_t)v->w[i * 2] << 32 | v->w[i * 2 + 1];
   double d;
   memcpy(&d, &bits, 8);
   return d;
}

/* Double precision, which the reference has not */
static void doubles(void)
{
   static const uint32_t ops[7] = { 0x2CC, 0x2CD, 0x2CE, 0x35C, 0x35D, 0x35E, 0x35F };
   uint32_t n, k, i, bad = 0;

   for (n = 0; n < 7; n++)
   {
      const uint8_t *start;
      memset(pieces, 0, sizeof(pieces));
      pieces_count = 1;
      words_count  = 0;
      emit(&pieces[0], ops[n] << 21 | (FLOATS + 1) << 14 | FLOATS << 7 | FIRST, FIRST);
      pieces[0].count = 1;
      lead(0, MOST_BLOCKS);
      origins();
      start = place();
      TEST_CHECK(start != NULL);
      for (k = 0; start && k < 200; k++)
      {
         spu_ref_reg_t r;
         for (i = 0; i < 6; i++)
         {
            const double d = ((double)(int32_t)any() * 1048576.0 + (double)below(1048576)) / (double)(1 << below(20));
            uint64_t bits;
            spu_ref_reg_t *const v = &ref->gpr[i < 4 ? FLOATS + i / 2 : FIRST];
            memcpy(&bits, &d, 8);
            v->w[i % 2 * 2]     = (uint32_t)(bits >> 32);
            v->w[i % 2 * 2 + 1] = (uint32_t)bits;
         }
         r = ref->gpr[FIRST];
         for (i = 0; i < 2; i++)
         {
            const double a = double_of(&ref->gpr[FLOATS], (int)i), b = double_of(&ref->gpr[FLOATS + 1], (int)i), t = double_of(&r, (int)i);
            const int once = (input.flags & SPU_CG_EXACT_DFMA) != 0;
            double d;
            uint64_t bits;
            switch (ops[n])
            {
               case 0x2CC: d = a + b; break;
               case 0x2CD: d = a - b; break;
               case 0x2CE: d = a * b; break;
               case 0x35C: d = once ? fma(a, b, t) : a * b + t; break;
               case 0x35D: d = once ? fma(a, b, -t) : a * b - t; break;
               case 0x35E: d = once ? fma(-a, b, t) : t - a * b; break;
               default:    d = once ? -fma(a, b, t) : -(a * b + t); break;
            }
            memcpy(&bits, &d, 8);
            expected[i * 2]     = (uint32_t)(bits >> 32);
            expected[i * 2 + 1] = (uint32_t)bits;
         }
         expects = 1;
         if (!same(start, 0))
         {
            show();
            bad++;
            break;
         }
      }
      expects = 0;
   }
   TEST_CHECK(!bad);
}

/* All that an SPU's numbers can be: at the ends, near each other, anywhere */
static uint32_t whole_real(uint32_t before)
{
   static const uint32_t some[] = { 0, 1, 0x007FFFFFu, 0x00800000u, 0x3F800000u, 0x7F7FFFFFu, 0x7F800000u, 0x7F800001u, 0x7FFFFFFFu, 0x7FC00000u, 0x3FFFFFFFu, 0x40000000u };
   const uint32_t sign = any() & 0x80000000u;
   switch (below(6))
   {
      case 0:  return some[below(sizeof(some) / sizeof(some[0]))] | sign;
      case 1:  return (before ^ below(8)) ^ sign;
      case 2:  return ((before & 0x7FFFFFFFu) + (below(5) << 23)) ^ sign;
      case 3:  return 0x3F000000u + below(0x2000000u) + sign;
      default: return any();
   }
}

/* The accurate ones, one after another so that each goes on with what others
 * gave: d = a op b, e = d op c with a, f = e op d; and one conversion */
static void exact(void)
{
   static const uint32_t two[] = { 0x2C4, 0x2C5, 0x2C6 };
   static const uint32_t more[] = { 0x3B8, 0x3B9, 0x2C2, 0x2CA, 0x3C2, 0x3CA, 0x3B0, 0x3B2, 0x3B4, 0x3B6 };
   const uint32_t a = FLOATS, b = FLOATS + 1, c = FLOATS + 2, d = FIRST + 1, e = FIRST + 2, f = FIRST + 3, g = FIRST + 4;
   uint32_t way, k, i, bad = 0;

   for (way = 0; way < 90 && !bad; way++)
   {
      const uint32_t first = way % 3, second = way / 3 % 3, last = way / 9, scale = below(128);
      const uint8_t *start;
      memset(pieces, 0, sizeof(pieces));
      pieces_count = 1;
      words_count  = 0;
      emit(&pieces[0], two[first] << 21 | b << 14 | a << 7 | d, d);
      emit(&pieces[0], (0xDu + second) << 28 | e << 21 | c << 14 | d << 7 | a, e);
      emit(&pieces[0], two[(first + second) % 3] << 21 | d << 14 | e << 7 | f, f);
      if (last > 5)
         emit(&pieces[0], more[last] << 21 | (last < 8 ? 173 - scale : 155 - (way & 1 ? 127 : scale)) << 14 | (last < 8 ? f : a) << 7 | g, g);
      else
         emit(&pieces[0], more[last] << 21 | (last > 1 ? b << 14 : 0) | (last == 1 || last > 3 ? a : f) << 7 | g, g);
      pieces[0].count = words_count;
      lead(0, MOST_BLOCKS);
      origins();
      start = place();
      TEST_CHECK(start != NULL);
      memcpy(ls + PROGRAM, swapped, words_count * 4);
      for (k = 0; start && k < 3000 && !bad; k++)
      {
         uint64_t args[7] = { 0, 0, 0, 0, 0, 0, 0 };
         const uint32_t at = PROGRAM;
         uint32_t of[3][4], is[4][4], want[4][4], before = any();
         memset(&ctx, 0, sizeof(ctx));
         memcpy(ctx.at + input.at[SPU_CG_AT_PC], &at, 4);
         for (i = 0; i < 12; i++)
            before = of[i % 3][i / 3] = whole_real(before);
         if (last == 1 && below(2))
            for (i = 0; i < 2; i++)
            {
               /* near what a double has to be cut off at */
               const uint64_t near_end = ((uint64_t)(below(2) ? 1023 + 128 : 1023 - 126) << 52) + (uint64_t)below(5) - 2 + ((uint64_t)any() << 63);
               memcpy(of[0] + i * 2, &near_end, 8);
            }
         memcpy(ctx.at + AT_GPR + a * 16, of[0], 48);
         for (i = 0; i < 4; i++)
         {
            const double x = spu_ref_wide(of[0][i]), y = spu_ref_wide(of[1][i]), z = spu_ref_wide(of[2][i]);
            double u, v, w;
            want[0][i] = spu_ref_narrow(first == 0 ? x + y : first == 1 ? x - y : x * y);
            u = spu_ref_wide(want[0][i]);
            v = u * z;
            want[1][i] = spu_ref_narrow(second == 0 ? x - v : second == 1 ? v + x : v - x);
            w = spu_ref_wide(want[1][i]);
            want[2][i] = spu_ref_narrow((first + second) % 3 == 0 ? w + u : (first + second) % 3 == 1 ? w - u : w * u);
            v = spu_ref_wide(want[2][i]);
            if (last == 2 || last == 3)
            {
               const uint32_t ends = last == 2 ? 0 : 0x7FFFFFFFu;
               want[3][i] = (last == 2 ? v > y : spu_ref_wide(want[2][i] & ends) > spu_ref_wide(of[1][i] & ends)) ? 0xFFFFFFFFu : 0;
            }
            else if (last == 4 || last == 5)
               want[3][i] = (last == 4 ? x == y : spu_ref_wide(of[0][i] & 0x7FFFFFFFu) == spu_ref_wide(of[1][i] & 0x7FFFFFFFu)) ? 0xFFFFFFFFu : 0;
            else if (last == 6 || last == 7)
            {
               uint32_t twice;
               for (u = v, twice = 0; twice < scale; twice++)
                  u *= 2.0;
               want[3][i] = last == 6 ? u >= 2147483648.0 ? 0x7FFFFFFFu : u <= -2147483648.0 ? 0x80000000u : (uint32_t)(int32_t)u
                     : u >= 4294967296.0 ? 0xFFFFFFFFu : u <= 0.0 ? 0 : (uint32_t)u;
            }
            else if (last > 7)
            {
               uint32_t half;
               u = last == 8 ? (double)(int32_t)of[0][i] : (double)of[0][i];
               for (half = way & 1 ? 127 : scale; half; half--)
                  u *= 0.5;
               want[3][i] = spu_ref_narrow(u);
            }
            else if (i & 1 && !last)
            {
               /* FESD */
               uint64_t bits;
               const uint32_t size = want[2][i] & 0x7FFFFFFFu;
               memcpy(&bits, &v, 8);
               if (size == 0x7F800000u)
                  bits = (bits & (uint64_t)1 << 63) | (uint64_t)0x7FF << 52;
               else if (size > 0x7F800000u)
                  bits = (uint64_t)0x7FF8 << 48;
               memcpy(want[3] + i - 1, &bits, 8);
            }
            else if (i & 1)
            {
               /* FRDS */
               uint64_t bits, size;
               memcpy(&bits, of[0] + i - 1, 8);
               size = bits << 1 >> 1;
               want[3][i - 1] = 0;
               want[3][i]     = size > (uint64_t)0x7FF << 52 ? 0x7FC00000u : (uint32_t)(bits >> 63) << 31
                     | (size >= (uint64_t)(1023 + 128) << 52 ? 0x7F800000u : size < (uint64_t)(1023 - 126) << 52 ? 0
                           : (uint32_t)((size - ((uint64_t)(1023 - 127) << 52)) >> 29));
            }
         }
         args[0] = (uint64_t)(size_t)ctx.at;
         args[1] = (uint64_t)(size_t)ls;
         args[2] = PROGRAM;
         go(args, start);
         memcpy(is, ctx.at + AT_GPR + d * 16, sizeof(is));
         for (i = 0; i < 16 && !bad; i++)
            if (is[i / 4][i % 4] != want[i / 4][i % 4])
            {
               printf("way %u, result %u of %08x %08x %08x (scale %u): %08x, and is %08x\n", (unsigned)way, (unsigned)i / 4, (unsigned)of[0][i % 4],
                     (unsigned)of[1][i % 4], (unsigned)of[2][i % 4], (unsigned)scale, (unsigned)is[i / 4][i % 4], (unsigned)want[i / 4][i % 4]);
               bad++;
            }
      }
   }
   TEST_CHECK(!bad);
}

/* Where a program divides or takes a root by an estimate and one step from
 * there, with the processor's own estimates: 0 the estimate of 1 / d, 1 that
 * of 1 / its root, 2 and 3 a quotient the two ways there are */
static void estimates(void)
{
   uint32_t way, k, i, bad = 0;
   const uint32_t n = FLOATS, d = FLOATS + 1, one = FIRST + 1, r = FIRST + 2, x = FIRST + 3, q = FIRST + 4;

   for (way = 0; way < 4; way++)
   {
      const uint8_t *start;
      memset(pieces, 0, sizeof(pieces));
      pieces_count = 1;
      words_count  = 0;
      emit(&pieces[0], 0x082u << 23 | 0x3F80u << 7 | one, one);
      emit(&pieces[0], (way == 1 ? 0x1B9u : 0x1B8u) << 21 | d << 7 | x, x);
      emit(&pieces[0], 0x3D4u << 21 | x << 14 | d << 7 | (way < 2 ? FIRST : r), way < 2 ? FIRST : r);
      if (way == 2)
      {
         emit(&pieces[0], 0x2C6u << 21 | r << 14 | n << 7 | q, q);
         emit(&pieces[0], 0xD0000000u | x << 21 | d << 14 | q << 7 | n, x);
         emit(&pieces[0], 0xE0000000u | FIRST << 21 | r << 14 | x << 7 | q, FIRST);
      }
      else if (way == 3)
      {
         emit(&pieces[0], 0xD0000000u | x << 21 | d << 14 | r << 7 | one, x);
         emit(&pieces[0], 0xE0000000u | q << 21 | r << 14 | x << 7 | r, q);
         emit(&pieces[0], 0x2C6u << 21 | q << 14 | n << 7 | FIRST, FIRST);
      }
      pieces[0].count = words_count;
      lead(0, MOST_BLOCKS);
      origins();
      start = place();
      TEST_CHECK(start != NULL);
      memcpy(ls + PROGRAM, swapped, words_count * 4);
      for (k = 0; start && k < 200 && !bad; k++)
      {
         uint64_t args[7] = { 0, 0, 0, 0, 0, 0, 0 };
         const uint32_t at = PROGRAM;
         float of[2][4], is[4];
         memset(&ctx, 0, sizeof(ctx));
         memcpy(ctx.at + input.at[SPU_CG_AT_PC], &at, 4);
         for (i = 0; i < 4; i++)
         {
            of[0][i] = (float)((int)below(4097) - 2048) / (float)(1 << below(8));
            of[1][i] = (float)(1 + below(4096)) / (float)(1 << below(12));
         }
         memcpy(ctx.at + AT_GPR + n * 16, of[0], 16);
         memcpy(ctx.at + AT_GPR + d * 16, of[1], 16);
         args[0] = (uint64_t)(size_t)ctx.at;
         args[1] = (uint64_t)(size_t)ls;
         args[2] = PROGRAM;
         go(args, start);
         memcpy(is, ctx.at + AT_GPR + FIRST * 16, 16);
         for (i = 0; i < 4; i++)
         {
            const double v = (double)is[i], by = (double)of[1][i];
            const double off = way == 0 ? v * by - 1.0 : way == 1 ? v * v * by - 1.0 : 0.0;
            volatile float exact = of[0][i] / of[1][i];
            if (way < 2 ? off > 0.001 || off < -0.001 : is[i] != exact)
            {
               printf("way %u: %g and %g give %g\n", (unsigned)way, (double)of[0][i], by, v);
               bad++;
            }
         }
      }
   }
   TEST_CHECK(!bad);
}

/* What is asked of somebody else: that it is, and with what */
static void others(void)
{
   uint32_t n;

   for (n = 0; n < 6; n++)
   {
      static const uint32_t channels[5] = { 28, 30, 3, 4, 29 };
      memset(pieces, 0, sizeof(pieces));
      memset(&put, 0, sizeof(put));
      pieces_count = 1;
      words_count  = 0;
      waits        = 1;
      put.wr_where   = SPU_CG_FROM_REG;
      put.wr_reg     = NEAR_BY;
      put.wr_only_at = PROGRAM;
      emit(&pieces[0], n < 5 ? 0x00Fu << 21 | channels[n] << 7 | FIRST : 0x10Du << 21 | 21 << 7 | FIRST, FIRST);
      pieces[0].count = 1;
      lead(0, MOST_BLOCKS);
      origins();
      TEST_CHECK(place() != NULL);
      TEST_CHECK(spu_cg_calls(spu, SPU_CG_WAIT_CHANNEL) == (n < 4));
      TEST_CHECK(spu_cg_calls(spu, SPU_CG_WAIT_IN_MBOX) == (n == 4));
      TEST_CHECK(spu_cg_calls(spu, SPU_CG_PUTLLC16) == (n == 5));
      waits = 0;
   }
}

/* Anything at all is either refused or good */
static void anything(void)
{
   uint32_t n, i, k, symbol;
   int inside;

   for (n = 0; n < 20000; n++)
   {
      make(1 + below(MOST_BLOCKS), 4);
      for (i = 0; i < 3; i++)
         words[below(words_count)] = any() ^ any() >> 7;
      for (i = 0; i < words_count; i++)
         swapped[i] = swap(words[i]);
      input.code       = swapped;
      input.code_count = words_count;
      cg_object_reset(&obj);
      if (spu_cg_translate(spu, &obj, &input))
         for (k = 0; k < spu_cg_count(spu); k++)
            TEST_CHECK(cg_check(spu_cg_function(spu, k, &symbol, &inside)));
   }
}

static uint32_t sum_of(uint32_t h, const void *data, size_t size)
{
   const uint8_t *at = (const uint8_t*)data;
   while (size--)
      h = (h ^ *at++) * 16777619u;
   return h;
}

/* What was translated, down to the last byte, as one number: its name in
 * the cache is made from that */
static uint32_t translated(void)
{
   uint32_t i, h = 2166136261u, symbol;
   int inside;

   for (i = 0; i < words_count; i++)
      swapped[i] = swap(words[i]);
   input.code       = swapped;
   input.code_count = words_count;
   cg_object_reset(&obj);
   if (!spu_cg_translate(spu, &obj, &input))
      return 0;
   for (i = 0; i < spu_cg_count(spu); i++)
   {
      const struct cg_function *const f = spu_cg_function(spu, i, &symbol, &inside);
      h = sum_of(h, &symbol, sizeof(symbol));
      h = sum_of(h, f->ins, f->ins_size * sizeof(*f->ins));
      h = sum_of(h, f->blocks, f->blocks_size * sizeof(*f->blocks));
      h = sum_of(h, f->lists, f->lists_size * sizeof(*f->lists));
      cg_optimize(spu_cg_function(spu, i, &symbol, &inside));
   }
   return sum_of(h, obj.obj_names, obj.names_size);
}

/* The same whatever was translated in front of it */
static void again(void)
{
   uint32_t n, bad = 0;

   for (n = 0; n < 1000 && !bad; n++)
   {
      const uint32_t was = seed;
      uint32_t sum;
      make(1 + below(MOST_BLOCKS), 12);
      sum = translated();
      make(1 + below(MOST_BLOCKS), 20);
      translated();
      seed = was;
      make(1 + below(MOST_BLOCKS), 12);
      if (translated() != sum)
      {
         printf("not the same again\n");
         show();
         bad++;
      }
      seed ^= n * 77777u + 1;
      seed |= !seed;
   }
   TEST_CHECK(!bad);
}

/* Local storage is there three times over, one after the other */
static uint8_t *storage(void)
{
   FILE *const file = tmpfile();
   uint8_t *at;
   uint32_t i;

   if (!file || fseek(file, LS_SIZE - 1, SEEK_SET) || fputc(0, file) == EOF || fflush(file))
      return NULL;
   at = (uint8_t*)mmap(NULL, LS_SIZE * 3, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
   if (at == (uint8_t*)MAP_FAILED)
      return NULL;
   for (i = 0; i < 3; i++)
      if (mmap(at + i * LS_SIZE, LS_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fileno(file), 0) == MAP_FAILED)
         return NULL;
   return at + LS_SIZE;
}

int main(int argc, char **argv)
{
   struct { unsigned int has, flags; } levels[3];
   uint32_t count = 0, i;
   const uint32_t times = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 0) : 1500;

   /* As the threads that run these have it: towards 0, and no denormals */
#ifdef __x86_64__
   _mm_setcsr(0xFFC0);
#else
   {
      const uint64_t mode = 0x01C00000u;
      __asm__ volatile ("msr fpcr, %0" : : "r" (mode));
   }
#endif
   if (argc > 2)
      seed = (uint32_t)strtoul(argv[2], NULL, 0) | 1;
   code = (uint8_t*)mmap(NULL, ROOM, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
   ls   = storage();
   ref  = (spu_ref_t*)calloc(1, sizeof(*ref));
   spu  = spu_cg_new();
   if (code == (uint8_t*)MAP_FAILED || !ls || !ref || !spu)
   {
      printf("SKIP: test_spu_cg\n");
      return 0;
   }
#ifdef __x86_64__
   if (!__builtin_cpu_supports("sse4.1"))
   {
      printf("SKIP: test_spu_cg\n");
      return 0;
   }
   memcpy(code, enter_code, sizeof(enter_code));
#endif
   cg_object_init(&obj);
   for (i = 0; i < SPU_CG_AT_COUNT; i++)
      input.at[i] = 3000 + i * 32;
   input.at[SPU_CG_AT_PC]      = 16;
   input.at[SPU_CG_AT_STATE]   = 20;
   input.at[SPU_CG_AT_GPR]     = AT_GPR;
   input.at[SPU_CG_AT_QUEUE]   = 5000;
   input.at[SPU_CG_AT_MIRROR]  = AT_MIRROR;
   input.lower                 = PROGRAM;
   input.entry                 = PROGRAM;
   input.name                  = "spu-test";
   input.name_length           = 8;
   input.chunk_name            = "";
   input.command_size          = 16;
   input.cmd_tag               = 1;
   input.cmd_size              = 2;
   input.cmd_lsa               = 4;
   input.cmd_eal               = 8;
   input.where[0]              = 0x56780000u;
   input.where[1]              = 0x12345678u;
   input.lut_frest             = spu_ref_frest_fraction_lut;
   input.lut_frsqest           = spu_ref_frsqest_fraction_lut;
   input.block                 = at_block;
   input.begins                = at_begins;
   input.leads                 = at_leads;
   input.targets               = at_targets;
   input.pattern               = at_pattern;

   levels[count].has     = CG_HAS_SSE41;
   levels[count++].flags = 0;
#ifdef __aarch64__
   levels[count].has     = CG_ARM64;
   levels[count++].flags = SPU_CG_FMA | SPU_CG_EXACT_DFMA;
#else
   if (__builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") && __builtin_cpu_supports("bmi2"))
   {
      levels[count].has     = CG_HAS_SSE41 | CG_HAS_AVX | CG_HAS_AVX2 | CG_HAS_FMA | CG_HAS_BMI2;
      levels[count++].flags = SPU_CG_FMA | SPU_CG_AVX | SPU_CG_EXACT_DFMA;
      if (__builtin_cpu_supports("avx512vl") && __builtin_cpu_supports("avx512bw") && __builtin_cpu_supports("avx512dq")
            && __builtin_cpu_supports("avx512vbmi") && __builtin_cpu_supports("avx512vnni") && __builtin_cpu_supports("gfni"))
      {
         levels[count].has     = levels[count - 1].has | CG_HAS_AVX512 | CG_HAS_VBMI | CG_HAS_VNNI | CG_HAS_GFNI;
         levels[count++].flags = SPU_CG_FMA | SPU_CG_AVX | SPU_CG_EXACT_DFMA | SPU_CG_AVX512 | SPU_CG_AVX512_ICL | SPU_CG_GFNI | SPU_CG_VNNI;
      }
   }
#endif
   for (i = 0; i < count; i++)
   {
      input.has   = levels[i].has;
      input.flags = levels[i].flags | (i ? 0 : SPU_CG_EXACT_CHECK | SPU_CG_EXACT_DFMA);
      programs(times);
      input.flags ^= SPU_CG_FAST_PERMB2;
      programs(times / 4);
      whole        = 1;
      input.flags |= SPU_CG_WHOLE;
      programs(times);
      anything();
      whole        = 0;
      input.flags &= ~(unsigned int)SPU_CG_WHOLE;
      input.flags |= SPU_CG_UNCHECKED | SPU_CG_SAYS_WHERE | SPU_CG_ASKS_DMA;
      programs(times / 4);
      anything();
      input.flags &= ~(unsigned int)(SPU_CG_UNCHECKED | SPU_CG_SAYS_WHERE | SPU_CG_ASKS_DMA);
      reals();
      input.flags |= SPU_CG_LOOSE;
      programs(times / 4);
      reals();
      input.flags |= SPU_CG_RELAXED;
      programs(times / 4);
      reals();
      estimates();
      input.flags &= ~(unsigned int)(SPU_CG_LOOSE | SPU_CG_RELAXED);
      input.flags |= SPU_CG_ACCURATE;
      programs(times / 4);
      reals();
      exact();
      floats = ref->exact = 1;
      programs(times);
      whole        = 1;
      input.flags |= SPU_CG_WHOLE;
      programs(times / 2);
      whole        = floats = ref->exact = 0;
      TEST_CHECK(around > times / 50 || !(input.has & CG_HAS_AVX2));
      input.flags &= ~(unsigned int)SPU_CG_WHOLE;
      input.flags &= ~(unsigned int)SPU_CG_ACCURATE;
      again();
      doubles();
      others();
      anything();
   }
   cg_object_free(&obj);
   spu_cg_free(spu);
   free(ref);
   munmap(code, ROOM);
   if (test_failures)
      return 1;
   printf("PASS: test_spu_cg\n");
   return 0;
}
#else
int main(void)
{
   printf("SKIP: test_spu_cg\n");
   return 0;
}
#endif
