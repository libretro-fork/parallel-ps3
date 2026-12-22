/* What a DXIL vertex stage calls, on the CPU: enough to run the shader
 * cases' vertex stages and hold what they write to what Vulkan captured. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK 16384u
struct res { uint32_t kind, binding, block, real; };
static struct res g_res[64];
static uint32_t g_nres, g_nblocks, g_has_push, g_nisig, g_isig[64], g_nosig;
static int32_t g_obase[64];
static uint8_t *g_blocks, g_push[128];
static uint32_t g_out[72], g_vertex;
void shader_main(void);

static float f_of(uint32_t x) { float f; memcpy(&f, &x, 4); return f; }
static uint32_t u_of(float f) { uint32_t x; memcpy(&x, &f, 4); return x; }
static const struct res *res_at(unsigned binding, unsigned k0, unsigned k1, unsigned k2)
{
   uint32_t i;
   for (i = 0; i < g_nres; i++)
      if (g_res[i].binding == binding && (g_res[i].kind == k0 || g_res[i].kind == k1 || g_res[i].kind == k2))
         return &g_res[i];
   return NULL;
}
#define REG(h) (((unsigned)(uintptr_t)(h) - 1) & 0xFFFF)

void rt_cb(void *h, uint32_t row, uint32_t *out)
{
   unsigned reg = REG(h);
   const struct res *r = res_at(reg, 1, 1, 1);
   memset(out, 0, 16);
   if (reg == 1 && g_has_push) { if (row < 8) memcpy(out, g_push + row * 16, 16); return; }
   if (r && row < BLOCK / 16) memcpy(out, g_blocks + r->block * BLOCK + row * 16, 16);
}
void rt_buf(void *h, uint32_t index, uint32_t *out, int flt)
{
   unsigned reg = REG(h), k;
   const struct res *r = res_at(reg, 2, 3, 3);
   memset(out, 0, 16);
   if (!r) return;
   if (r->kind == 2)
   {
      for (k = 0; k < 4; k++)
         if ((uint64_t)index + k * 4 + 4 <= BLOCK) memcpy(out + k, g_blocks + r->block * BLOCK + index + k * 4, 4);
      return;
   }
   if (index < BLOCK)
   {
      uint8_t v = (uint8_t)(index * 13 + r->binding);
      if (flt) { out[0] = u_of(v / 255.0f); out[3] = u_of(1.0f); } else { out[0] = v; out[3] = 1; }
   }
}
void rt_dims(void *h, uint32_t *out)
{
   const struct res *r = res_at(REG(h), 2, 3, 3);
   memset(out, 0, 16);
   if (r) out[0] = BLOCK;
}
void rt_two(int code, uint32_t a, uint32_t b, uint32_t *out)
{
   switch (code)
   {
      case 43: out[0] = b ? a / b : 0xFFFFFFFFu; out[1] = b ? a % b : 0xFFFFFFFFu; break;
      case 42: { uint64_t p = (uint64_t)a * b; out[0] = (uint32_t)(p >> 32); out[1] = (uint32_t)p; break; }
      case 41: { int64_t p = (int64_t)(int32_t)a * (int32_t)b; out[0] = (uint32_t)((uint64_t)p >> 32); out[1] = (uint32_t)p; break; }
      case 44: out[0] = a + b; out[1] = out[0] < a; break;
      default: out[0] = a - b; out[1] = a < b; break;
   }
}

float li_f(int o, int id, int row, int col, int v) __asm__("dx.op.loadInput.f32");
float li_f(int o, int id, int row, int col, int v) { (void)o; (void)id; (void)row; (void)col; (void)v; fprintf(stderr, "float input\n"); exit(3); }
uint32_t li_i(int o, int id, int row, int col, int v) __asm__("dx.op.loadInput.i32");
uint32_t li_i(int o, int id, int row, int col, int v)
{
   (void)o; (void)row; (void)col; (void)v;
   if ((unsigned)id < g_nisig && g_isig[id] == 1) return g_vertex;
   if ((unsigned)id < g_nisig && g_isig[id] == 2) return 0;
   fprintf(stderr, "input %d\n", id); exit(3);
}
static void so(int id, int col, uint32_t x)
{
   col &= 0xFF;
   if ((unsigned)id < g_nosig && g_obase[id] >= 0 && g_obase[id] + col < 72) g_out[g_obase[id] + col] = x;
}
void so_f(int o, int id, int row, int col, float x) __asm__("dx.op.storeOutput.f32");
void so_f(int o, int id, int row, int col, float x) { (void)o; (void)row; so(id, col, u_of(x)); }
void so_i(int o, int id, int row, int col, uint32_t x) __asm__("dx.op.storeOutput.i32");
void so_i(int o, int id, int row, int col, uint32_t x) { (void)o; (void)row; so(id, col, x); }

float bc_if(int o, uint32_t x) __asm__("dx.op.bitcastI32toF32");
float bc_if(int o, uint32_t x) { (void)o; return f_of(x); }
uint32_t bc_fi(int o, float x) __asm__("dx.op.bitcastF32toI32");
uint32_t bc_fi(int o, float x) { (void)o; return u_of(x); }

float un_f(int o, float x) __asm__("dx.op.unary.f32");
float un_f(int o, float x)
{
   switch (o)
   {
      case 6: return fabsf(x);
      case 7: return x != x ? 0.0f : x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x;
      case 12: return cosf(x);
      case 13: return sinf(x);
      case 14: return tanf(x);
      case 21: return exp2f(x);
      case 22: return x - floorf(x);
      case 23: return log2f(x);
      case 24: return sqrtf(x);
      case 25: return 1.0f / sqrtf(x);
      case 26: return nearbyintf(x);
      case 27: return floorf(x);
      case 28: return ceilf(x);
      case 29: return truncf(x);
      case 83: case 84: case 85: case 86: return 0.0f;
      default: fprintf(stderr, "unary %d\n", o); exit(3);
   }
}
uint32_t un_i(int o, uint32_t x) __asm__("dx.op.unary.i32");
uint32_t un_i(int o, uint32_t x)
{
   uint32_t r = 0; int i;
   if (o != 30) { fprintf(stderr, "unary.i32 %d\n", o); exit(3); }
   for (i = 0; i < 32; i++) if (x & (1u << i)) r |= 1u << (31 - i);
   return r;
}
uint32_t un_b(int o, uint32_t x) __asm__("dx.op.unaryBits.i32");
uint32_t un_b(int o, uint32_t x)
{
   int i;
   switch (o)
   {
      case 31: { uint32_t n = 0; while (x) { n += x & 1; x >>= 1; } return n; }
      case 32: for (i = 0; i < 32; i++) if (x & (1u << i)) return (uint32_t)i; return 0xFFFFFFFFu;
      case 33: for (i = 31; i >= 0; i--) if (x & (1u << i)) return (uint32_t)(31 - i); return 0xFFFFFFFFu;
      default:
         if (x & 0x80000000u) x = ~x;
         for (i = 31; i >= 0; i--) if (x & (1u << i)) return (uint32_t)(31 - i);
         return 0xFFFFFFFFu;
   }
}
float bin_f(int o, float a, float b) __asm__("dx.op.binary.f32");
float bin_f(int o, float a, float b)
{
   if (a != a) return b;
   if (b != b) return a;
   return o == 35 ? (a > b ? a : b) : (a < b ? a : b);
}
uint32_t bin_i(int o, uint32_t a, uint32_t b) __asm__("dx.op.binary.i32");
uint32_t bin_i(int o, uint32_t a, uint32_t b)
{
   switch (o)
   {
      case 37: return (int32_t)a > (int32_t)b ? a : b;
      case 38: return (int32_t)a < (int32_t)b ? a : b;
      case 39: return a > b ? a : b;
      default: return a < b ? a : b;
   }
}
float ter_f(int o, float a, float b, float c) __asm__("dx.op.tertiary.f32");
float ter_f(int o, float a, float b, float c) { volatile float m = a * b; return o == 47 ? fmaf(a, b, c) : m + c; }
uint32_t ter_i(int o, uint32_t a, uint32_t b, uint32_t c) __asm__("dx.op.tertiary.i32");
uint32_t ter_i(int o, uint32_t a, uint32_t b, uint32_t c)
{
   uint32_t w, off;
   if (o == 48 || o == 49) return a * b + c;
   w = a & 31; off = b & 31;
   if (!w) return 0;
   if (w + off < 32)
   {
      uint32_t t = c << (32 - (w + off));
      return o == 51 ? (uint32_t)((int32_t)t >> (32 - w)) : t >> (32 - w);
   }
   return o == 51 ? (uint32_t)((int32_t)c >> off) : c >> off;
}
uint32_t quat(int o, uint32_t w, uint32_t off, uint32_t src, uint32_t dst) __asm__("dx.op.quaternary.i32");
uint32_t quat(int o, uint32_t w, uint32_t off, uint32_t src, uint32_t dst)
{
   uint32_t mask;
   (void)o; w &= 31; off &= 31;
   mask = (((1u << w) - 1) << off);
   return ((src << off) & mask) | (dst & ~mask);
}
float dot2(int o, float ax, float ay, float bx, float by) __asm__("dx.op.dot2.f32");
float dot2(int o, float ax, float ay, float bx, float by) { (void)o; return ax * bx + ay * by; }
float dot3(int o, float ax, float ay, float az, float bx, float by, float bz) __asm__("dx.op.dot3.f32");
float dot3(int o, float ax, float ay, float az, float bx, float by, float bz) { (void)o; return ax * bx + ay * by + az * bz; }
float dot4(int o, float ax, float ay, float az, float aw, float bx, float by, float bz, float bw) __asm__("dx.op.dot4.f32");
float dot4(int o, float ax, float ay, float az, float aw, float bx, float by, float bz, float bw) { (void)o; return ax * bx + ay * by + az * bz + aw * bw; }
void discard(int o, int c) __asm__("dx.op.discard");
void discard(int o, int c) { (void)o; (void)c; }
uint32_t f2h(int o, float f) __asm__("dx.op.legacyF32ToF16");
uint32_t f2h(int o, float f)
{
   uint32_t x = u_of(f), sign = (x >> 16) & 0x8000, mant = x & 0x7FFFFF; int e = (int)((x >> 23) & 0xFF) - 127 + 15;
   (void)o;
   if (((x >> 23) & 0xFF) == 0xFF) return sign | 0x7C00 | (mant ? 0x200 : 0);
   if (e >= 31) return sign | 0x7C00;
   if (e <= 0)
   {
      uint32_t m;
      if (e < -10) return sign;
      m = (mant | 0x800000) >> (1 - e);
      return sign | ((m + 0x0FFF + ((m >> 13) & 1)) >> 13);
   }
   return sign | (((uint32_t)e << 10) + ((mant + 0x0FFF + ((mant >> 13) & 1)) >> 13));
}
float h2f(int o, uint32_t h) __asm__("dx.op.legacyF16ToF32");
float h2f(int o, uint32_t h)
{
   uint32_t sign = (h & 0x8000) << 16, e = (h >> 10) & 31, m = h & 0x3FF;
   (void)o;
   if (e == 31) return f_of(sign | 0x7F800000 | (m << 13));
   if (!e)
   {
      if (!m) return f_of(sign);
      e = 1;
      while (!(m & 0x400)) { m <<= 1; e--; }
      m &= 0x3FF;
      return f_of(sign | ((e + 112) << 23) | (m << 13));
   }
   return f_of(sign | ((e + 112) << 23) | (m << 13));
}

int main(int argc, char **argv)
{
   FILE *f = fopen(argv[1], "rb"); uint32_t i, seed;
   (void)argc;
   if (!f) return 2;
   fread(&g_nres, 4, 1, f); fread(g_res, 16, g_nres, f);
   fread(&g_nblocks, 4, 1, f); fread(&g_has_push, 4, 1, f);
   fread(&g_nisig, 4, 1, f); fread(g_isig, 4, g_nisig, f);
   fread(&g_nosig, 4, 1, f); fread(g_obase, 4, g_nosig, f);
   g_blocks = malloc(g_nblocks * BLOCK + 16);
   for (seed = 0; seed < 3; seed++)
   {
      fread(g_blocks, BLOCK, g_nblocks, f); fread(g_push, 1, 128, f);
      for (i = 0; i < 4; i++)
      {
         g_vertex = i;
         memset(g_out, 0xee, sizeof(g_out));
         shader_main();
         fwrite(g_out, 4, 72, stdout);
      }
   }
   return 0;
}
