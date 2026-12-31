/* The code generator (Emu/CPU/cg_ir.h): functions made at random - whole
 * numbers of every width, addresses, loads and stores either way around,
 * calls, branches and loops - run as machine code and worked out here step
 * by step. The registers, all memory and what was called with what have to
 * be the same, with and without the instructions not every processor has,
 * and with so many values at a time that they do not fit the registers.
 *
 * Floating point and vectors are in between all that. A number that is none
 * is as the processor makes it: the first of two that are not stays. */

/* (MAP_ANONYMOUS) */
#define _DEFAULT_SOURCE
#include <string.h>

#include "../../Emu/CPU/cg_ir.h"
#include "../../Emu/CPU/x64_emit.h"
#include "test_common.h"

#if (defined(__x86_64__) || defined(__aarch64__)) && defined(__unix__)
#include <sys/mman.h>
#ifdef __x86_64__
#include <cpuid.h>
#include <immintrin.h>
#define compile(f, has, code, room) cg_x64_compile(f, has, code, room)
#else
#include <arm_neon.h>
#define compile(f, has, code, room) ((void)(has), cg_a64_compile(f, code, room))
#endif

#define MEMORY 256
#define CALLS  64
#define INSTRUCTIONS 65536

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
   uint8_t  memory[MEMORY + 32];
   uint64_t called[CALLS][4];
   uint32_t calls;
};

static struct world *now;

#ifdef __x86_64__
/* The other 16, which nobody keeps */
__attribute__((target("avx512f,avx512vl")))
static void mess_avx512(void)
{
   __asm__ volatile ("vpternlogd $255, %%zmm16, %%zmm16, %%zmm16\n vmovdqa64 %%zmm16, %%zmm17\n vmovdqa64 %%zmm16, %%zmm18\n"
      "vmovdqa64 %%zmm16, %%zmm19\n vmovdqa64 %%zmm16, %%zmm20\n vmovdqa64 %%zmm16, %%zmm21\n vmovdqa64 %%zmm16, %%zmm22\n"
      "vmovdqa64 %%zmm16, %%zmm23\n vmovdqa64 %%zmm16, %%zmm24\n vmovdqa64 %%zmm16, %%zmm25\n vmovdqa64 %%zmm16, %%zmm26\n"
      "vmovdqa64 %%zmm16, %%zmm27\n vmovdqa64 %%zmm16, %%zmm28\n vmovdqa64 %%zmm16, %%zmm29\n vmovdqa64 %%zmm16, %%zmm30\n"
      "vmovdqa64 %%zmm16, %%zmm31" : : : "xmm16", "xmm17", "xmm18", "xmm19", "xmm20", "xmm21", "xmm22", "xmm23", "xmm24", "xmm25",
      "xmm26", "xmm27", "xmm28", "xmm29", "xmm30", "xmm31");
}

static void mess_high(void)
{
   if (__builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512vl"))
      mess_avx512();
}

#else
static void mess_high(void)
{
}
#endif

static uint64_t callee(uint64_t a, uint64_t b, uint64_t c)
{
   if (now->calls < CALLS)
   {
      now->called[now->calls][0] = a;
      now->called[now->calls][1] = b;
      now->called[now->calls][2] = c;
   }
   now->calls++;
   mess_high();
   now->memory[a % MEMORY] ^= (uint8_t)b;
   return (a ^ (b << 7)) + c;
}

#ifdef __x86_64__
__attribute__((target("avx")))
static void mess_avx(void)
{
   __asm__ volatile ("vzeroall" : : : "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "xmm8",
      "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15");
}

/* As that, and nothing is left of what it need not keep */
static uint64_t callee_mess(uint64_t a, uint64_t b, uint64_t c)
{
   const uint64_t r = callee(a, b, c);
   if (__builtin_cpu_supports("avx"))
      mess_avx();
   __asm__ volatile ("mov $-1, %%rcx\n mov %%rcx, %%rdx\n mov %%rcx, %%rsi\n mov %%rcx, %%rdi\n mov %%rcx, %%r8\n"
      "mov %%rcx, %%r9\n mov %%rcx, %%r10\n mov %%rcx, %%r11" : : : "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11");
   return r;
}
#else
/* As that, and nothing is left of what it need not keep */
static uint64_t callee_mess(uint64_t a, uint64_t b, uint64_t c)
{
   const uint64_t r = callee(a, b, c);
   __asm__ volatile ("mov x1, #-1\n mov x2, x1\n mov x3, x1\n mov x4, x1\n mov x5, x1\n mov x6, x1\n mov x7, x1\n mov x8, x1\n"
      "mov x9, x1\n mov x10, x1\n mov x11, x1\n mov x12, x1\n mov x13, x1\n mov x14, x1\n mov x15, x1\n mov x16, x1\n mov x17, x1\n"
      : : : "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17");
   __asm__ volatile ("movi v0.16b, #255\n movi v1.16b, #255\n movi v2.16b, #255\n movi v3.16b, #255\n movi v4.16b, #255\n"
      "movi v5.16b, #255\n movi v6.16b, #255\n movi v7.16b, #255\n movi v16.16b, #255\n movi v17.16b, #255\n movi v18.16b, #255\n"
      "movi v19.16b, #255\n movi v20.16b, #255\n movi v21.16b, #255\n movi v22.16b, #255\n movi v23.16b, #255\n movi v24.16b, #255\n"
      "movi v25.16b, #255\n movi v26.16b, #255\n movi v27.16b, #255\n movi v28.16b, #255\n movi v29.16b, #255\n movi v30.16b, #255\n"
      "movi v31.16b, #255\n fmov d8, d8\n fmov d9, d9\n fmov d10, d10\n fmov d11, d11\n fmov d12, d12\n fmov d13, d13\n fmov d14, d14\n fmov d15, d15\n"
      : : : "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23", "v24", "v25",
      "v26", "v27", "v28", "v29", "v30", "v31");
   return r;
}
#endif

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

/* -- vectors ------------------------------------------------------------- */

union vec
{
   uint8_t  u8[32];
   int8_t   s8[32];
   uint16_t u16[16];
   int16_t  s16[16];
   uint32_t u32[8];
   int32_t  s32[8];
   uint64_t u64[4];
   int64_t  s64[4];
   float    f32[8];
   double   f64[4];
};

static union vec *vectors;

/* (as it is written: which number that is none it gives does not depend on
 * who works it out) */
static double callee3(double a, double b, double c)
{
   union { double d; uint64_t u; } x, y, z;
   volatile uint64_t mixed;
   x.d = a;
   y.d = b;
   z.d = c;
   mixed = x.u ^ (y.u << 9) ^ (z.u >> 3);
   x.u = mixed;
   mess_high();
   return x.d;
}

static int bytes_of(int type)
{
   return type == CG_F32 ? 4 : type == CG_F64 ? 8 : type == CG_V128 ? 16 : 32;
}

#ifdef __x86_64__
static double op64(int op, double a, double b)
{
   volatile double x = a, y = b;
   union { double d; uint64_t u; } n;
   if (a != a || b != b)
   {
      n.d = a != a ? a : b;
      n.u |= (uint64_t)1 << 51;
      return n.d;
   }
   switch (op)
   {
      case 0: x = x + y; break;
      case 1: x = x - y; break;
      case 2: x = x * y; break;
      case 3: x = x / y; break;
   }
   n.d = x;
   if (x != x)
      n.u = (uint64_t)0xFFF8 << 48;
   return n.d;
}

static void op32(int op, const float *a, const float *b, float *to)
{
   volatile float x = *a, y = *b;
   union { float f; uint32_t u; } n;
   if (x != x || y != y)
   {
      memcpy(&n, x != x ? a : b, 4);
      n.u |= 1u << 22;
      memcpy(to, &n, 4);
      return;
   }
   switch (op)
   {
      case 0: x = x + y; break;
      case 1: x = x - y; break;
      case 2: x = x * y; break;
      case 3: x = x / y; break;
   }
   n.f = x;
   if (x != x)
      n.u = 0xFFC00000u;
   memcpy(to, &n, 4);
}
#else
/* (which of two that are no number is left is the processor's) */
static double op64(int op, double a, double b)
{
   double r = 0;
   switch (op)
   {
      case 0: __asm__ ("fadd %d0, %d1, %d2" : "=w" (r) : "w" (a), "w" (b)); break;
      case 1: __asm__ ("fsub %d0, %d1, %d2" : "=w" (r) : "w" (a), "w" (b)); break;
      case 2: __asm__ ("fmul %d0, %d1, %d2" : "=w" (r) : "w" (a), "w" (b)); break;
      case 3: __asm__ ("fdiv %d0, %d1, %d2" : "=w" (r) : "w" (a), "w" (b)); break;
   }
   return r;
}

static void op32(int op, const float *a, const float *b, float *to)
{
   float r = 0;
   switch (op)
   {
      case 0: __asm__ ("fadd %s0, %s1, %s2" : "=w" (r) : "w" (*a), "w" (*b)); break;
      case 1: __asm__ ("fsub %s0, %s1, %s2" : "=w" (r) : "w" (*a), "w" (*b)); break;
      case 2: __asm__ ("fmul %s0, %s1, %s2" : "=w" (r) : "w" (*a), "w" (*b)); break;
      case 3: __asm__ ("fdiv %s0, %s1, %s2" : "=w" (r) : "w" (*a), "w" (*b)); break;
   }
   *to = r;
}
#endif

static int fholds(int cond, double a, double b)
{
   const int none = a != a || b != b;
   switch (cond)
   {
      case CG_F_OGT: return a > b;
      case CG_F_OGE: return a >= b;
      case CG_F_ULT: return none || a < b;
      case CG_F_ULE: return none || a <= b;
      case CG_F_UNO: return none;
      case CG_F_ORD: return !none;
      case CG_F_ONE: return !none && a != b;
      case CG_F_UEQ: return none || a == b;
      case CG_F_OEQ: return a == b;
      case CG_F_UNE: return a != b;
      case 10: return a < b;
      case 11: return a <= b;
      case 12: return none || a > b;
   }
   return none || a >= b;
}

static int64_t within(int64_t v, int64_t low, int64_t high)
{
   return v < low ? low : v > high ? high : v;
}

#define EACH(n, what) for (i = 0; i < n; i++) what; break

static void work_v2(int op, const union vec *a, const union vec *b, union vec *r)
{
   int i;
   switch (op)
   {
      case CG_ADD_8:  EACH(16, r->u8[i]  = (uint8_t)(a->u8[i] + b->u8[i]));
      case CG_ADD_16: EACH(8,  r->u16[i] = (uint16_t)(a->u16[i] + b->u16[i]));
      case CG_ADD_32: EACH(4,  r->u32[i] = a->u32[i] + b->u32[i]);
      case CG_ADD_64: EACH(2,  r->u64[i] = a->u64[i] + b->u64[i]);
      case CG_SUB_8:  EACH(16, r->u8[i]  = (uint8_t)(a->u8[i] - b->u8[i]));
      case CG_SUB_16: EACH(8,  r->u16[i] = (uint16_t)(a->u16[i] - b->u16[i]));
      case CG_SUB_32: EACH(4,  r->u32[i] = a->u32[i] - b->u32[i]);
      case CG_SUB_64: EACH(2,  r->u64[i] = a->u64[i] - b->u64[i]);
      case CG_MUL_16: EACH(8,  r->u16[i] = (uint16_t)((uint32_t)a->u16[i] * b->u16[i]));
      case CG_MUL_32: EACH(4,  r->u32[i] = a->u32[i] * b->u32[i]);
      case CG_AND_X:  EACH(2,  r->u64[i] = a->u64[i] & b->u64[i]);
      case CG_ANDNOT_X: EACH(2, r->u64[i] = ~a->u64[i] & b->u64[i]);
      case CG_OR_X:   EACH(2,  r->u64[i] = a->u64[i] | b->u64[i]);
      case CG_XOR_X:  EACH(2,  r->u64[i] = a->u64[i] ^ b->u64[i]);
      case CG_ADDS_S8:  EACH(16, r->s8[i]  = (int8_t)within(a->s8[i] + b->s8[i], -128, 127));
      case CG_ADDS_S16: EACH(8,  r->s16[i] = (int16_t)within(a->s16[i] + b->s16[i], -32768, 32767));
      case CG_ADDS_U8:  EACH(16, r->u8[i]  = (uint8_t)within(a->u8[i] + b->u8[i], 0, 255));
      case CG_ADDS_U16: EACH(8,  r->u16[i] = (uint16_t)within(a->u16[i] + b->u16[i], 0, 65535));
      case CG_SUBS_S8:  EACH(16, r->s8[i]  = (int8_t)within(a->s8[i] - b->s8[i], -128, 127));
      case CG_SUBS_S16: EACH(8,  r->s16[i] = (int16_t)within(a->s16[i] - b->s16[i], -32768, 32767));
      case CG_SUBS_U8:  EACH(16, r->u8[i]  = (uint8_t)within(a->u8[i] - b->u8[i], 0, 255));
      case CG_SUBS_U16: EACH(8,  r->u16[i] = (uint16_t)within(a->u16[i] - b->u16[i], 0, 65535));
      case CG_EQ_8:   EACH(16, r->u8[i]  = (uint8_t)(a->u8[i] == b->u8[i] ? 0xFF : 0));
      case CG_EQ_16:  EACH(8,  r->u16[i] = (uint16_t)(a->u16[i] == b->u16[i] ? 0xFFFF : 0));
      case CG_EQ_32:  EACH(4,  r->u32[i] = a->u32[i] == b->u32[i] ? 0xFFFFFFFFu : 0);
      case CG_EQ_64:  EACH(2,  r->s64[i] = a->u64[i] == b->u64[i] ? -1 : 0);
      case CG_GT_S8:  EACH(16, r->u8[i]  = (uint8_t)(a->s8[i] > b->s8[i] ? 0xFF : 0));
      case CG_GT_S16: EACH(8,  r->u16[i] = (uint16_t)(a->s16[i] > b->s16[i] ? 0xFFFF : 0));
      case CG_GT_S32: EACH(4,  r->u32[i] = a->s32[i] > b->s32[i] ? 0xFFFFFFFFu : 0);
      case CG_GT_S64: EACH(2,  r->s64[i] = a->s64[i] > b->s64[i] ? -1 : 0);
      case CG_MIN_S8:  EACH(16, r->s8[i]  = a->s8[i]  < b->s8[i]  ? a->s8[i]  : b->s8[i]);
      case CG_MIN_S16: EACH(8,  r->s16[i] = a->s16[i] < b->s16[i] ? a->s16[i] : b->s16[i]);
      case CG_MIN_S32: EACH(4,  r->s32[i] = a->s32[i] < b->s32[i] ? a->s32[i] : b->s32[i]);
      case CG_MIN_U8:  EACH(16, r->u8[i]  = a->u8[i]  < b->u8[i]  ? a->u8[i]  : b->u8[i]);
      case CG_MIN_U16: EACH(8,  r->u16[i] = a->u16[i] < b->u16[i] ? a->u16[i] : b->u16[i]);
      case CG_MIN_U32: EACH(4,  r->u32[i] = a->u32[i] < b->u32[i] ? a->u32[i] : b->u32[i]);
      case CG_MAX_S8:  EACH(16, r->s8[i]  = a->s8[i]  > b->s8[i]  ? a->s8[i]  : b->s8[i]);
      case CG_MAX_S16: EACH(8,  r->s16[i] = a->s16[i] > b->s16[i] ? a->s16[i] : b->s16[i]);
      case CG_MAX_S32: EACH(4,  r->s32[i] = a->s32[i] > b->s32[i] ? a->s32[i] : b->s32[i]);
      case CG_MAX_U8:  EACH(16, r->u8[i]  = a->u8[i]  > b->u8[i]  ? a->u8[i]  : b->u8[i]);
      case CG_MAX_U16: EACH(8,  r->u16[i] = a->u16[i] > b->u16[i] ? a->u16[i] : b->u16[i]);
      case CG_MAX_U32: EACH(4,  r->u32[i] = a->u32[i] > b->u32[i] ? a->u32[i] : b->u32[i]);
      case CG_BYTES:   EACH(16, r->u8[i]  = (uint8_t)(b->u8[i] & 0x80 ? 0 : a->u8[b->u8[i] & 15]));
      case CG_WORDS:   EACH(4,  r->u32[i] = a->u32[b->u32[i] & 3]);
      case CG_SHL_32:  EACH(4,  r->u32[i] = b->u32[i] > 31 ? 0 : a->u32[i] << b->u32[i]);
      case CG_LSHR_32: EACH(4,  r->u32[i] = b->u32[i] > 31 ? 0 : a->u32[i] >> b->u32[i]);
      case CG_ASHR_32: EACH(4,  r->s32[i] = a->s32[i] >> (b->u32[i] > 31 ? 31 : b->u32[i]));
      default: break;
   }
   if (op >= CG_FADD_4F32 && op <= CG_FDIV_4F32)
      for (i = 0; i < 4; i++)
         op32(op - CG_FADD_4F32, &a->f32[i], &b->f32[i], &r->f32[i]);
   else if (op >= CG_FADD_4F64 && op <= CG_FDIV_4F64)
      for (i = 0; i < 4; i++)
         r->f64[i] = op64(op - CG_FADD_4F64, a->f64[i], b->f64[i]);
   else if (op >= CG_FADD_2F64 && op <= CG_FDIV_2F64)
      for (i = 0; i < 2; i++)
         r->f64[i] = op64(op - CG_FADD_2F64, a->f64[i], b->f64[i]);
   else if (op >= CG_FADD_F32 && op <= CG_FDIV_F32)
      op32(op - CG_FADD_F32, &a->f32[0], &b->f32[0], &r->f32[0]);
   else if (op >= CG_FADD_F64 && op <= CG_FDIV_F64)
      r->f64[0] = op64(op - CG_FADD_F64, a->f64[0], b->f64[0]);
   else if (op == CG_FMIN_2F64)
      for (i = 0; i < 2; i++)
         r->f64[i] = a->f64[i] < b->f64[i] ? a->f64[i] : b->f64[i];
   else if (op >= CG_OGT_4F32)
      for (i = 0; i < 4; i++)
         r->u32[i] = fholds(op - CG_OGT_4F32, (double)a->f32[i], (double)b->f32[i]) ? 0xFFFFFFFFu : 0;
}

#ifdef __x86_64__
/* By the processor itself: what is tried is what these are encoded as and
 * where their operands are */
__attribute__((target("avx2,fma")))
static void work_v1(int op, const union vec *a, uint64_t number, union vec *r, uint64_t *out)
{
   const __m128i x = _mm_loadu_si128((const __m128i*)a);
   const __m128  f = _mm_castsi128_ps(x);
   const __m128d d = _mm_castsi128_pd(x);
   __m128i v = _mm_setzero_si128();

   switch (op)
   {
      case CG_F32_F64:   v = _mm_castpd_si128(_mm_cvtss_sd(d, f)); break;
      case CG_F64_F32:   v = _mm_castps_si128(_mm_cvtsd_ss(f, d)); break;
      case CG_4F32_4F64: _mm256_storeu_pd(r->f64, _mm256_cvtps_pd(f)); return;
      case CG_4F64_4F32: v = _mm_castps_si128(_mm256_cvtpd_ps(_mm256_loadu_pd(a->f64))); break;
      case CG_4I32_4F32: v = _mm_castps_si128(_mm_cvtepi32_ps(x)); break;
      case CG_4F32_4I32: v = _mm_cvttps_epi32(f); break;
      case CG_SQRT_F32:  v = _mm_castps_si128(_mm_sqrt_ss(f)); break;
      case CG_SQRT_F64:  v = _mm_castpd_si128(_mm_sqrt_sd(d, d)); break;
      case CG_SQRT_4F32: v = _mm_castps_si128(_mm_sqrt_ps(f)); break;
      case CG_NEAR_INV_4F32:      v = _mm_castps_si128(_mm_rcp_ps(f)); break;
      case CG_NEAR_INV_SQRT_4F32: v = _mm_castps_si128(_mm_rsqrt_ps(f)); break;
      case CG_NEAR_4F32:  v = _mm_castps_si128(_mm_round_ps(f, 8)); break;
      case CG_FLOOR_4F32: v = _mm_castps_si128(_mm_round_ps(f, 9)); break;
      case CG_CEIL_4F32:  v = _mm_castps_si128(_mm_round_ps(f, 10)); break;
      case CG_TRUNC_4F32: v = _mm_castps_si128(_mm_round_ps(f, 11)); break;
      case CG_NEAR_F64:  v = _mm_castpd_si128(_mm_round_sd(d, d, 8)); break;
      case CG_FLOOR_F64: v = _mm_castpd_si128(_mm_round_sd(d, d, 9)); break;
      case CG_CEIL_F64:  v = _mm_castpd_si128(_mm_round_sd(d, d, 10)); break;
      case CG_TRUNC_F64: v = _mm_castpd_si128(_mm_round_sd(d, d, 11)); break;
      case CG_2F32_2F64: v = _mm_castpd_si128(_mm_cvtps_pd(f)); break;
      case CG_2F64_2F32: v = _mm_castps_si128(_mm_cvtpd_ps(d)); break;
      case CG_NEG_4F64: _mm256_storeu_pd(r->f64, _mm256_xor_pd(_mm256_loadu_pd(a->f64), _mm256_set1_pd(-0.0))); return;
      case CG_I8_I16:  v = _mm_cvtepi8_epi16(x); break;
      case CG_I16_I32: v = _mm_cvtepi16_epi32(x); break;
      case CG_I32_I64: v = _mm_cvtepi32_epi64(x); break;
      case CG_BITS_I32_F32: r->u32[0] = (uint32_t)number; return;
      case CG_BITS_I64_F64: r->u64[0] = number; return;
      case CG_I64_F64: r->f64[0] = (double)(int64_t)number; return;
      case CG_BITS_F32_I32: *out = a->u32[0]; return;
      case CG_BITS_F64_I64: *out = a->u64[0]; return;
      case CG_F64_I32: *out = (uint32_t)_mm_cvttsd_si32(d); return;
      case CG_F64_I64: *out = (uint64_t)_mm_cvttsd_si64(d); return;
      case CG_SIGNS_16I8: *out = (uint32_t)_mm_movemask_epi8(x); return;
      case CG_SIGNS_4F32: *out = (uint32_t)_mm_movemask_ps(f); return;
      case CG_SIGNS_2F64: *out = (uint32_t)_mm_movemask_pd(d); return;
      case CG_LOWER_V256: v = x; break;
      case CG_UPPER_V256: v = _mm_loadu_si128((const __m128i*)a + 1); break;
   }
   _mm_storeu_si128((__m128i*)r, v);
}

__attribute__((target("avx2,fma")))
static void work_fma(int type, const union vec *a, const union vec *b, const union vec *c, union vec *r)
{
   if (type == CG_V256)
      _mm256_storeu_pd(r->f64, _mm256_fmadd_pd(_mm256_loadu_pd(a->f64), _mm256_loadu_pd(b->f64), _mm256_loadu_pd(c->f64)));
   else if (type == CG_V128)
      _mm_storeu_ps(r->f32, _mm_fmadd_ps(_mm_loadu_ps(a->f32), _mm_loadu_ps(b->f32), _mm_loadu_ps(c->f32)));
   else
      _mm_store_sd(r->f64, _mm_fmadd_sd(_mm_load_sd(a->f64), _mm_load_sd(b->f64), _mm_load_sd(c->f64)));
}

/* What only some have. (imm is one of those random_vx asks for) */
#define VX_TARGET __attribute__((target("avx512f,avx512cd,avx512bw,avx512dq,avx512vl,avx512vbmi,avx512vnni,gfni")))

VX_TARGET
static void work_vx(const struct cg_ins *ins, const union vec *pa, const union vec *pb, const union vec *pc, const uint32_t *table, union vec *r)
{
   const __m128i a = _mm_loadu_si128((const __m128i*)pa);
   const __m128i b = pb ? _mm_loadu_si128((const __m128i*)pb) : a;
   const __m128i c = pc ? _mm_loadu_si128((const __m128i*)pc) : a;
   __m128i v = a;
   int i;

   if (ins->ins_op == CG_VTABLE)
   {
      for (i = 0; i < 4; i++)
         r->u32[i] = table[pa->u32[i] & 31];
      return;
   }
   switch (ins->ins_aux)
   {
      case CG_VX_PERMB:
         if (ins->ins_type == CG_V256)
         {
            for (i = 0; i < 32; i++)
               r->u8[i] = pb->u8[pa->u8[i] & 31];
            return;
         }
         for (i = 0; i < 16; i++)
            r->u8[i] = pb->u8[pa->u8[i] & 15];
         return;
      case CG_VX_PERMB_LOW:
         for (i = 0; i < 16; i++)
            r->u8[i] = pb->u8[pa->u8[i] & 31];
         return;
      case CG_VX_PERMB2:
         for (i = 0; i < 16; i++)
            r->u8[i] = pa->u8[i] & 16 ? pc->u8[pa->u8[i] & 15] : pb->u8[pa->u8[i] & 15];
         return;
      case CG_VX_RANGE_4F32: v = _mm_castps_si128(_mm_range_ps(_mm_castsi128_ps(a), _mm_castsi128_ps(b), 2)); break;
      case CG_VX_FIXUP_4F32:
         v = _mm_castps_si128(ins->ins_count ? _mm_fixupimm_ps(_mm_castsi128_ps(a), _mm_castsi128_ps(b), c, 16)
               : _mm_fixupimm_ps(_mm_castsi128_ps(a), _mm_castsi128_ps(b), c, 0));
         break;
      case CG_VX_SAD_U8: v = _mm_dbsad_epu8(a, b, 0); break;
      case CG_VX_LZCNT_32: v = _mm_lzcnt_epi32(a); break;
      case CG_VX_4F32_4U32: v = _mm_cvttps_epu32(_mm_castsi128_ps(a)); break;
      case CG_VX_4U32_4F32: v = _mm_castps_si128(_mm_cvtepu32_ps(a)); break;
      case CG_VX_AFFINE: v = ins->ins_count ? _mm_gf2p8affine_epi64_epi8(a, b, 0x7F) : _mm_gf2p8affine_epi64_epi8(a, b, 0); break;
      case CG_VX_DOT_U8S8: v = _mm_dpbusd_epi32(a, b, c); break;
   }
   _mm_storeu_si128((__m128i*)r, v);
}
#else
/* By the processor itself, but for whole numbers from floats, which are as
 * another one has them */
static void work_v1(int op, const union vec *a, uint64_t number, union vec *r, uint64_t *out)
{
   const float32x4_t f = vld1q_f32(a->f32);
   const float64x2_t d = vld1q_f64(a->f64);
   int i;

   switch (op)
   {
      case CG_F32_F64:   __asm__ ("fcvt %d0, %s1" : "=w" (r->f64[0]) : "w" (a->f32[0])); return;
      case CG_F64_F32:   __asm__ ("fcvt %s0, %d1" : "=w" (r->f32[0]) : "w" (a->f64[0])); return;
      case CG_4I32_4F32: vst1q_f32(r->f32, vcvtq_f32_s32(vld1q_s32(a->s32))); return;
      case CG_4F32_4I32:
         for (i = 0; i < 4; i++)
            r->s32[i] = a->f32[i] >= -2147483648.0f && a->f32[i] < 2147483648.0f ? (int32_t)a->f32[i] : (int32_t)-2147483647 - 1;
         return;
      case CG_SQRT_F32:  __asm__ ("fsqrt %s0, %s1" : "=w" (r->f32[0]) : "w" (a->f32[0])); return;
      case CG_SQRT_F64:  __asm__ ("fsqrt %d0, %d1" : "=w" (r->f64[0]) : "w" (a->f64[0])); return;
      case CG_SQRT_4F32: vst1q_f32(r->f32, vsqrtq_f32(f)); return;
      case CG_NEAR_INV_4F32:      vst1q_f32(r->f32, vmulq_f32(vrecpeq_f32(f), vrecpsq_f32(f, vrecpeq_f32(f)))); return;
      case CG_NEAR_INV_SQRT_4F32: vst1q_f32(r->f32, vmulq_f32(vrsqrteq_f32(f), vrsqrtsq_f32(vmulq_f32(f, vrsqrteq_f32(f)), vrsqrteq_f32(f)))); return;
      case CG_NEAR_4F32:  vst1q_f32(r->f32, vrndnq_f32(f)); return;
      case CG_FLOOR_4F32: vst1q_f32(r->f32, vrndmq_f32(f)); return;
      case CG_CEIL_4F32:  vst1q_f32(r->f32, vrndpq_f32(f)); return;
      case CG_TRUNC_4F32: vst1q_f32(r->f32, vrndq_f32(f)); return;
      case CG_NEAR_F64:   vst1_f64(r->f64, vrndn_f64(vget_low_f64(d))); return;
      case CG_FLOOR_F64:  vst1_f64(r->f64, vrndm_f64(vget_low_f64(d))); return;
      case CG_CEIL_F64:   vst1_f64(r->f64, vrndp_f64(vget_low_f64(d))); return;
      case CG_TRUNC_F64:  vst1_f64(r->f64, vrnd_f64(vget_low_f64(d))); return;
      case CG_2F32_2F64: vst1q_f64(r->f64, vcvt_f64_f32(vget_low_f32(f))); return;
      case CG_2F64_2F32: vst1_f32(r->f32, vcvt_f32_f64(d)); return;
      case CG_I8_I16:  for (i = 0; i < 8; i++) r->s16[i] = a->s8[i]; return;
      case CG_I16_I32: for (i = 0; i < 4; i++) r->s32[i] = a->s16[i]; return;
      case CG_I32_I64: for (i = 0; i < 2; i++) r->s64[i] = a->s32[i]; return;
      case CG_BITS_I32_F32: r->u32[0] = (uint32_t)number; return;
      case CG_BITS_I64_F64: r->u64[0] = number; return;
      case CG_I64_F64: r->f64[0] = (double)(int64_t)number; return;
      case CG_BITS_F32_I32: *out = a->u32[0]; return;
      case CG_BITS_F64_I64: *out = a->u64[0]; return;
      case CG_F64_I32: *out = a->f64[0] > -2147483649.0 && a->f64[0] < 2147483648.0 ? (uint32_t)(int32_t)a->f64[0] : 0x80000000u; return;
      case CG_F64_I64: *out = a->f64[0] >= -9223372036854775808.0 && a->f64[0] < 9223372036854775808.0 ? (uint64_t)(int64_t)a->f64[0] : (uint64_t)1 << 63; return;
      case CG_SIGNS_16I8: for (i = 0; i < 16; i++) *out |= (uint64_t)(a->u8[i] >> 7) << i; return;
      case CG_SIGNS_4F32: for (i = 0; i < 4; i++) *out |= (uint64_t)(a->u32[i] >> 31) << i; return;
      case CG_SIGNS_2F64: for (i = 0; i < 2; i++) *out |= (a->u64[i] >> 63) << i; return;
   }
}

static void work_fma(int type, const union vec *a, const union vec *b, const union vec *c, union vec *r)
{
   if (type == CG_V128)
      vst1q_f32(r->f32, vfmaq_f32(vld1q_f32(c->f32), vld1q_f32(a->f32), vld1q_f32(b->f32)));
   else
      __asm__ ("fmadd %d0, %d1, %d2, %d3" : "=w" (r->f64[0]) : "w" (a->f64[0]), "w" (b->f64[0]), "w" (c->f64[0]));
}

static void work_vx(const struct cg_ins *ins, const union vec *pa, const union vec *pb, const union vec *pc, const uint32_t *table, union vec *r)
{
   (void)ins;
   (void)pa;
   (void)pb;
   (void)pc;
   (void)table;
   (void)r;
}
#endif

/* Of a and b, 16 bits from 32 and 8 from 16; products, and averages */
static void two_narrow(int op, const union vec *a, const union vec *b, union vec *r)
{
   union vec v;
   int i;

   memset(&v, 0, sizeof(v));
   for (i = 0; i < 16; i++)
   {
      const union vec *const from = i < 8 ? a : b;
      if (op == CG_PACKUS_S16)
         v.u8[i] = (uint8_t)within((int16_t)from->u16[i & 7], 0, 255);
      else if (op == CG_AVG_U8)
         v.u8[i] = (uint8_t)((a->u8[i] + b->u8[i] + 1) >> 1);
   }
   for (i = 0; i < 8; i++)
   {
      const int32_t from = (int32_t)(i < 4 ? a : b)->u32[i & 3];
      if (op == CG_PACKS_S32)
         v.u16[i] = (uint16_t)within(from, -32768, 32767);
      else if (op == CG_PACKUS_S32)
         v.u16[i] = (uint16_t)within(from, 0, 65535);
      else if (op == CG_AVG_U16)
         v.u16[i] = (uint16_t)((a->u16[i] + b->u16[i] + 1) >> 1);
   }
   for (i = 0; op == CG_MADD_S16 && i < 4; i++)
      v.u32[i] = (uint32_t)((int16_t)a->u16[i * 2] * (int16_t)b->u16[i * 2])
         + (uint32_t)((int16_t)a->u16[i * 2 + 1] * (int16_t)b->u16[i * 2 + 1]);
   *r = v;
}

/* One of these instructions; what is a number and not a vector to out */
static void work_vector(const struct cg_function *f, uint32_t v, uint64_t *out)
{
   const struct cg_ins *ins = &f->ins[v];
   const union vec *a = ins->ins_a < f->ins_size ? &vectors[ins->ins_a] : NULL;
   const union vec *b = ins->ins_b < f->ins_size ? &vectors[ins->ins_b] : NULL;
   union vec r;
   int i;

   memset(&r, 0, sizeof(r));
   switch (ins->ins_op)
   {
      case CG_V1: work_v1(ins->ins_aux, a, values[ins->ins_a], &r, out); break;
      case CG_V2:
         if (ins->ins_aux == CG_JOIN_V256)
         {
            memcpy(&r, a, 16);
            memcpy(&r.u8[16], b, 16);
         }
         else if (ins->ins_aux == CG_PACKS_S16)
            for (i = 0; i < 16; i++)
               r.s8[i] = (int8_t)within(i < 8 ? a->s16[i] : b->s16[i - 8], -128, 127);
         else if (ins->ins_aux > CG_PACKS_S16 && ins->ins_aux <= CG_AVG_U16)
            two_narrow(ins->ins_aux, a, b, &r);
         else if (ins->ins_type == CG_V256 && ins->ins_aux <= CG_MAX_U32)
         {
            union vec half[3];
            memset(half, 0, sizeof(half));
            work_v2(ins->ins_aux, a, b, &r);
            memcpy(&half[0], &a->u8[16], 16);
            memcpy(&half[1], &b->u8[16], 16);
            work_v2(ins->ins_aux, &half[0], &half[1], &half[2]);
            memcpy(&r.u8[16], &half[2], 16);
         }
         else
            work_v2(ins->ins_aux, a, b, &r);
         break;
      case CG_VINSERT:
         memcpy(&r, a, 16);
         memcpy(&r.u8[(ins->ins_aux & 15) << (ins->ins_aux >> 4)], &values[ins->ins_b], (size_t)1 << (ins->ins_aux >> 4));
         break;
      case CG_VPART:
         *out = 0;
         memcpy(out, &a->u8[(ins->ins_aux & 15) << (ins->ins_aux >> 4)], (size_t)1 << (ins->ins_aux >> 4));
         break;
      case CG_VSHIFT:
         for (i = 0; i < 8; i++)
            switch (ins->ins_aux)
            {
               case CG_LSHR_16_ALL: r.u16[i] = (uint16_t)(a->u16[i] >> ins->ins_b); break;
               case CG_ASHR_16_ALL: r.s16[i] = (int16_t)(a->s16[i] >> ins->ins_b); break;
               case CG_SHL_16_ALL:  r.u16[i] = (uint16_t)(a->u16[i] << ins->ins_b); break;
               case CG_LSHR_32_ALL: r.u32[i & 3] = a->u32[i & 3] >> ins->ins_b; break;
               case CG_ASHR_32_ALL: r.s32[i & 3] = a->s32[i & 3] >> ins->ins_b; break;
               case CG_SHL_32_ALL:  r.u32[i & 3] = a->u32[i & 3] << ins->ins_b; break;
               case CG_LSHR_64_ALL: r.u64[i & 1] = a->u64[i & 1] >> ins->ins_b; break;
               case CG_SHL_64_ALL:  r.u64[i & 1] = a->u64[i & 1] << ins->ins_b; break;
               case CG_LSHR_BYTES:
               case CG_SHL_BYTES:
                  if (!i && ins->ins_aux == CG_LSHR_BYTES)
                     memcpy(&r.u8[0], &a->u8[ins->ins_b], 16 - ins->ins_b);
                  else if (!i)
                     memcpy(&r.u8[ins->ins_b], &a->u8[0], 16 - ins->ins_b);
                  break;
            }
         break;
      case CG_VX: case CG_VTABLE:
         work_vx(ins, a, ins->ins_op == CG_VX ? b : NULL, ins->ins_op == CG_VX && ins->ins_c != CG_NO ? &vectors[ins->ins_c] : NULL, f->lists + ins->ins_c, &r);
         break;
      case CG_FMA: work_fma(ins->ins_type, a, b, &vectors[ins->ins_c], &r); break;
      case CG_VBLEND:
         for (i = 0; i < bytes_of(ins->ins_type); i++)
            r.u8[i] = a->u8[i] & 0x80 ? b->u8[i] : vectors[ins->ins_c].u8[i];
         break;
      case CG_VSHUF:
         for (i = 0; i < 16; i++)
         {
            const uint8_t from = (uint8_t)(f->lists[ins->ins_c + (uint32_t)i / 4] >> (i % 4 * 8));
            r.u8[i] = from < 16 ? a->u8[from] : from < 32 ? b->u8[from - 16] : 0;
         }
         break;
      case CG_VTEST:
         if (f->ins[ins->ins_a].ins_type == CG_V256)
            *out = ins->ins_aux ? (a->u64[0] & a->u64[1] & a->u64[2] & a->u64[3]) == ~(uint64_t)0
               : !(a->u64[0] | a->u64[1] | a->u64[2] | a->u64[3]);
         else
            *out = ins->ins_aux ? (a->u64[0] & a->u64[1]) == ~(uint64_t)0 : !(a->u64[0] | a->u64[1]);
         break;
      case CG_FCMP:
         *out = f->ins[ins->ins_a].ins_type == CG_F64 ? (uint64_t)fholds(ins->ins_aux, a->f64[0], b->f64[0])
            : (uint64_t)fholds(ins->ins_aux, (double)a->f32[0], (double)b->f32[0]);
         break;
      case CG_LOAD: memcpy(&r, (const void*)(size_t)values[ins->ins_a], (size_t)bytes_of(ins->ins_type)); break;
      case CG_SELECT: r = values[ins->ins_a] ? *b : vectors[ins->ins_c]; break;
   }
   if (ins->ins_type >= CG_F32)
      vectors[v] = r;
}

static uint64_t work_out(const struct cg_function *f, const uint64_t *args)
{
   uint32_t b = 0, from = 0, v = 0, i;
   uint64_t phi[16];
   union vec vphi[16];

   /* (a number is there before it is come to) */
   for (i = 0; i < f->ins_size; i++)
      if (f->ins[i].ins_op == CG_VCONST)
      {
         memset(&vectors[i], 0, sizeof(vectors[i]));
         memcpy(&vectors[i], f->lists + f->ins[i].ins_c, 32);
      }
      else if (f->ins[i].ins_op == CG_CONST)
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
         phi[i]  = values[f->lists[f->ins[v].ins_c + k * 2 + 1]];
         vphi[i] = vectors[f->lists[f->ins[v].ins_c + k * 2 + 1]];
      }
      for (v = f->blocks[b].block_first, i = 0; f->ins[v].ins_op == CG_PHI; v++, i++)
      {
         values[v]  = phi[i];
         vectors[v] = vphi[i];
      }

      for (;; v++)
      {
         ins = &f->ins[v];
         t   = ins->ins_type;
         if (ins->ins_op == CG_VCONST)
            continue;
         if (ins->ins_op == CG_STORE && t >= CG_F32)
         {
            memcpy((void*)(size_t)values[ins->ins_a], &vectors[ins->ins_b], (size_t)bytes_of(t));
            continue;
         }
         if (ins->ins_op == CG_CALL && t == CG_F64)
         {
            const uint32_t *list = f->lists + ins->ins_c;
            memset(&vectors[v], 0, sizeof(vectors[v]));
            vectors[v].f64[0] = callee3(vectors[list[0]].f64[0], vectors[list[1]].f64[0], vectors[list[2]].f64[0]);
            continue;
         }
         if (t >= CG_F32 || (ins->ins_op >= CG_VCONST && ins->ins_op != CG_DATA) || ins->ins_op == CG_FCMP)
         {
            uint64_t out = 0;
            work_vector(f, v, &out);
            if (t < CG_F32)
               values[v] = cut(out, t);
            continue;
         }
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
            case CG_DATA:  r = (uint64_t)(size_t)(f->lists + ins->ins_c); break;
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
            case CG_ROTL:  r = a << (c & (uint64_t)(bits_of(t) - 1)) | a >> ((0 - c) & (uint64_t)(bits_of(t) - 1)); break;
            case CG_UDIV:  r = a / c; break;
            case CG_SDIV:  r = (uint64_t)(sign(a, t) / sign(c, t)); break;
            case CG_UMULH: r = (uint64_t)(((unsigned __int128)a * c) >> 64); break;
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
               if (ins->ins_aux == CG_CALL_KEEPS)
               {
                  callee(values[f->lists[ins->ins_c]], 77, values[f->lists[ins->ins_c]]);
                  continue;
               }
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
      if (t != type && t < CG_F32)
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

static uint32_t xpick(struct cg_function *f, int type)
{
   uint32_t words[8], i;
   for (i = 0; i < 24 && pool_size; i++)
   {
      const uint32_t v = pool[pool_size - 1 - rnd(pool_size < 40 ? pool_size : 40)];
      if (f->ins[v].ins_type == type)
         return v;
   }
   for (i = 0; i < 8; i++)
      words[i] = (uint32_t)rnd64();
   if (rnd(4) == 0)
      memset(words, 0, sizeof(words));
   else if (rnd(8) == 0)
      memset(words, 0xFF, sizeof(words));
   if (type == CG_F64 && rnd(2))
      return cg_add_aux(f, CG_V1, CG_I64_F64, CG_F64, pick(f, CG_I64), 0, 0);
   if (type == CG_V256 && rnd(4))
      return cg_add_aux(f, CG_V1, CG_4F32_4F64, CG_V256, xpick(f, CG_V128), 0, 0);
   return cg_vconst(f, type, words);
}

static int with_fma, with_256, with_avx, with_vx;

static uint32_t some_vx(struct cg_function *f)
{
   const int op = (int)rnd(CG_VX_COUNT + 1);
   const int type = op == CG_VX_PERMB && rnd(2) ? CG_V256 : CG_V128;
   uint32_t a = xpick(f, type), b, c, words[32], i;

   if (op == CG_VX_COUNT)
   {
      for (i = 0; i < 32; i++)
         words[i] = (uint32_t)rnd64();
      return cg_vtable(f, a, words);
   }
   if (op == CG_VX_LZCNT_32 || op == CG_VX_4F32_4U32 || op == CG_VX_4U32_4F32)
      return cg_vx(f, op, CG_V128, a, CG_NO, CG_NO, 0);
   b = xpick(f, op == CG_VX_PERMB_LOW ? CG_V256 : type);
   c = op == CG_VX_PERMB2 || op == CG_VX_FIXUP_4F32 || op == CG_VX_DOT_U8S8 ? xpick(f, CG_V128) : CG_NO;
   return cg_vx(f, op, type, a, b, c, op == CG_VX_RANGE_4F32 ? 2 : op == CG_VX_FIXUP_4F32 ? rnd(2) * 16 : op == CG_VX_AFFINE ? rnd(2) * 0x7F : 0);
}

/* Something with vectors or floating point. CG_NO: a store */
static uint32_t some_vector(struct cg_function *f, uint32_t base)
{
   static const unsigned char wide[] = { 16, 16, 16, 32, 32, 32, 64, 64 };
   uint32_t a, b, c;
   int op;

   if (with_vx && rnd(4) == 0)
      return some_vx(f);
   switch (rnd(15))
   {
      case 0: case 1: case 2: case 3:
         do
            op = (int)rnd(CG_V2_COUNT);
         while ((!with_256 && ((op >= CG_FADD_4F64 && op <= CG_FDIV_4F64) || (op >= CG_SHL_32 && op <= CG_ASHR_32) || op == CG_GT_S64 || op == CG_JOIN_V256))
               || (!with_avx && op == CG_WORDS));
         {
            const int type = (op >= CG_FADD_4F64 && op <= CG_FDIV_4F64) || (with_256 && op <= CG_MAX_U32 && rnd(3) == 0) ? CG_V256
               : op >= CG_FADD_F32 && op <= CG_FDIV_F32 ? CG_F32 : op >= CG_FADD_F64 && op <= CG_FDIV_F64 ? CG_F64 : CG_V128;
            a = xpick(f, type);
            b = xpick(f, type);
            if (op >= CG_SHL_32 && op <= CG_ASHR_32 && rnd(3))
               b = cg_add_aux(f, CG_VSHIFT, CG_LSHR_32_ALL, CG_V128, b, 26, 0);
            return cg_add_aux(f, CG_V2, op, op == CG_JOIN_V256 ? CG_V256 : type, a, b, 0);
         }
      case 4: case 5: case 6:
      {
         int from = CG_V128, type = CG_V128;
         do
            op = (int)rnd(CG_V1_COUNT);
         while (!with_256 && (op == CG_4F32_4F64 || op == CG_4F64_4F32 || op == CG_NEG_4F64 || op == CG_LOWER_V256 || op == CG_UPPER_V256));
         switch (op)
         {
            case CG_F32_F64: from = CG_F32; type = CG_F64; break;
            case CG_F64_F32: from = CG_F64; type = CG_F32; break;
            case CG_4F32_4F64: type = CG_V256; break;
            case CG_4F64_4F32: from = CG_V256; break;
            case CG_NEG_4F64: from = type = CG_V256; break;
            case CG_SQRT_F32: from = type = CG_F32; break;
            case CG_SQRT_F64: case CG_NEAR_F64: case CG_FLOOR_F64: case CG_CEIL_F64: case CG_TRUNC_F64: from = type = CG_F64; break;
            case CG_BITS_I32_F32: from = CG_I32; type = CG_F32; break;
            case CG_BITS_I64_F64: case CG_I64_F64: from = CG_I64; type = CG_F64; break;
            case CG_BITS_F32_I32: from = CG_F32; type = CG_I32; break;
            case CG_BITS_F64_I64: case CG_F64_I64: from = CG_F64; type = CG_I64; break;
            case CG_F64_I32: from = CG_F64; type = CG_I32; break;
            case CG_LOWER_V256: case CG_UPPER_V256: from = CG_V256; break;
            case CG_SIGNS_16I8: case CG_SIGNS_4F32: case CG_SIGNS_2F64: type = CG_I32; break;
         }
         a = from >= CG_F32 ? xpick(f, from) : pick(f, from);
         return cg_add_aux(f, CG_V1, op, type, a, 0, 0);
      }
      case 7:
         op = (int)rnd(10);
         if (rnd(3) == 0)
         {
            /* One of its parts, or another in its place */
            const uint32_t each = rnd(4), at = rnd(16u >> each);
            a = xpick(f, CG_V128);
            if (rnd(2))
               return cg_add_aux(f, CG_VPART, (int)(each * 16 + at), CG_I8 + (int)each, a, 0, 0);
            return cg_add_aux(f, CG_VINSERT, (int)(each * 16 + at), CG_V128, a, pick(f, CG_I8 + (int)each), 0);
         }
         return cg_add_aux(f, CG_VSHIFT, op, CG_V128, xpick(f, CG_V128), op >= CG_LSHR_BYTES ? 1 + rnd(15) : rnd(wide[op]), 0);
      case 8:
         if (!with_fma)
         {
            uint32_t m[3], i;
            if (rnd(2))
               return cg_add(f, CG_UMULH, CG_I64, pick(f, CG_I64), pick(f, CG_I64), 0);
            /* What it takes instead: a function */
            for (i = 0; i < 3; i++)
               m[i] = xpick(f, CG_F64);
            return cg_call(f, CG_F64, CG_CALL_C, 0, 1, 0, m, 3);
         }
         {
            /* (of what are numbers: which of three that are not stays is
             * for the generator to say) */
            uint32_t m[3];
            int i;
            const int type = CG_F64 + (int)rnd(with_256 ? 3 : 2);
            for (i = 0; i < 3; i++)
            {
               if (type == CG_F64)
                  m[i] = cg_add_aux(f, CG_V1, CG_I64_F64, CG_F64, pick(f, CG_I64), 0, 0);
               else
                  m[i] = cg_add_aux(f, CG_V1, CG_4I32_4F32, CG_V128, xpick(f, CG_V128), 0, 0);
               if (type == CG_V256)
                  m[i] = cg_add_aux(f, CG_V1, CG_4F32_4F64, CG_V256, m[i], 0, 0);
               if (rnd(2))
                  pool[pool_size++] = m[i];
            }
            return cg_add_aux(f, CG_FMA, type == CG_V128, type, m[rnd(3)], m[rnd(3)], m[rnd(3)]);
         }
      case 9:
         a = cg_add_aux(f, CG_V2, rnd(2) ? CG_GT_S8 : CG_EQ_32, CG_V128, xpick(f, CG_V128), xpick(f, CG_V128), 0);
         b = xpick(f, CG_V128);
         c = xpick(f, CG_V128);
         if (with_256 && rnd(3) == 0)
            return cg_add(f, CG_VBLEND, CG_V256, cg_add_aux(f, CG_V2, CG_EQ_32, CG_V256, xpick(f, CG_V256), xpick(f, CG_V256), 0), xpick(f, CG_V256), xpick(f, CG_V256));
         if (with_avx && rnd(3) == 0)
            /* (by what is only looked at for its sign) */
            return cg_add_aux(f, CG_VBLEND, 1, CG_V128, xpick(f, CG_V128), b, c);
         return cg_add(f, CG_VBLEND, CG_V128, a, b, c);
      case 10: case 11:
      {
         uint8_t bytes[16];
         uint32_t i, k = 1 + rnd(15);
         const uint32_t kind = rnd(8), each = 1u << rnd(4), half = rnd(2) * 8, turn = rnd(2) * 16;
         for (i = 0; i < 16; i++)
            switch (kind)
            {
               case 0: bytes[i] = (uint8_t)(k + i); break;
               case 1: bytes[i] = (uint8_t)((k + i) ^ 16); break;
               case 2: case 3: bytes[i] = (uint8_t)((half + i / each / 2 * each + i % each + (i / each & 1) * 16) ^ turn); break;
               case 4: bytes[i] = (uint8_t)(i % 4 + (i % 4 ? bytes[i - 1] & 28 : (rnd(4) * 4 + (i >= 8 ? 16 : 0)) ^ turn)); break;
               case 5: bytes[i] = (uint8_t)(i % 4 ? bytes[i - 1] + 1u : rnd(4) * 4); break;
               case 6: bytes[i] = (uint8_t)(rnd(4) ? rnd(32) : CG_ZERO); break;
               default: bytes[i] = (uint8_t)(rnd(4) ? rnd(16) : CG_ZERO); break;
            }
         a = xpick(f, CG_V128);
         return cg_vshuf(f, a, kind == 5 || kind == 7 ? CG_NO : xpick(f, CG_V128), bytes);
      }
      case 12:
      {
         static const unsigned char types[] = { CG_F32, CG_F64, CG_V128, CG_V128, CG_V256 };
         const int type = types[rnd(with_256 ? 5 : 4)];
         a = rnd(2) ? cg_add_aux(f, CG_VTEST, (int)rnd(2), CG_I1, xpick(f, with_256 && rnd(3) == 0 ? CG_V256 : CG_V128), 0, 0)
            : cg_add_aux(f, CG_FCMP, (int)rnd(10), CG_I1, xpick(f, CG_F64), xpick(f, CG_F64), 0);
         if (rnd(3) == 0)
            a = cg_add_aux(f, CG_FCMP, (int)rnd(10), CG_I1, xpick(f, CG_F32), xpick(f, CG_F32), 0);
         if (rnd(3) == 0)
            return a;
         if (rnd(3) == 0)
            return cg_add(f, CG_SELECT, CG_I64, a, pick(f, CG_I64), pick(f, CG_I64));
         b = xpick(f, type);
         c = xpick(f, type);
         return cg_add(f, CG_SELECT, type, a, b, c);
      }
      case 13:
         if (rnd(3) == 0)
         {
            /* From what does not change: its address itself is not the
             * same here and there, and is not looked at */
            uint8_t bytes[96];
            uint32_t i;
            for (i = 0; i < sizeof(bytes); i++)
               bytes[i] = (uint8_t)rnd(256);
            a = cg_add(f, CG_AND, CG_I64, pick(f, CG_I64), cg_const(f, CG_I64, 63), 0);
            a = cg_add(f, CG_ADD, CG_I64, cg_data(f, bytes, sizeof(bytes) - rnd(2) * 5), a, 0);
            return cg_add(f, CG_LOAD, CG_F32 + (int)rnd(3), a, 0, 0);
         }
         a = address(f, base, 32);
         return cg_add(f, CG_LOAD, CG_F32 + (int)rnd(with_256 ? 4 : 3), a, 0, 0);
      default:
         op = CG_F32 + (int)rnd(with_256 ? 4 : 3);
         b  = xpick(f, op);
         a  = address(f, base, 32);
         cg_add(f, CG_STORE, op, a, b, 0);
         return CG_NO;
   }
}

static int with_vectors;

static void some(struct cg_function *f, uint32_t base, int count)
{
   static const unsigned char conds[] = { CG_ULT, CG_UGE, CG_EQ, CG_NE, CG_ULE, CG_UGT, CG_SLT, CG_SGE, CG_SLE, CG_SGT };
   while (count--)
   {
      const int type = CG_I8 + (int)rnd(8) % 4;
      const int wide = rnd(2) ? CG_I64 : CG_I32;
      uint32_t v, a, b, c;

      if (with_vectors && rnd(with_vectors) == 0)
      {
         v = some_vector(f, base);
         if (v != CG_NO)
            pool[pool_size++] = v;
         continue;
      }

      switch (rnd(19))
      {
         case 17:
            v = cg_add(f, CG_ROTL, wide, pick(f, wide), rnd(3) ? cg_const(f, wide, rnd((uint32_t)bits_of(wide))) : pick(f, wide), 0);
            break;
         case 18:
            /* What one instruction of ARM64 does */
            a = pick(f, wide);
            c = cg_const(f, wide, rnd((uint32_t)bits_of(wide)));
            switch (rnd(5))
            {
               case 0: b = cg_add(f, CG_SHL + (int)rnd(4), wide, pick(f, wide), c, 0); break;
               case 1: b = cg_add(f, CG_XOR, wide, pick(f, wide), cg_const(f, wide, wide == CG_I64 ? ~(uint64_t)0 : 0xFFFFFFFFu), 0); break;
               case 2: b = cg_add(f, CG_MUL, wide, pick(f, wide), pick(f, wide), 0); break;
               case 3: b = cg_add(f, CG_ZEXT + (int)rnd(2), wide, pick(f, CG_I8 + (int)rnd(wide == CG_I64 ? 3 : 2)), 0, 0); break;
               default:
                  /* some of its bits, from somewhere */
                  b = cg_add(f, CG_SHL + (int)rnd(2), wide, a, c, 0);
                  a = cg_const(f, wide, ((((uint64_t)1 << rnd(32)) - 1) << rnd(32)) & (wide == CG_I64 ? ~(uint64_t)0 : 0xFFFFFFFFu));
                  break;
            }
            if (f->ins[a].ins_op != CG_CONST)
               v = rnd(2) ? cg_add(f, CG_ADD + (int)rnd(6), wide, a, b, 0) : cg_add(f, CG_ADD + (int)rnd(6), wide, b, a, 0);
            else
               v = cg_add(f, CG_AND, wide, b, a, 0);
            break;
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
            if (rnd(3) == 0)
            {
               /* Whether some of its bits are */
               b = cg_add(f, CG_AND, type, pick(f, type), cg_const(f, type, rnd64()), 0);
               v = cg_add(f, CG_ICMP, CG_I1, b, cg_const(f, type, 0), 0);
               f->ins[v].ins_aux = (uint8_t)(rnd(2) ? CG_EQ : CG_NE);
            }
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
#ifdef __aarch64__
               /* (which has to be where that many bytes begin) */
               a = cg_add(f, CG_AND, CG_I64, a, cg_const(f, CG_I64, ~(uint64_t)7), 0);
#endif
               cg_add(f, CG_ATOMIC_OR, wide, a, b, 0);
               continue;
            }
            {
               uint32_t args[3];
               args[0] = pick(f, CG_I64);
               if (rnd(3) == 0)
               {
                  /* Which leaves everything as it is */
                  cg_call(f, CG_VOID, CG_CALL_KEEPS, 0, 2, 0, args, 1);
                  continue;
               }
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
   uint32_t zero;
   uint32_t base, i, exits, entry_size, cond, l[8], r[8], phi[8], loop[8], next[8], times, count, args[3];
   uint32_t e, left, right, join, end, rare = 0, again = 0, back = 0;
   /* What goes around, and with vectors four of those more */
   const uint32_t around = with_vectors ? 8 : 4;
   static const unsigned char kinds[] = { CG_I32, CG_I64, CG_I32, CG_I64, CG_V128, CG_F64, CG_V128, CG_F64 };

   cg_reset(f, convention);
   pool_size = 0;
   e     = cg_block_new(f);
   left  = cg_block_new(f);
   right = cg_block_new(f);
   join  = cg_block_new(f);
   if (rnd(2))
   {
      /* Out of the middle of the loop, seldom, and back */
      rare  = cg_block_new(f);
      again = cg_block_new(f);
   }
   if (rnd(2))
      /* (what is done only when it goes around once more) */
      back = cg_block_new(f);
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
   zero = cg_const(f, CG_I32, rnd(5));
   cg_add(f, CG_CONDBR, CG_VOID, cond, left, right);
   cg_block_finish(f, e);
   entry_size = pool_size;

   cg_block_begin(f, left);
   some(f, base, size / 3);
   for (i = 0; i < around; i++)
      l[i] = i < 4 ? pick(f, kinds[i]) : xpick(f, kinds[i]);
   if (rnd(2))
      /* (a way that is not always taken, with something to move on it) */
      cg_add(f, CG_CONDBR, CG_VOID, pick(f, CG_I1), join, right);
   else
      cg_add(f, CG_BR, CG_VOID, join, 0, 0);
   cg_block_finish(f, left);
   pool_size = entry_size;

   cg_block_begin(f, right);
   some(f, base, size / 3);
   for (i = 0; i < around; i++)
      r[i] = i < 4 ? pick(f, kinds[i]) : xpick(f, kinds[i]);
   cg_add(f, CG_BR, CG_VOID, join, 0, 0);
   cg_block_finish(f, right);
   pool_size = entry_size;

   cg_block_begin(f, join);
   for (i = 0; i < around; i++)
      pool[pool_size++] = phi[i] = cg_phi(f, kinds[i], 3);
   times = cg_phi(f, CG_I32, 3);
   if (rare)
      some(f, base, (int)rnd(8));
   if (rare)
   {
      const uint32_t before = pool_size, way = cg_add(f, CG_CONDBR, CG_VOID, pick(f, CG_I1), rare, again);
      f->ins[way].ins_flags = CG_RARE_B;
      cg_block_finish(f, join);
      cg_block_begin(f, rare);
      args[0] = pick(f, CG_I64);
      cg_add(f, CG_STORE, CG_I64, address(f, base, 8), args[0], 0);
      if (with_vectors && rnd(2))
      {
         /* (one that is there twice, and none is made) */
         const uint32_t twice = phi[4 + rnd(4)];
         cg_add(f, CG_STORE, f->ins[twice].ins_type, address(f, base, 32), twice, 0);
         cg_add(f, CG_STORE, f->ins[twice].ins_type, address(f, base, 32), twice, 0);
      }
      if (rnd(3))
         cg_call(f, CG_VOID, CG_CALL_KEEPS, 0, 2, 0, args, 1);
      else
         some(f, base, 3);
      cg_add(f, CG_BR, CG_VOID, again, 0, 0);
      cg_block_finish(f, rare);
      pool_size = before;
      cg_block_begin(f, again);
   }
   some(f, base, size / 2);
   count = cg_add(f, CG_ADD, CG_I32, times, cg_const(f, CG_I32, 1), 0);
   cond  = cg_add(f, CG_ICMP, CG_I1, count, cg_const(f, CG_I32, 5), 0);
   f->ins[cond].ins_aux = CG_ULT;
   i = pool_size;
   if (back)
   {
      cg_add(f, CG_CONDBR, CG_VOID, cond, back, end);
      cg_block_finish(f, rare ? again : join);
      cg_block_begin(f, back);
      some(f, base, size / 4);
   }
   exits = i;
   for (i = 0; i < around; i++)
      /* (around, some of them only change places) */
      next[i] = rnd(2) ? phi[i ^ 2] : i < 4 ? pick(f, kinds[i]) : xpick(f, kinds[i]);
   for (i = 0; i < around; i++)
      loop[i] = next[i];
   if (back)
      cg_add(f, CG_BR, CG_VOID, join, 0, 0);
   else
      cg_add(f, CG_CONDBR, CG_VOID, cond, join, end);
   cg_block_finish(f, back ? back : rare ? again : join);
   pool_size = exits;

   cg_block_begin(f, end);
   args[0] = cg_add(f, CG_ZEXT, CG_I64, pick(f, CG_I32), 0, 0);
   args[1] = phi[1];
   args[2] = pick(f, CG_I64);
   for (i = 4; i < around; i++)
      cg_add(f, CG_STORE, kinds[i], address(f, base, 32), phi[i], 0);
   if (rnd(2))
      cg_call(f, CG_I64, CG_CALL_C, CG_TAIL, 0, 0, args, 3);
   else
      cg_add(f, CG_RET, CG_VOID, args[2], 0, 0);
   cg_block_finish(f, end);

   for (i = 0; i <= around; i++)
   {
      const uint32_t v = i < around ? phi[i] : times;
      cg_phi_set(f, v, 0, left, i < around ? l[i] : cg_const(f, CG_I32, 0));
      cg_phi_set(f, v, 1, right, i < around ? r[i] : 0);
      cg_phi_set(f, v, 2, back ? back : rare ? again : join, i < around ? loop[i] : count);
   }
   /* (numbers made after the end have no place) */
   f->ins_size = f->blocks[end].block_end;
   cg_phi_set(f, times, 0, left, zero);
   cg_phi_set(f, times, 1, right, zero);
}

#ifdef __x86_64__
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

/* A function for Windows, where XMM6 to XMM15 are the caller's: it has more
 * vectors at a time than there are others, and what takes a spare one */
static void windows_keeps(struct cg_function *f, uint8_t *code, size_t room, unsigned int has)
{
   static float    in[12][4], out[4], want[4];
   static uint64_t before[20], after[20];
   uint32_t v[12], sum, at, to, i;
   size_t size;
   uint64_t a = (uint64_t)(size_t)in, b = (uint64_t)(size_t)out, fn = (uint64_t)(size_t)code;

   for (i = 0; i < 48; i++)
      in[i / 4][i % 4] = (float)(int)(rnd(9) - 4);
   for (i = 0; i < 20; i++)
      before[i] = rnd64();

   cg_reset(f, CG_CALL_C);
   cg_block_new(f);
   cg_block_begin(f, 0);
   at = cg_add(f, CG_ARG, CG_I64, 0, 0, 0);
   to = cg_add(f, CG_ARG, CG_I64, 1, 0, 0);
   for (i = 0; i < 12; i++)
      v[i] = cg_add(f, CG_LOAD, CG_V128, cg_add(f, CG_ADD, CG_I64, at, cg_const(f, CG_I64, i * 16), 0), 0, 0);
   sum = v[0];
   for (i = 1; i < 12; i++)
      sum = cg_add(f, CG_VBLEND, CG_V128, cg_add_aux(f, CG_V2, CG_ONE_4F32, CG_V128, sum, v[i], 0),
            cg_add_aux(f, CG_V2, CG_FADD_4F32, CG_V128, v[11 - i], sum, 0), v[(i * 5) % 12]);
   cg_add(f, CG_STORE, CG_V128, to, sum, 0);
   cg_add(f, CG_RET, CG_VOID, CG_NO, 0, 0);
   cg_block_finish(f, 0);
   size = compile(f, has | CG_WINDOWS, code, room);
   TEST_CHECK(size != 0);
   if (!size)
      return;

   memcpy(want, in[0], sizeof(want));
   for (i = 1; i < 12; i++)
   {
      uint32_t k;
      for (k = 0; k < 4; k++)
         want[k] = want[k] != in[i][k] ? in[11 - i][k] + want[k] : in[(i * 5) % 12][k];
   }

   __asm__ volatile (
      "movups 0(%[before]), %%xmm6\n movups 16(%[before]), %%xmm7\n movups 32(%[before]), %%xmm8\n"
      "movups 48(%[before]), %%xmm9\n movups 64(%[before]), %%xmm10\n movups 80(%[before]), %%xmm11\n"
      "movups 96(%[before]), %%xmm12\n movups 112(%[before]), %%xmm13\n movups 128(%[before]), %%xmm14\n"
      "movups 144(%[before]), %%xmm15\n"
      "movq %%rsp, %%r12\n subq $256, %%rsp\n andq $-16, %%rsp\n subq $32, %%rsp\n"
      "call *%[fn]\n movq %%r12, %%rsp\n"
      "movups %%xmm6, 0(%[after])\n movups %%xmm7, 16(%[after])\n movups %%xmm8, 32(%[after])\n"
      "movups %%xmm9, 48(%[after])\n movups %%xmm10, 64(%[after])\n movups %%xmm11, 80(%[after])\n"
      "movups %%xmm12, 96(%[after])\n movups %%xmm13, 112(%[after])\n movups %%xmm14, 128(%[after])\n"
      "movups %%xmm15, 144(%[after])\n"
      : "+c" (a), "+d" (b), [fn] "+a" (fn)
      : [before] "S" (before), [after] "D" (after)
      : "r8", "r9", "r10", "r11", "r12", "cc", "memory", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5",
        "xmm6", "xmm7", "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15");
   TEST_CHECK(!memcmp(before, after, sizeof(before)));
   TEST_CHECK(!memcmp(want, out, sizeof(out)));
}
#else
#include "a64_call.h"
#endif

/* The function that keeps everything: callee(a, 77, a). Where it calls that
 * goes in at the end */
static size_t keeps(struct cg_function *f, uint8_t *code, size_t room, unsigned int has)
{
   uint32_t args[3];
   size_t size;
#ifdef __x86_64__
   struct x64_buf buf;
#endif

   cg_reset(f, CG_CALL_KEEPS);
   cg_block_new(f);
   cg_block_begin(f, 0);
   args[0] = args[2] = cg_add(f, CG_ARG, CG_I64, 0, 0, 0);
   args[1] = cg_const(f, CG_I64, 77);
   cg_call(f, CG_I64, CG_CALL_C, 0, 3, 0, args, 3);
   cg_add(f, CG_RET, CG_VOID, CG_NO, 0, 0);
   cg_block_finish(f, 0);
   size = compile(f, has, code, room);
   TEST_CHECK(size && f->relocs_size == 1);
   if (!size)
      return 0;
#ifdef __x86_64__
   buf.x64_code = code;
   buf.x64_size = size;
   buf.x64_room = room;
   x64_put_u32(&buf, f->relocs[0].reloc_at, (uint32_t)size - (f->relocs[0].reloc_at + 4));
   /* (and leaves nothing in what a function need not keep) */
   x64_mov_imm(&buf, X64_RAX, (uint64_t)(size_t)callee_mess);
   x64_rr(&buf, 0xFF, 0, 4, X64_RAX);
   return (buf.x64_size + 63) & ~(size_t)63;
#else
   branch_to(code + f->relocs[0].reloc_at, code + size);
   return (size + onward(code + size, (uint64_t)(size_t)callee_mess) + 63) & ~(size_t)63;
#endif
}

typedef uint64_t (*run_c)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
typedef uint64_t (*run_gate)(const void *function, const uint64_t *args);

/* Whether some float is made longer and short again, which one that is no
 * number is not the same after */
static int longer_and_short(const struct cg_function *f)
{
   uint32_t v;
   for (v = 0; v < f->ins_size; v++)
   {
      const struct cg_ins *ins = &f->ins[v];
      if (ins->ins_op == CG_V1 && (ins->ins_aux == CG_F64_F32 || ins->ins_aux == CG_4F64_4F32) && f->ins[ins->ins_a].ins_op == CG_V1
            && f->ins[ins->ins_a].ins_aux == (ins->ins_aux == CG_F64_F32 ? CG_F32_F64 : CG_4F32_4F64))
         return 1;
   }
   return 0;
}

static uint32_t left_of(const struct cg_function *f, int op)
{
   uint32_t v, n = 0;
   for (v = 0; v < f->ins_size; v++)
      n += f->ins[v].ins_op == op;
   return n;
}

/* What it has to find, and what it has to leave */
static void finds(struct cg_function *f)
{
   uint32_t at, other, block, far_block, v, w, i, loads, stores;

   for (i = 0; i < 7; i++)
   {
      cg_reset(f, CG_CALL_C);
      block = cg_block_new(f);
      cg_block_begin(f, block);
      at    = cg_add(f, CG_ARG, CG_I64, 0, 0, 0);
      other = cg_add(f, CG_ARG, CG_I64, 1, 0, 0);
      v     = cg_add(f, CG_LOAD, CG_I64, cg_add(f, CG_ADD, CG_I64, at, cg_const(f, CG_I64, 8), 0), 0, 0);
      switch (i)
      {
         case 0: /* nothing in between */
            loads  = 1;
            stores = 1;
            break;
         case 1: /* written beside it */
            cg_add(f, CG_STORE, CG_I64, at, v, 0);
            loads  = 1;
            stores = 2;
            break;
         case 2: /* over a part of it */
            cg_add(f, CG_STORE, CG_I32, cg_add(f, CG_ADD, CG_I64, at, cg_const(f, CG_I64, 12), 0), cg_const(f, CG_I32, 1), 0);
            loads  = 2;
            stores = 2;
            break;
         case 3: /* somewhere */
            cg_add(f, CG_STORE, CG_I64, other, v, 0);
            loads  = 2;
            stores = 2;
            break;
         case 4: /* somewhere else, for sure */
            f->ins[v].ins_flags = CG_MEM_KIND_IS(1);
            w = cg_add(f, CG_STORE, CG_I64, other, v, 0);
            f->ins[w].ins_flags = CG_MEM_KIND_IS(2);
            loads  = 1;
            stores = 2;
            break;
         case 5: /* to be read as often as it says */
            f->ins[v].ins_flags = CG_MEM_VOLATILE;
            loads  = 2;
            stores = 1;
            break;
         default: /* something is called */
            cg_call(f, CG_VOID, CG_CALL_C, 0, 0, 0, &other, 1);
            loads  = 2;
            stores = 1;
            break;
      }
      w = cg_add(f, CG_LOAD, CG_I64, cg_add(f, CG_ADD, CG_I64, cg_const(f, CG_I64, 8), at, 0), 0, 0);
      if (i == 4)
         f->ins[w].ins_flags = CG_MEM_KIND_IS(1);
      cg_add(f, CG_STORE, CG_I64, cg_add(f, CG_ADD, CG_I64, at, cg_const(f, CG_I64, 64), 0), cg_add(f, CG_ADD, CG_I64, v, w, 0), 0);
      cg_add(f, CG_RET, CG_VOID, CG_NO, 0, 0);
      cg_block_finish(f, block);
      TEST_CHECK(cg_optimize(f));
      TEST_CHECK(left_of(f, CG_LOAD) == loads);
      TEST_CHECK(left_of(f, CG_STORE) == stores);
   }

   /* A write that another is over: not when it is read, or when there is a
    * way out in between */
   for (i = 0; i < 3; i++)
   {
      cg_reset(f, CG_CALL_C);
      block     = cg_block_new(f);
      far_block = cg_block_new(f);
      other     = cg_block_new(f);
      cg_block_begin(f, block);
      at = cg_add(f, CG_ARG, CG_I64, 0, 0, 0);
      cg_add(f, CG_STORE, CG_I32, cg_add(f, CG_ADD, CG_I64, at, cg_const(f, CG_I64, 4), 0), cg_const(f, CG_I32, 1), 0);
      v = cg_add(f, CG_LOAD, CG_I32, i == 1 ? cg_add(f, CG_LOAD, CG_I64, at, 0, 0) : at, 0, 0);
      if (i != 2)
         cg_add(f, CG_STORE, CG_I64, at, cg_const(f, CG_I64, 2), 0);
      cg_add(f, CG_CONDBR, CG_VOID, cg_add_aux(f, CG_ICMP, CG_EQ, CG_I1, v, cg_const(f, CG_I32, 0), 0), far_block, other);
      cg_block_finish(f, block);
      cg_block_begin(f, far_block);
      if (i == 2)
         cg_add(f, CG_STORE, CG_I64, at, cg_const(f, CG_I64, 2), 0);
      cg_add(f, CG_RET, CG_VOID, CG_NO, 0, 0);
      cg_block_finish(f, far_block);
      cg_block_begin(f, other);
      cg_add(f, CG_RET, CG_VOID, CG_NO, 0, 0);
      cg_block_finish(f, other);
      TEST_CHECK(cg_optimize(f));
      TEST_CHECK(left_of(f, CG_STORE) == (i ? 2u : 1u));
   }

   /* A float, longer and short again; and a branch that goes one way */
   cg_reset(f, CG_CALL_C);
   block     = cg_block_new(f);
   far_block = cg_block_new(f);
   other     = cg_block_new(f);
   cg_block_begin(f, block);
   at = cg_add(f, CG_ARG, CG_I64, 0, 0, 0);
   v  = cg_add(f, CG_LOAD, CG_F32, at, 0, 0);
   w  = cg_add_aux(f, CG_V1, CG_F64_F32, CG_F32, cg_add_aux(f, CG_V1, CG_F32_F64, CG_F64, v, 0, 0), 0, 0);
   i  = cg_add_aux(f, CG_ICMP, CG_ULT, CG_I1, cg_const(f, CG_I64, 5), cg_const(f, CG_I64, 7), 0);
   cg_add(f, CG_CONDBR, CG_VOID, cg_add(f, CG_XOR, CG_I1, i, cg_const(f, CG_I1, 1), 0), far_block, other);
   cg_block_finish(f, block);
   cg_block_begin(f, far_block);
   cg_add(f, CG_STORE, CG_F32, at, v, 0);
   cg_add(f, CG_BR, CG_VOID, other, 0, 0);
   cg_block_finish(f, far_block);
   cg_block_begin(f, other);
   v = cg_phi(f, CG_F32, 2);
   cg_phi_set(f, v, 0, block, w);
   cg_phi_set(f, v, 1, far_block, v);
   cg_add(f, CG_STORE, CG_F32, cg_add(f, CG_ADD, CG_I64, at, cg_const(f, CG_I64, 4), 0), v, 0);
   cg_add(f, CG_RET, CG_VOID, CG_NO, 0, 0);
   cg_block_finish(f, other);
   TEST_CHECK(cg_optimize(f));
   TEST_CHECK(left_of(f, CG_V1) == 0);
   TEST_CHECK(left_of(f, CG_CONDBR) == 0);
   TEST_CHECK(left_of(f, CG_PHI) == 0);
   TEST_CHECK(left_of(f, CG_STORE) == 1);
}

/* The same function, for what it does to be worked out from when f is not
 * what it was */
/* How often op is in the block that is its own way back */
static uint32_t in_loop(const struct cg_function *f, int op)
{
   uint32_t b, v, count = 0;
   for (b = 0; b < f->blocks_size; b++)
   {
      const struct cg_ins *last = &f->ins[f->blocks[b].block_end - 1];
      if (last->ins_op == CG_CONDBR && (last->ins_b == b || last->ins_c == b))
         for (v = f->blocks[b].block_first; v < f->blocks[b].block_end; v++)
            count += f->ins[v].ins_op == op;
   }
   return count;
}

/* What a loop does not have to do each time, on the way in and out of it */
static void loops(struct cg_function *f)
{
   uint32_t i, entry, second, head, done, at, number, count, same, next, v, once, late;

   for (i = 0; i < 5; i++)
   {
      cg_reset(f, CG_CALL_C);
      entry  = cg_block_new(f);
      second = cg_block_new(f);
      head   = cg_block_new(f);
      done   = cg_block_new(f);
      cg_block_begin(f, entry);
      at     = cg_add(f, CG_ARG, CG_I64, 0, 0, 0);
      number = cg_add(f, CG_ARG, CG_I64, 1, 0, 0);
      /* (3: it is come to from two places) */
      v = cg_add_aux(f, CG_ICMP, CG_ULT, CG_I1, number, cg_const(f, CG_I64, 9), 0);
      cg_add(f, CG_CONDBR, CG_VOID, v, second, i == 3 ? head : done);
      cg_block_finish(f, entry);
      cg_block_begin(f, second);
      cg_add(f, CG_STORE, CG_I64, at, number, 0);
      cg_add(f, CG_BR, CG_VOID, head, 0, 0);
      cg_block_finish(f, second);

      cg_block_begin(f, head);
      count = cg_phi(f, CG_I64, i == 3 ? 3 : 2);
      same  = cg_phi(f, CG_I64, i == 3 ? 3 : 2);
      once  = cg_add(f, CG_MUL, CG_I64, same, same, 0);
      v     = cg_add(f, CG_LOAD, CG_I64, cg_add(f, CG_ADD, CG_I64, at, cg_const(f, CG_I64, 8), 0), 0, 0);
      f->ins[v].ins_flags = CG_MEM_KIND_IS(1);
      once  = cg_add(f, CG_ADD, CG_I64, once, v, 0);
      late  = cg_add(f, CG_BSWAP, CG_I64, count, 0, 0);
      next  = cg_add(f, CG_ADD, CG_I64, count, cg_add(f, CG_OR, CG_I64, once, cg_const(f, CG_I64, 1), 0), 0);
      v     = cg_add(f, CG_STORE, CG_I64, number, next, 0);
      /* (1: nobody knows where that is; 4: where what is read can be; 2: the way back needs it) */
      f->ins[v].ins_flags = (uint8_t)CG_MEM_KIND_IS(i == 1 ? 0 : i == 4 ? 1 : 2);
      if (i == 2)
         next = late;
      cg_phi_set(f, count, 0, head, next);
      cg_phi_set(f, same, 0, head, cg_add(f, CG_XOR, CG_I64, cg_add(f, CG_XOR, CG_I64, same, cg_const(f, CG_I64, 5), 0), cg_const(f, CG_I64, 5), 0));
      v = cg_add_aux(f, CG_ICMP, CG_ULT, CG_I1, next, cg_const(f, CG_I64, 1000), 0);
      cg_add(f, CG_CONDBR, CG_VOID, v, head, done);
      cg_block_finish(f, head);

      cg_block_begin(f, done);
      v = i == 3 ? late : cg_phi(f, CG_I64, 2);
      if (i != 3)
      {
         cg_phi_set(f, v, 0, entry, number);
         cg_phi_set(f, v, 1, head, late);
         late = CG_NO;
      }
      cg_add(f, CG_STORE, CG_I64, at, v, 0);
      cg_add(f, CG_RET, CG_VOID, CG_NO, 0, 0);
      cg_block_finish(f, done);
      cg_phi_set(f, count, 1, second, at);
      cg_phi_set(f, same, 1, second, number);
      if (i == 3)
      {
         cg_phi_set(f, count, 2, entry, number);
         cg_phi_set(f, same, 2, entry, number);
      }
      TEST_CHECK(cg_optimize(f) && cg_order(f) && cg_check(f));
      TEST_CHECK(in_loop(f, CG_PHI) == 1);
      TEST_CHECK(in_loop(f, CG_MUL) == 0);
      TEST_CHECK(in_loop(f, CG_LOAD) == (i == 1 || i == 4));
      TEST_CHECK(in_loop(f, CG_BSWAP) == (i != 3));
      TEST_CHECK(left_of(f, CG_MUL) == 1 && left_of(f, CG_BSWAP) == 1);
   }
}

/* What is asked for after a loop only, in a block with two phis, one of which
 * turns out to be a number: it is made after the other */
static void after_loop(struct cg_function *f)
{
   uint32_t b[6], at, number, count, next, late, v, dead, live, i;

   cg_reset(f, CG_CALL_C);
   for (i = 0; i < 6; i++)
      b[i] = cg_block_new(f);
   cg_block_begin(f, b[0]);
   at     = cg_add(f, CG_ARG, CG_I64, 0, 0, 0);
   number = cg_add(f, CG_ARG, CG_I64, 1, 0, 0);
   cg_add(f, CG_BR, CG_VOID, b[1], 0, 0);
   cg_block_finish(f, b[0]);

   cg_block_begin(f, b[1]);
   count = cg_phi(f, CG_I64, 2);
   next  = cg_add(f, CG_ADD, CG_I64, count, cg_const(f, CG_I64, 3), 0);
   late  = cg_add(f, CG_BSWAP, CG_I64, count, 0, 0);
   cg_phi_set(f, count, 0, b[0], number);
   cg_phi_set(f, count, 1, b[1], next);
   v = cg_add_aux(f, CG_ICMP, CG_ULT, CG_I1, next, cg_const(f, CG_I64, 1000), 0);
   cg_add(f, CG_CONDBR, CG_VOID, v, b[1], b[2]);
   cg_block_finish(f, b[1]);

   cg_block_begin(f, b[2]);
   v = cg_add_aux(f, CG_ICMP, CG_ULT, CG_I1, number, cg_const(f, CG_I64, 9), 0);
   cg_add(f, CG_CONDBR, CG_VOID, v, b[3], b[4]);
   cg_block_finish(f, b[2]);
   for (i = 3; i < 5; i++)
   {
      cg_block_begin(f, b[i]);
      cg_add(f, CG_STORE, CG_I64, at, i == 3 ? number : next, 0);
      cg_add(f, CG_BR, CG_VOID, b[5], 0, 0);
      cg_block_finish(f, b[i]);
   }

   cg_block_begin(f, b[5]);
   dead = cg_phi(f, CG_I64, 2);
   live = cg_phi(f, CG_I64, 2);
   for (i = 0; i < 2; i++)
   {
      cg_phi_set(f, dead, i, b[3 + i], at);
      cg_phi_set(f, live, i, b[3 + i], i ? next : number);
   }
   v = cg_add(f, CG_ADD, CG_I64, cg_add(f, CG_XOR, CG_I64, live, late, 0), dead, 0);
   cg_add(f, CG_STORE, CG_I64, at, v, 0);
   cg_add(f, CG_RET, CG_VOID, CG_NO, 0, 0);
   cg_block_finish(f, b[5]);
   TEST_CHECK(cg_optimize(f) && cg_order(f) && cg_check(f));
   TEST_CHECK(in_loop(f, CG_BSWAP) == 0 && left_of(f, CG_BSWAP) == 1);
}

/* What is known of vectors, of branches and of shuffles */
static void knows(struct cg_function *f)
{
   static const uint32_t words[] = { 1, 0x80000000u, 0xFFFF0003u, 7 }, ones[] = { 1, 1, 1, 1 };
   static const uint8_t turned[] = { 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 };
   static const uint8_t low[] = { 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3 };
   uint32_t b[4], at, v, w, i;

   /* 32 bits at 8: (words + 1) >> 1, of which the third is 0x7FFF8002; as a number */
   cg_reset(f, CG_CALL_C);
   b[0] = cg_block_new(f);
   cg_block_begin(f, b[0]);
   at = cg_add(f, CG_ARG, CG_I64, 0, 0, 0);
   v  = cg_add_aux(f, CG_V2, CG_ADD_32, CG_V128, cg_vconst(f, CG_V128, words), cg_vconst(f, CG_V128, ones), 0);
   v  = cg_add_aux(f, CG_VSHIFT, CG_LSHR_32_ALL, CG_V128, v, 1, 0);
   v  = cg_add_aux(f, CG_VPART, CG_PART_32 + 2, CG_I32, v, 0, 0);
   cg_add(f, CG_STORE, CG_I32, at, v, 0);
   cg_add(f, CG_RET, CG_VOID, CG_NO, 0, 0);
   cg_block_finish(f, b[0]);
   TEST_CHECK(cg_optimize(f) && f->ins[v].ins_op == CG_CONST && f->ins[v].ins_a == 0x7FFF8002u);
   TEST_CHECK(left_of(f, CG_VCONST) == 0);

   /* Turned around twice is nothing, and of a copy of a part that part */
   for (i = 0; i < 2; i++)
   {
      cg_reset(f, CG_CALL_C);
      b[0] = cg_block_new(f);
      cg_block_begin(f, b[0]);
      at = cg_add(f, CG_ARG, CG_I64, 0, 0, 0);
      v  = cg_add(f, CG_LOAD, CG_V128, at, 0, 0);
      w  = cg_vshuf(f, cg_vshuf(f, v, CG_NO, turned), CG_NO, i ? low : turned);
      cg_add(f, CG_STORE, CG_V128, cg_add(f, CG_ADD, CG_I64, at, cg_const(f, CG_I64, 16), 0), w, 0);
      cg_add(f, CG_RET, CG_VOID, CG_NO, 0, 0);
      cg_block_finish(f, b[0]);
      TEST_CHECK(cg_optimize(f));
      TEST_CHECK(left_of(f, CG_VSHUF) == i);
      if (i)
         TEST_CHECK(f->ins[w].ins_a == v && f->lists[f->ins[w].ins_c] == 0x0C0D0E0Fu);
   }

   /* Asked again the other way around, where the answer is known; and where
    * it is not (1) */
   for (i = 0; i < 2; i++)
   {
      cg_reset(f, CG_CALL_C);
      b[0] = cg_block_new(f);
      b[1] = cg_block_new(f);
      b[2] = cg_block_new(f);
      b[3] = cg_block_new(f);
      cg_block_begin(f, b[0]);
      at = cg_add(f, CG_ARG, CG_I64, 0, 0, 0);
      v  = cg_add(f, CG_ARG, CG_I64, 1, 0, 0);
      cg_add(f, CG_CONDBR, CG_VOID, cg_add_aux(f, CG_ICMP, CG_SLT, CG_I1, v, at, 0), b[1], i ? b[1] : b[3]);
      cg_block_finish(f, b[0]);
      cg_block_begin(f, b[1]);
      cg_add(f, CG_CONDBR, CG_VOID, cg_add_aux(f, CG_ICMP, CG_SGE, CG_I1, v, at, 0), b[3], b[2]);
      cg_block_finish(f, b[1]);
      cg_block_begin(f, b[2]);
      cg_add(f, CG_STORE, CG_I64, at, v, 0);
      cg_add(f, CG_RET, CG_VOID, CG_NO, 0, 0);
      cg_block_finish(f, b[2]);
      cg_block_begin(f, b[3]);
      cg_add(f, CG_RET, CG_VOID, CG_NO, 0, 0);
      cg_block_finish(f, b[3]);
      TEST_CHECK(cg_optimize(f));
      TEST_CHECK(left_of(f, CG_CONDBR) == 1);
   }

   /* All registers given back in one place */
   cg_reset(f, CG_CALL_KEEPS);
   for (i = 0; i < 4; i++)
      b[i] = cg_block_new(f);
   cg_block_begin(f, b[0]);
   at = cg_add(f, CG_ARG, CG_I64, 0, 0, 0);
   v  = cg_add_aux(f, CG_ICMP, CG_EQ, CG_I1, at, cg_const(f, CG_I64, 0), 0);
   cg_add(f, CG_CONDBR, CG_VOID, v, b[1], b[2]);
   cg_block_finish(f, b[0]);
   cg_block_begin(f, b[1]);
   cg_add(f, CG_RET, CG_VOID, CG_NO, 0, 0);
   cg_block_finish(f, b[1]);
   cg_block_begin(f, b[2]);
   v = cg_add(f, CG_LOAD, CG_I8, at, 0, 0);
   cg_add(f, CG_STORE, CG_I8, at, cg_const(f, CG_I8, 1), 0);
   cg_add(f, CG_CONDBR, CG_VOID, cg_add_aux(f, CG_ICMP, CG_EQ, CG_I1, v, cg_const(f, CG_I8, 0), 0), b[3], b[1]);
   cg_block_finish(f, b[2]);
   cg_block_begin(f, b[3]);
   cg_add(f, CG_STORE, CG_I8, at, cg_const(f, CG_I8, 2), 0);
   cg_add(f, CG_RET, CG_VOID, CG_NO, 0, 0);
   cg_block_finish(f, b[3]);
   TEST_CHECK(cg_optimize(f) && left_of(f, CG_RET) == 1);
}

static void copy_of(struct cg_function *copy, const struct cg_function *f)
{
   *copy        = *f;
   copy->ins    = (struct cg_ins*)malloc(f->ins_size * sizeof(*f->ins));
   copy->blocks = (struct cg_block*)malloc(f->blocks_size * sizeof(*f->blocks));
   copy->lists  = (uint32_t*)malloc((f->lists_size + 1) * sizeof(*f->lists));
   memcpy(copy->ins, f->ins, f->ins_size * sizeof(*f->ins));
   memcpy(copy->blocks, f->blocks, f->blocks_size * sizeof(*f->blocks));
   memcpy(copy->lists, f->lists, f->lists_size * sizeof(*f->lists));
}

int main(int argc, char **argv)
{
   const uint32_t rounds = argc > 1 ? (uint32_t)atoi(argv[1]) : 60000;
   const size_t   room   = 1 << 20;
   uint8_t *code = (uint8_t*)mmap(NULL, room, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
   static struct world start, want, got;
   struct cg_function f;
#ifdef __x86_64__
   unsigned int a, b, c, d;
#endif
   unsigned int has = 0;
   size_t gate_size, keeps_at[3], bytes = 0;
   uint32_t n, tested = 0, less = 0;

   if (code == (uint8_t*)MAP_FAILED)
      return 0;
#ifdef __x86_64__
   __cpuid(1, a, b, c, d);
   if (c & (1u << 22))
      has |= CG_HAS_MOVBE;
   if (__builtin_cpu_supports("sse4.1"))
      has |= CG_HAS_SSE41;
   if (__builtin_cpu_supports("avx"))
      has |= CG_HAS_AVX;
   if (__builtin_cpu_supports("avx2"))
      has |= CG_HAS_AVX2;
   if (__builtin_cpu_supports("fma"))
      has |= CG_HAS_FMA;
   if (__builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512cd") && __builtin_cpu_supports("avx512bw")
         && __builtin_cpu_supports("avx512dq") && __builtin_cpu_supports("avx512vl") && __builtin_cpu_supports("avx512vbmi")
         && __builtin_cpu_supports("avx512vnni") && __builtin_cpu_supports("gfni"))
      has |= CG_HAS_AVX512 | CG_HAS_VBMI | CG_HAS_VNNI | CG_HAS_GFNI;
   __cpuid_count(7, 0, a, b, c, d);
   if (b & (1u << 8))
      has |= CG_HAS_BMI2;
   __cpuid(0x80000001u, a, b, c, d);
   if (c & (1u << 5))
      has |= CG_HAS_LZCNT;
#else
   has = CG_HAS_SSE41 | CG_HAS_AVX | CG_HAS_FMA;
#endif

   values    = (uint64_t*)malloc(INSTRUCTIONS * sizeof(*values));
   vectors   = (union vec*)malloc(INSTRUCTIONS * sizeof(*vectors));
#ifdef __x86_64__
   gate_size = (gate(code, room) + 63) & ~(size_t)63;
#else
   gate_size = 0;
#endif
   cg_init(&f);
   keeps_at[0] = gate_size;
   gate_size  += keeps(&f, code + gate_size, room - gate_size, 0);
   keeps_at[1] = gate_size;
   if (has & CG_HAS_AVX)
      gate_size += keeps(&f, code + gate_size, room - gate_size, CG_HAS_SSE41 | CG_HAS_AVX);
   keeps_at[2] = gate_size;
   if (has & CG_HAS_AVX512)
      gate_size += keeps(&f, code + gate_size, room - gate_size, CG_HAS_SSE41 | CG_HAS_AVX | CG_HAS_AVX2 | CG_HAS_AVX512);

   for (n = 0; n < rounds && test_failures < 5; n++)
   {
      const int convention = n & 1 ? CG_CALL_GHC : CG_CALL_C;
      unsigned int with = n & 2 ? has : has & (n >> 2);
      struct cg_function plain;
      uint64_t args[7], r, w;
      size_t size;
      uint32_t i;

      random_state = ((uint64_t)n + 1) * 0x9E3779B1u;
      for (i = 0; i < 8; i++)
         rnd(2);
      /* Each with what comes before it */
#ifdef __aarch64__
      with |= CG_HAS_SSE41;
#endif
      if (!(with & CG_HAS_SSE41))
         with &= ~(CG_HAS_AVX | CG_HAS_AVX2 | CG_HAS_FMA);
      if (!(with & CG_HAS_AVX))
         with &= ~(CG_HAS_AVX2 | CG_HAS_FMA);
      with_fma     = (with & CG_HAS_FMA) != 0;
      if (!(with & CG_HAS_AVX2))
         with &= 0xFFu;
      with_256     = (with & CG_HAS_AVX2) != 0;
      with_vx      = (with & (CG_HAS_AVX512 | CG_HAS_VBMI | CG_HAS_VNNI | CG_HAS_GFNI)) == (CG_HAS_AVX512 | CG_HAS_VBMI | CG_HAS_VNNI | CG_HAS_GFNI);
      with_avx     = (with & CG_HAS_AVX) != 0;
      with_vectors = !(with & CG_HAS_SSE41) || n % 3 == 0 ? 0 : 1 + (int)rnd(4);
      make(&f, convention, n % 50 == 0 ? 400 : 4 + (int)rnd(40));
      copy_of(&plain, &f);
      if (n % 5 && !longer_and_short(&f))
      {
         /* (some of memory only so that it has to be read as it says) */
         for (i = 0; i < f.ins_size; i++)
            if ((f.ins[i].ins_op == CG_LOAD || f.ins[i].ins_op == CG_STORE) && !rnd(8))
               f.ins[i].ins_flags = CG_MEM_VOLATILE;
         TEST_CHECK(cg_optimize(&f));
         for (i = 0; i < f.ins_size; i++)
            less += f.ins[i].ins_op == CG_CONST && f.ins[i].ins_aux == CG_NOTHING;
      }

      /* (every other time so small that it does not fit: nothing is written
       * past the end) */
      code[gate_size + 64] = 0xCC;
      size = compile(&f, with, code + gate_size, 64);
      TEST_CHECK(code[gate_size + 64] == 0xCC);
      TEST_CHECK(size == compile(&f, with, code + gate_size, room - gate_size - 256));
      TEST_CHECK(size > 0);
      TEST_CHECK(cg_check(&f));
      if (!size || size > room - gate_size - 256)
      {
         free(plain.ins);
         free(plain.blocks);
         free(plain.lists);
         continue;
      }
      bytes += size;

      /* What it calls is too far for it: a jump there */
#ifdef __x86_64__
      {
         struct x64_buf buf;
         const size_t stub = (size + 15) & ~(size_t)15;
         buf.x64_code = code + gate_size + stub;
         buf.x64_size = 0;
         buf.x64_room = 128;
         x64_mov_imm(&buf, X64_RAX, (uint64_t)(size_t)callee);
         x64_rr(&buf, 0xFF, 0, 4, X64_RAX);
         while (buf.x64_size < 32)
            x64_byte(&buf, 0xCC);
         x64_mov_imm(&buf, X64_RAX, (uint64_t)(size_t)callee3);
         x64_rr(&buf, 0xFF, 0, 4, X64_RAX);
         while (buf.x64_size < 64)
            x64_byte(&buf, 0xCC);
         /* (it can do with no register but R11) */
         x64_mov_imm(&buf, X64_R11, (uint64_t)(size_t)(code + keeps_at[with & CG_HAS_AVX512 ? 2 : with & CG_HAS_AVX ? 1 : 0]));
         x64_rr(&buf, 0xFF, 0, 4, X64_R11);
         buf.x64_code = code + gate_size;
         buf.x64_room = size;
         for (i = 0; i < f.relocs_size; i++)
            x64_put_u32(&buf, f.relocs[i].reloc_at, (uint32_t)stub + f.relocs[i].reloc_symbol * 32 - (f.relocs[i].reloc_at + 4));
      }
#else
      {
         const size_t stub = (size + 15) & ~(size_t)15;
         uint8_t *const at = code + gate_size;
         onward(at + stub, (uint64_t)(size_t)callee);
         onward(at + stub + 32, (uint64_t)(size_t)callee3);
         onward(at + stub + 64, (uint64_t)(size_t)(code + keeps_at[0]));
         for (i = 0; i < f.relocs_size; i++)
            branch_to(at + f.relocs[i].reloc_at, at + stub + f.relocs[i].reloc_symbol * 32);
      }
      __builtin___clear_cache((char*)code, (char*)code + room);
#endif

      for (i = 0; i < sizeof(start.memory); i++)
         start.memory[i] = (uint8_t)rnd(256);
      for (i = 1; i < 6; i++)
         args[i] = rnd64();

      want    = start;
      now     = &want;
      args[0] = (uint64_t)(size_t)got.memory;
      args[6] = 0;
      /* (the same address for both: what is worked out is, and then moved) */
      got = start;
      now = &got;
      w   = work_out(&plain, args);
      free(plain.ins);
      free(plain.blocks);
      free(plain.lists);
      want = got;
      got  = start;
      if (convention == CG_CALL_GHC)
#ifdef __x86_64__
         r = ((run_gate)(size_t)code)(code + gate_size, args);
#else
         r = gate_a64(code + gate_size, args);
#endif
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
   TEST_CHECK(less > tested * 4);
   finds(&f);
   loops(&f);
   after_loop(&f);
   knows(&f);

#ifdef __x86_64__
   if (has & CG_HAS_SSE41)
      windows_keeps(&f, code, room, CG_HAS_SSE41);
   if (has & CG_HAS_AVX)
      windows_keeps(&f, code, room, CG_HAS_SSE41 | CG_HAS_AVX);
#endif

   /* Not something it can do: it says so */
   cg_reset(&f, CG_CALL_GHC);
   TEST_CHECK(!compile(&f, has, code, room));
   cg_block_new(&f);
   cg_block_begin(&f, 0);
   cg_add(&f, CG_RET, CG_VOID, 7, 0, 0);
   cg_block_finish(&f, 0);
   TEST_CHECK(!compile(&f, has, code, room));
   cg_reset(&f, CG_CALL_GHC);
   cg_block_new(&f);
   cg_block_begin(&f, 0);
   cg_add(&f, CG_BR, CG_VOID, 3, 0, 0);
   cg_block_finish(&f, 0);
   TEST_CHECK(!compile(&f, has, code, room));

   cg_free(&f);
   free(values);
   free(vectors);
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
