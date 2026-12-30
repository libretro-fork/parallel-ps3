/* The reference SPU of the tests (spu_ref.h). One instruction at a time,
 * by the book: the instruction set as the Cell's SPU has it, single
 * precision as the core's interpreter does it. C89. */

#include "spu_ref.h"

#include <math.h>
#include <string.h>

#include "spu_ref_ops.inc"

/* The estimate instructions' tables, as the core has them
 * (Emu/Cell/SPUThread.cpp) */
const uint32_t spu_ref_frest_fraction_lut[32] =
{
   0x7FFBE0, 0x7F87A6, 0x70EF72, 0x708B40, 0x638B12, 0x633AEA, 0x5792C4, 0x574AA0,
   0x4CCA7E, 0x4C9262, 0x430A44, 0x42D62A, 0x3A2E12, 0x39FDFA, 0x3215E4, 0x31F1D2,
   0x2AA9BE, 0x2A85AC, 0x23D59A, 0x23BD8E, 0x1D8576, 0x1D8576, 0x17AD5A, 0x17AD5A,
   0x124543, 0x124543, 0x0D392D, 0x0D392D, 0x08851A, 0x08851A, 0x041D07, 0x041D07
};

static const uint32_t ref_frest_exponent_lut[256] =
{
   0x7F800000, 0x7E000000, 0x7D800000, 0x7D000000, 0x7C800000, 0x7C000000, 0x7B800000, 0x7B000000,
   0x7A800000, 0x7A000000, 0x79800000, 0x79000000, 0x78800000, 0x78000000, 0x77800000, 0x77000000,
   0x76800000, 0x76000000, 0x75800000, 0x75000000, 0x74800000, 0x74000000, 0x73800000, 0x73000000,
   0x72800000, 0x72000000, 0x71800000, 0x71000000, 0x70800000, 0x70000000, 0x6F800000, 0x6F000000,
   0x6E800000, 0x6E000000, 0x6D800000, 0x6D000000, 0x6C800000, 0x6C000000, 0x6B800000, 0x6B000000,
   0x6A800000, 0x6A000000, 0x69800000, 0x69000000, 0x68800000, 0x68000000, 0x67800000, 0x67000000,
   0x66800000, 0x66000000, 0x65800000, 0x65000000, 0x64800000, 0x64000000, 0x63800000, 0x63000000,
   0x62800000, 0x62000000, 0x61800000, 0x61000000, 0x60800000, 0x60000000, 0x5F800000, 0x5F000000,
   0x5E800000, 0x5E000000, 0x5D800000, 0x5D000000, 0x5C800000, 0x5C000000, 0x5B800000, 0x5B000000,
   0x5A800000, 0x5A000000, 0x59800000, 0x59000000, 0x58800000, 0x58000000, 0x57800000, 0x57000000,
   0x56800000, 0x56000000, 0x55800000, 0x55000000, 0x54800000, 0x54000000, 0x53800000, 0x53000000,
   0x52800000, 0x52000000, 0x51800000, 0x51000000, 0x50800000, 0x50000000, 0x4F800000, 0x4F000000,
   0x4E800000, 0x4E000000, 0x4D800000, 0x4D000000, 0x4C800000, 0x4C000000, 0x4B800000, 0x4B000000,
   0x4A800000, 0x4A000000, 0x49800000, 0x49000000, 0x48800000, 0x48000000, 0x47800000, 0x47000000,
   0x46800000, 0x46000000, 0x45800000, 0x45000000, 0x44800000, 0x44000000, 0x43800000, 0x43000000,
   0x42800000, 0x42000000, 0x41800000, 0x41000000, 0x40800000, 0x40000000, 0x3F800000, 0x3F000000,
   0x3E800000, 0x3E000000, 0x3D800000, 0x3D000000, 0x3C800000, 0x3C000000, 0x3B800000, 0x3B000000,
   0x3A800000, 0x3A000000, 0x39800000, 0x39000000, 0x38800000, 0x38000000, 0x37800000, 0x37000000,
   0x36800000, 0x36000000, 0x35800000, 0x35000000, 0x34800000, 0x34000000, 0x33800000, 0x33000000,
   0x32800000, 0x32000000, 0x31800000, 0x31000000, 0x30800000, 0x30000000, 0x2F800000, 0x2F000000,
   0x2E800000, 0x2E000000, 0x2D800000, 0x2D000000, 0x2C800000, 0x2C000000, 0x2B800000, 0x2B000000,
   0x2A800000, 0x2A000000, 0x29800000, 0x29000000, 0x28800000, 0x28000000, 0x27800000, 0x27000000,
   0x26800000, 0x26000000, 0x25800000, 0x25000000, 0x24800000, 0x24000000, 0x23800000, 0x23000000,
   0x22800000, 0x22000000, 0x21800000, 0x21000000, 0x20800000, 0x20000000, 0x1F800000, 0x1F000000,
   0x1E800000, 0x1E000000, 0x1D800000, 0x1D000000, 0x1C800000, 0x1C000000, 0x1B800000, 0x1B000000,
   0x1A800000, 0x1A000000, 0x19800000, 0x19000000, 0x18800000, 0x18000000, 0x17800000, 0x17000000,
   0x16800000, 0x16000000, 0x15800000, 0x15000000, 0x14800000, 0x14000000, 0x13800000, 0x13000000,
   0x12800000, 0x12000000, 0x11800000, 0x11000000, 0x10800000, 0x10000000, 0x0F800000, 0x0F000000,
   0x0E800000, 0x0E000000, 0x0D800000, 0x0D000000, 0x0C800000, 0x0C000000, 0x0B800000, 0x0B000000,
   0x0A800000, 0x0A000000, 0x09800000, 0x09000000, 0x08800000, 0x08000000, 0x07800000, 0x07000000,
   0x06800000, 0x06000000, 0x05800000, 0x05000000, 0x04800000, 0x04000000, 0x03800000, 0x03000000,
   0x02800000, 0x02000000, 0x01800000, 0x01000000, 0x00800000, 0x00000000, 0x00000000, 0x00000000
};

const uint32_t spu_ref_frsqest_fraction_lut[64] =
{
   0x350160, 0x34E954, 0x2F993D, 0x2F993D, 0x2AA523, 0x2AA523, 0x26190D, 0x26190D,
   0x21E4F9, 0x21E4F9, 0x1E00E9, 0x1E00E9, 0x1A5CD9, 0x1A5CD9, 0x16F8CB, 0x16F8CB,
   0x13CCC0, 0x13CCC0, 0x10CCB3, 0x10CCB3, 0x0E00AA, 0x0E00AA, 0x0B58A1, 0x0B58A1,
   0x08D498, 0x08D498, 0x067491, 0x067491, 0x043089, 0x043089, 0x020C83, 0x020C83,
   0x7FFDF4, 0x7FD1DE, 0x7859C8, 0x783DBA, 0x71559C, 0x71559C, 0x6AE57C, 0x6AE57C,
   0x64F561, 0x64F561, 0x5F7149, 0x5F7149, 0x5A4D33, 0x5A4D33, 0x55811F, 0x55811F,
   0x51050F, 0x51050F, 0x4CC8FE, 0x4CC8FE, 0x48D0F0, 0x48D0F0, 0x4510E4, 0x4510E4,
   0x4180D7, 0x4180D7, 0x3E24CC, 0x3E24CC, 0x3AF4C3, 0x3AF4C3, 0x37E8BA, 0x37E8BA
};

static const uint32_t ref_frsqest_exponent_lut[256] =
{
   0x7F800000, 0x5E800000, 0x5E800000, 0x5E000000, 0x5E000000, 0x5D800000, 0x5D800000, 0x5D000000,
   0x5D000000, 0x5C800000, 0x5C800000, 0x5C000000, 0x5C000000, 0x5B800000, 0x5B800000, 0x5B000000,
   0x5B000000, 0x5A800000, 0x5A800000, 0x5A000000, 0x5A000000, 0x59800000, 0x59800000, 0x59000000,
   0x59000000, 0x58800000, 0x58800000, 0x58000000, 0x58000000, 0x57800000, 0x57800000, 0x57000000,
   0x57000000, 0x56800000, 0x56800000, 0x56000000, 0x56000000, 0x55800000, 0x55800000, 0x55000000,
   0x55000000, 0x54800000, 0x54800000, 0x54000000, 0x54000000, 0x53800000, 0x53800000, 0x53000000,
   0x53000000, 0x52800000, 0x52800000, 0x52000000, 0x52000000, 0x51800000, 0x51800000, 0x51000000,
   0x51000000, 0x50800000, 0x50800000, 0x50000000, 0x50000000, 0x4F800000, 0x4F800000, 0x4F000000,
   0x4F000000, 0x4E800000, 0x4E800000, 0x4E000000, 0x4E000000, 0x4D800000, 0x4D800000, 0x4D000000,
   0x4D000000, 0x4C800000, 0x4C800000, 0x4C000000, 0x4C000000, 0x4B800000, 0x4B800000, 0x4B000000,
   0x4B000000, 0x4A800000, 0x4A800000, 0x4A000000, 0x4A000000, 0x49800000, 0x49800000, 0x49000000,
   0x49000000, 0x48800000, 0x48800000, 0x48000000, 0x48000000, 0x47800000, 0x47800000, 0x47000000,
   0x47000000, 0x46800000, 0x46800000, 0x46000000, 0x46000000, 0x45800000, 0x45800000, 0x45000000,
   0x45000000, 0x44800000, 0x44800000, 0x44000000, 0x44000000, 0x43800000, 0x43800000, 0x43000000,
   0x43000000, 0x42800000, 0x42800000, 0x42000000, 0x42000000, 0x41800000, 0x41800000, 0x41000000,
   0x41000000, 0x40800000, 0x40800000, 0x40000000, 0x40000000, 0x3F800000, 0x3F800000, 0x3F000000,
   0x3F000000, 0x3E800000, 0x3E800000, 0x3E000000, 0x3E000000, 0x3D800000, 0x3D800000, 0x3D000000,
   0x3D000000, 0x3C800000, 0x3C800000, 0x3C000000, 0x3C000000, 0x3B800000, 0x3B800000, 0x3B000000,
   0x3B000000, 0x3A800000, 0x3A800000, 0x3A000000, 0x3A000000, 0x39800000, 0x39800000, 0x39000000,
   0x39000000, 0x38800000, 0x38800000, 0x38000000, 0x38000000, 0x37800000, 0x37800000, 0x37000000,
   0x37000000, 0x36800000, 0x36800000, 0x36000000, 0x36000000, 0x35800000, 0x35800000, 0x35000000,
   0x35000000, 0x34800000, 0x34800000, 0x34000000, 0x34000000, 0x33800000, 0x33800000, 0x33000000,
   0x33000000, 0x32800000, 0x32800000, 0x32000000, 0x32000000, 0x31800000, 0x31800000, 0x31000000,
   0x31000000, 0x30800000, 0x30800000, 0x30000000, 0x30000000, 0x2F800000, 0x2F800000, 0x2F000000,
   0x2F000000, 0x2E800000, 0x2E800000, 0x2E000000, 0x2E000000, 0x2D800000, 0x2D800000, 0x2D000000,
   0x2D000000, 0x2C800000, 0x2C800000, 0x2C000000, 0x2C000000, 0x2B800000, 0x2B800000, 0x2B000000,
   0x2B000000, 0x2A800000, 0x2A800000, 0x2A000000, 0x2A000000, 0x29800000, 0x29800000, 0x29000000,
   0x29000000, 0x28800000, 0x28800000, 0x28000000, 0x28000000, 0x27800000, 0x27800000, 0x27000000,
   0x27000000, 0x26800000, 0x26800000, 0x26000000, 0x26000000, 0x25800000, 0x25800000, 0x25000000,
   0x25000000, 0x24800000, 0x24800000, 0x24000000, 0x24000000, 0x23800000, 0x23800000, 0x23000000,
   0x23000000, 0x22800000, 0x22800000, 0x22000000, 0x22000000, 0x21800000, 0x21800000, 0x21000000,
   0x21000000, 0x20800000, 0x20800000, 0x20000000, 0x20000000, 0x1F800000, 0x1F800000, 0x1F000000
};


/* One rounding for a multiply and add, as a host with FMA does it (the C
 * library has it; C89's <math.h> does not say so) */
extern float fmaf(float x, float y, float z);

typedef spu_ref_reg_t reg_t;

/* A number of an SPU's as a double, and back: cut off, no larger than the
 * largest, and 0 when too small */
double spu_ref_wide(uint32_t v)
{
   const uint32_t size = v & 0x7FFFFFFFu;
   uint64_t bits = (uint64_t)(v >> 31) << 63;
   double to;
   if (size >= 0x800000u)
      bits |= ((uint64_t)size << 29) + ((uint64_t)(1023 - 127) << 52);
   memcpy(&to, &bits, 8);
   return to;
}

uint32_t spu_ref_narrow(double from)
{
   uint64_t bits, size;
   memcpy(&bits, &from, 8);
   size = bits << 1 >> 1;
   if (size < (uint64_t)(1023 - 126) << 52)
      return 0;
   if (size >= (uint64_t)(1023 + 129) << 52)
      return 0x7FFFFFFFu | (uint32_t)(bits >> 63) << 31;
   return (uint32_t)((size - ((uint64_t)(1023 - 127) << 52)) >> 29) | (uint32_t)(bits >> 63) << 31;
}

/* With exact set: all numbers are numbers, for who has the host round
 * towards 0. 0: not one of those */
static int exact(uint32_t op, uint32_t a, uint32_t b, uint32_t c, uint32_t *to)
{
   const double x = spu_ref_wide(a), y = spu_ref_wide(b), z = spu_ref_wide(c);
   double times   = x * y;
   switch (op)
   {
      case SPU_OP_FA:    *to = spu_ref_narrow(x + y); return 1;
      case SPU_OP_FS:    *to = spu_ref_narrow(x - y); return 1;
      case SPU_OP_FM:    *to = spu_ref_narrow(times); return 1;
      case SPU_OP_FMA:   *to = spu_ref_narrow(times + z); return 1;
      case SPU_OP_FMS:   *to = spu_ref_narrow(times - z); return 1;
      case SPU_OP_FNMS:  *to = spu_ref_narrow(z - times); return 1;
      case SPU_OP_FCGT:  *to = x > y ? 0xffffffffu : 0; return 1;
      case SPU_OP_FCEQ:  *to = x == y ? 0xffffffffu : 0; return 1;
      case SPU_OP_FCMGT: *to = spu_ref_wide(a & 0x7fffffffu) > spu_ref_wide(b & 0x7fffffffu) ? 0xffffffffu : 0; return 1;
      case SPU_OP_FCMEQ: *to = spu_ref_wide(a & 0x7fffffffu) == spu_ref_wide(b & 0x7fffffffu) ? 0xffffffffu : 0; return 1;
      default: return 0;
   }
}

static uint32_t ld32(const uint8_t *p)
{
   return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void st32(uint8_t *p, uint32_t v)
{
   p[0] = (uint8_t)(v >> 24);
   p[1] = (uint8_t)(v >> 16);
   p[2] = (uint8_t)(v >> 8);
   p[3] = (uint8_t)v;
}

uint32_t spu_ref_ls32(const spu_ref_t *spu, uint32_t addr)
{
   return ld32(spu->ls + (addr & (SPU_REF_LS_SIZE - 4)));
}

void spu_ref_set_ls32(spu_ref_t *spu, uint32_t addr, uint32_t value)
{
   st32(spu->ls + (addr & (SPU_REF_LS_SIZE - 4)), value);
}

static void to_bytes(const reg_t *r, uint8_t *b)
{
   int i;
   for (i = 0; i < 4; i++)
      st32(b + i * 4, r->w[i]);
}

static void from_bytes(reg_t *r, const uint8_t *b)
{
   int i;
   for (i = 0; i < 4; i++)
      r->w[i] = ld32(b + i * 4);
}

static void load_q(const spu_ref_t *spu, reg_t *r, uint32_t addr)
{
   from_bytes(r, spu->ls + (addr & 0x3fff0));
}

static void store_q(spu_ref_t *spu, const reg_t *r, uint32_t addr)
{
   to_bytes(r, spu->ls + (addr & 0x3fff0));
}

static float f_of(uint32_t u)
{
   float f;
   memcpy(&f, &u, 4);
   return f;
}

static uint32_t u_of(float f)
{
   uint32_t u;
   memcpy(&u, &f, 4);
   return u;
}

/* Infinity and not-a-number to the largest float of their sign */
static float held(float f)
{
   uint32_t u = u_of(f);
   if ((u & 0x7fffffffu) > 0x7f7fffffu)
      u = (u & 0x80000000u) | 0x7f7fffffu;
   return f_of(u);
}

static int32_t sx(uint32_t v, unsigned bits)
{
   const uint32_t m = (uint32_t)1 << (bits - 1);
   v &= ((uint32_t)1 << bits) - 1;
   return (int32_t)((v ^ m) - m);
}

/* Bytes shifted left by @bits within the 16 (towards byte 0), zeros in */
static void shl_bits(uint8_t *b, unsigned bits)
{
   uint8_t t[16];
   unsigned by = bits / 8, bi = bits % 8, i;
   for (i = 0; i < 16; i++)
   {
      unsigned hi = i + by < 16 ? b[i + by] : 0;
      unsigned lo = i + by + 1 < 16 ? b[i + by + 1] : 0;
      t[i] = (uint8_t)((hi << bi) | (bi ? lo >> (8 - bi) : 0));
   }
   memcpy(b, t, 16);
}

static void shr_bits(uint8_t *b, unsigned bits)
{
   uint8_t t[16];
   unsigned by = bits / 8, bi = bits % 8;
   int i;
   for (i = 0; i < 16; i++)
   {
      unsigned lo = i >= (int)by ? b[i - by] : 0;
      unsigned hi = i >= (int)by + 1 ? b[i - by - 1] : 0;
      t[i] = (uint8_t)((lo >> bi) | (bi ? hi << (8 - bi) : 0));
   }
   memcpy(b, t, 16);
}

static void rotl_bits(uint8_t *b, unsigned bits)
{
   uint8_t t[16];
   unsigned by = (bits / 8) % 16, bi = bits % 8, i;
   for (i = 0; i < 16; i++)
   {
      unsigned hi = b[(i + by) % 16];
      unsigned lo = b[(i + by + 1) % 16];
      t[i] = (uint8_t)((hi << bi) | (bi ? lo >> (8 - bi) : 0));
   }
   memcpy(b, t, 16);
}

/* The control word an insert makes for a shuffle: the identity of the
 * second operand, with @size bytes of the first at @pos */
static void insert_mask(reg_t *rt, uint32_t pos, unsigned size)
{
   uint8_t b[16];
   unsigned i;
   for (i = 0; i < 16; i++)
      b[i] = (uint8_t)(0x10 + i);
   pos &= 16 - size;
   /* A byte is the first operand's byte 3, a halfword its 2 and 3, a word
    * its 0 to 3 and a doubleword its 0 to 7 */
   for (i = 0; i < size; i++)
      b[pos + i] = (uint8_t)((size == 8 ? 0 : 4 - size) + i);
   from_bytes(rt, b);
}

static uint32_t rotl32(uint32_t v, unsigned n)
{
   n &= 31;
   return n ? (v << n) | (v >> (32 - n)) : v;
}

static uint32_t hw_op(int op, uint32_t a, uint32_t b)
{
   a &= 0xffff;
   switch (op)
   {
      case 0: return b & 31 & 16 ? 0 : (a << (b & 15)) & 0xffff;                 /* shl */
      case 1: b &= 15; return b ? ((a << b) | (a >> (16 - b))) & 0xffff : a;     /* rot */
      case 2: b = (0 - b) & 31; return b > 15 ? 0 : a >> b;                      /* rotm */
      default:                                                                  /* rotma */
         b = (0 - b) & 31;
         if (b > 15)
            b = 15;
         return (uint32_t)(sx(a, 16) >> b) & 0xffff;
   }
}

static float cvt_scale(int exp2)
{
   return (float)ldexp(1.0, exp2);
}

int spu_ref_run(spu_ref_t *spu, uint32_t until, uint64_t max_steps)
{
   uint64_t n;

   for (n = 0; n < max_steps; n++)
   {
      const uint32_t pc = spu->pc & 0x3fffc;
      const uint32_t op = ld32(spu->ls + pc);
      const unsigned rt = op & 0x7f, ra = (op >> 7) & 0x7f, rb = (op >> 14) & 0x7f;
      const unsigned rt4 = (op >> 21) & 0x7f, rc = op & 0x7f;
      const int32_t i7 = sx(op >> 14, 7);
      const unsigned i8 = (op >> 14) & 0xff;
      const int32_t i10 = sx(op >> 14, 10);
      const uint32_t i16 = (op >> 7) & 0xffff;
      const int32_t si16 = sx(op >> 7, 16);
      reg_t *const g = spu->gpr;
      reg_t a = g[ra], b = g[rb], t;
      uint8_t ba[16], bb[16], bt[16];
      uint32_t next = (pc + 4) & 0x3fffc;
      uint32_t v;
      int i;

      if (pc == until)
      {
         spu->steps += n;
         return SPU_REF_RETURNED;
      }

      t = g[rt];

#define W4(expr) do { for (i = 0; i < 4; i++) { const uint32_t x = a.w[i], y = b.w[i], z = g[rt].w[i]; (void)x; (void)y; (void)z; t.w[i] = (uint32_t)(expr); } g[rt] = t; } while (0)
#define H8(expr) do { for (i = 0; i < 4; i++) { uint32_t r_ = 0; int k_; for (k_ = 0; k_ < 2; k_++) { const uint32_t x = (a.w[i] >> (16 - 16 * k_)) & 0xffff, y = (b.w[i] >> (16 - 16 * k_)) & 0xffff; (void)x; (void)y; r_ |= ((uint32_t)(expr) & 0xffff) << (16 - 16 * k_); } t.w[i] = r_; } g[rt] = t; } while (0)
#define B16(expr) do { to_bytes(&a, ba); to_bytes(&b, bb); for (i = 0; i < 16; i++) { const uint32_t x = ba[i], y = bb[i]; (void)x; (void)y; bt[i] = (uint8_t)(expr); } from_bytes(&g[rt], bt); } while (0)
#define F4(expr) do { for (i = 0; i < 4; i++) { const float x = f_of(a.w[i]), y = f_of(b.w[i]), z = f_of(g[rc].w[i]); (void)x; (void)y; (void)z; t.w[i] = u_of((float)(expr)); } } while (0)

      if (spu->exact && exact(spu_ref_op[op >> 21], a.w[0], b.w[0], g[rc].w[0], &t.w[0]))
      {
         for (i = 1; i < 4; i++)
            exact(spu_ref_op[op >> 21], a.w[i], b.w[i], g[rc].w[i], &t.w[i]);
         g[op >> 31 && op >> 28 >= 13 ? rt4 : rt] = t;
         spu->pc = next;
         continue;
      }
      switch (spu_ref_op[op >> 21])
      {
         /* Nothing to do here */
         case SPU_OP_NOP: case SPU_OP_LNOP: case SPU_OP_SYNC: case SPU_OP_DSYNC:
         case SPU_OP_HBR: case SPU_OP_HBRA: case SPU_OP_HBRR:
            break;

         case SPU_OP_STOP:
         case SPU_OP_STOPD:
            spu->stop_code = op & 0x3fff;
            spu->steps += n;
            return SPU_REF_STOP;

         /* Channels */
         case SPU_OP_RDCH:
            v = 0;
            if (!spu->rdch || !spu->rdch(spu, ra, &v))
            {
               spu->steps += n;
               return SPU_REF_CHANNEL;
            }
            g[rt].w[0] = v;
            g[rt].w[1] = g[rt].w[2] = g[rt].w[3] = 0;
            break;
         case SPU_OP_WRCH:
            if (!spu->wrch || !spu->wrch(spu, ra, g[rt].w[0]))
            {
               spu->steps += n;
               return SPU_REF_CHANNEL;
            }
            break;

         /* Words */
         case SPU_OP_A:     W4(x + y); break;
         case SPU_OP_SF:    W4(y - x); break;
         case SPU_OP_AI:    W4(x + (uint32_t)i10); break;
         case SPU_OP_SFI:   W4((uint32_t)i10 - x); break;
         case SPU_OP_AND:   W4(x & y); break;
         case SPU_OP_OR:    W4(x | y); break;
         case SPU_OP_XOR:   W4(x ^ y); break;
         case SPU_OP_NOR:   W4(~(x | y)); break;
         case SPU_OP_NAND:  W4(~(x & y)); break;
         case SPU_OP_EQV:   W4(~(x ^ y)); break;
         case SPU_OP_ANDC:  W4(x & ~y); break;
         case SPU_OP_ORC:   W4(x | ~y); break;
         case SPU_OP_ANDI:  W4(x & (uint32_t)i10); break;
         case SPU_OP_ORI:   W4(x | (uint32_t)i10); break;
         case SPU_OP_XORI:  W4(x ^ (uint32_t)i10); break;
         case SPU_OP_CEQ:   W4(x == y ? 0xffffffffu : 0); break;
         case SPU_OP_CGT:   W4((int32_t)x > (int32_t)y ? 0xffffffffu : 0); break;
         case SPU_OP_CLGT:  W4(x > y ? 0xffffffffu : 0); break;
         case SPU_OP_CEQI:  W4(x == (uint32_t)i10 ? 0xffffffffu : 0); break;
         case SPU_OP_CGTI:  W4((int32_t)x > i10 ? 0xffffffffu : 0); break;
         case SPU_OP_CLGTI: W4(x > (uint32_t)i10 ? 0xffffffffu : 0); break;
         case SPU_OP_CG:    W4(((uint64_t)x + y) >> 32); break;
         case SPU_OP_BG:    W4(x > y ? 0 : 1); break;
         case SPU_OP_ADDX:  W4(x + y + (z & 1)); break;
         case SPU_OP_SFX:   W4(y + ~x + (z & 1)); break;
         case SPU_OP_CGX:   W4(((uint64_t)x + y + (z & 1)) >> 32); break;
         case SPU_OP_BGX:   W4(((uint64_t)y + (uint32_t)~x + (z & 1)) >> 32); break;
         case SPU_OP_SHL:   W4((y & 63) > 31 ? 0 : x << (y & 63)); break;
         case SPU_OP_SHLI:  W4(((uint32_t)i7 & 63) > 31 ? 0 : x << ((uint32_t)i7 & 63)); break;
         case SPU_OP_ROT:   W4(rotl32(x, y)); break;
         case SPU_OP_ROTI:  W4(rotl32(x, (uint32_t)i7)); break;
         case SPU_OP_ROTM:  W4(((0 - y) & 63) > 31 ? 0 : x >> ((0 - y) & 63)); break;
         case SPU_OP_ROTMI: W4(((uint32_t)(0 - i7) & 63) > 31 ? 0 : x >> ((uint32_t)(0 - i7) & 63)); break;
         case SPU_OP_ROTMA: W4((uint32_t)((int32_t)x >> (((0 - y) & 63) > 31 ? 31 : (0 - y) & 63))); break;
         case SPU_OP_ROTMAI: W4((uint32_t)((int32_t)x >> (((uint32_t)(0 - i7) & 63) > 31 ? 31 : (uint32_t)(0 - i7) & 63))); break;
         case SPU_OP_CLZ:
            for (i = 0; i < 4; i++)
            {
               uint32_t c = 0, x = a.w[i];
               while (c < 32 && !(x & 0x80000000u))
               {
                  x <<= 1;
                  c++;
               }
               t.w[i] = c;
            }
            g[rt] = t;
            break;
         case SPU_OP_MPY:    W4((uint32_t)(sx(x, 16) * sx(y, 16))); break;
         case SPU_OP_MPYU:   W4((x & 0xffff) * (y & 0xffff)); break;
         case SPU_OP_MPYI:   W4((uint32_t)(sx(x, 16) * i10)); break;
         case SPU_OP_MPYUI:  W4((x & 0xffff) * ((uint32_t)i10 & 0xffff)); break;
         case SPU_OP_MPYH:   W4(((x >> 16) * (y & 0xffff)) << 16); break;
         case SPU_OP_MPYS:   W4((uint32_t)((sx(x, 16) * sx(y, 16)) >> 16)); break;
         case SPU_OP_MPYHH:  W4((uint32_t)(sx(x >> 16, 16) * sx(y >> 16, 16))); break;
         case SPU_OP_MPYHHU: W4((x >> 16) * (y >> 16)); break;
         case SPU_OP_MPYHHA: W4(z + (uint32_t)(sx(x >> 16, 16) * sx(y >> 16, 16))); break;
         case SPU_OP_MPYHHAU: W4(z + (x >> 16) * (y >> 16)); break;
         case SPU_OP_XSHW:   W4((uint32_t)sx(x, 16)); break;
         case SPU_OP_XSWD:
            t.w[0] = a.w[1] & 0x80000000u ? 0xffffffffu : 0;
            t.w[1] = a.w[1];
            t.w[2] = a.w[3] & 0x80000000u ? 0xffffffffu : 0;
            t.w[3] = a.w[3];
            g[rt] = t;
            break;

         /* Halfwords */
         case SPU_OP_AH:     H8(x + y); break;
         case SPU_OP_SFH:    H8(y - x); break;
         case SPU_OP_AHI:    H8(x + (uint32_t)i10); break;
         case SPU_OP_SFHI:   H8((uint32_t)i10 - x); break;
         case SPU_OP_ANDHI:  H8(x & (uint32_t)i10); break;
         case SPU_OP_ORHI:   H8(x | (uint32_t)i10); break;
         case SPU_OP_XORHI:  H8(x ^ (uint32_t)i10); break;
         case SPU_OP_CEQH:   H8(x == y ? 0xffff : 0); break;
         case SPU_OP_CGTH:   H8(sx(x, 16) > sx(y, 16) ? 0xffff : 0); break;
         case SPU_OP_CLGTH:  H8(x > y ? 0xffff : 0); break;
         case SPU_OP_CEQHI:  H8(x == ((uint32_t)i10 & 0xffff) ? 0xffff : 0); break;
         case SPU_OP_CGTHI:  H8(sx(x, 16) > i10 ? 0xffff : 0); break;
         case SPU_OP_CLGTHI: H8(x > ((uint32_t)i10 & 0xffff) ? 0xffff : 0); break;
         case SPU_OP_SHLH:   H8(hw_op(0, x, y)); break;
         case SPU_OP_SHLHI:  H8(hw_op(0, x, (uint32_t)i7)); break;
         case SPU_OP_ROTH:   H8(hw_op(1, x, y)); break;
         case SPU_OP_ROTHI:  H8(hw_op(1, x, (uint32_t)i7)); break;
         case SPU_OP_ROTHM:  H8(hw_op(2, x, y)); break;
         case SPU_OP_ROTHMI: H8(hw_op(2, x, (uint32_t)i7)); break;
         case SPU_OP_ROTMAH: H8(hw_op(3, x, y)); break;
         case SPU_OP_ROTMAHI: H8(hw_op(3, x, (uint32_t)i7)); break;
         case SPU_OP_XSBH:   H8((uint32_t)sx(x, 8)); break;

         /* Bytes */
         case SPU_OP_ANDBI:  B16(x & (uint32_t)i10); break;
         case SPU_OP_ORBI:   B16(x | (uint32_t)i10); break;
         case SPU_OP_XORBI:  B16(x ^ (uint32_t)i10); break;
         case SPU_OP_CEQB:   B16(x == y ? 0xff : 0); break;
         case SPU_OP_CGTB:   B16(sx(x, 8) > sx(y, 8) ? 0xff : 0); break;
         case SPU_OP_CLGTB:  B16(x > y ? 0xff : 0); break;
         case SPU_OP_CEQBI:  B16(x == ((uint32_t)i10 & 0xff) ? 0xff : 0); break;
         case SPU_OP_CGTBI:  B16(sx(x, 8) > sx((uint32_t)i10, 8) ? 0xff : 0); break;
         case SPU_OP_CLGTBI: B16(x > ((uint32_t)i10 & 0xff) ? 0xff : 0); break;
         case SPU_OP_AVGB:   B16((x + y + 1) >> 1); break;
         case SPU_OP_ABSDB:  B16(x > y ? x - y : y - x); break;
         case SPU_OP_CNTB:
            to_bytes(&a, ba);
            for (i = 0; i < 16; i++)
            {
               unsigned c = 0, x = ba[i];
               for (; x; x >>= 1)
                  c += x & 1;
               bt[i] = (uint8_t)c;
            }
            from_bytes(&g[rt], bt);
            break;
         case SPU_OP_SUMB:
            to_bytes(&a, ba);
            to_bytes(&b, bb);
            for (i = 0; i < 4; i++)
               t.w[i] = ((uint32_t)(bb[i * 4] + bb[i * 4 + 1] + bb[i * 4 + 2] + bb[i * 4 + 3]) << 16)
                      | (uint32_t)(ba[i * 4] + ba[i * 4 + 1] + ba[i * 4 + 2] + ba[i * 4 + 3]);
            g[rt] = t;
            break;

         /* Constants and masks */
         case SPU_OP_IL:    for (i = 0; i < 4; i++) g[rt].w[i] = (uint32_t)si16; break;
         case SPU_OP_ILH:   for (i = 0; i < 4; i++) g[rt].w[i] = (i16 << 16) | i16; break;
         case SPU_OP_ILHU:  for (i = 0; i < 4; i++) g[rt].w[i] = i16 << 16; break;
         case SPU_OP_IOHL:  for (i = 0; i < 4; i++) g[rt].w[i] |= i16; break;
         case SPU_OP_ILA:   for (i = 0; i < 4; i++) g[rt].w[i] = (op >> 7) & 0x3ffff; break;
         case SPU_OP_FSMBI:
            for (i = 0; i < 16; i++)
               bt[i] = (uint8_t)(i16 & (0x8000u >> i) ? 0xff : 0);
            from_bytes(&g[rt], bt);
            break;
         case SPU_OP_FSMB:
            for (i = 0; i < 16; i++)
               bt[i] = (uint8_t)(a.w[0] & (0x8000u >> i) ? 0xff : 0);
            from_bytes(&g[rt], bt);
            break;
         case SPU_OP_FSMH:
            for (i = 0; i < 4; i++)
               t.w[i] = (a.w[0] & (0x80u >> (i * 2)) ? 0xffff0000u : 0) | (a.w[0] & (0x40u >> (i * 2)) ? 0xffffu : 0);
            g[rt] = t;
            break;
         case SPU_OP_FSM:
            for (i = 0; i < 4; i++)
               t.w[i] = a.w[0] & (8u >> i) ? 0xffffffffu : 0;
            g[rt] = t;
            break;
         case SPU_OP_GB:
            v = ((a.w[0] & 1) << 3) | ((a.w[1] & 1) << 2) | ((a.w[2] & 1) << 1) | (a.w[3] & 1);
            g[rt].w[0] = v;
            g[rt].w[1] = g[rt].w[2] = g[rt].w[3] = 0;
            break;
         case SPU_OP_GBH:
            v = 0;
            for (i = 0; i < 4; i++)
               v = (v << 2) | ((a.w[i] >> 15) & 2) | (a.w[i] & 1);
            g[rt].w[0] = v;
            g[rt].w[1] = g[rt].w[2] = g[rt].w[3] = 0;
            break;
         case SPU_OP_GBB:
            to_bytes(&a, ba);
            v = 0;
            for (i = 0; i < 16; i++)
               v = (v << 1) | (ba[i] & 1);
            g[rt].w[0] = v;
            g[rt].w[1] = g[rt].w[2] = g[rt].w[3] = 0;
            break;
         case SPU_OP_ORX:
            g[rt].w[0] = a.w[0] | a.w[1] | a.w[2] | a.w[3];
            g[rt].w[1] = g[rt].w[2] = g[rt].w[3] = 0;
            break;
         case SPU_OP_CBD: insert_mask(&g[rt], a.w[0] + (uint32_t)i7, 1); break;
         case SPU_OP_CHD: insert_mask(&g[rt], a.w[0] + (uint32_t)i7, 2); break;
         case SPU_OP_CWD: insert_mask(&g[rt], a.w[0] + (uint32_t)i7, 4); break;
         case SPU_OP_CDD: insert_mask(&g[rt], a.w[0] + (uint32_t)i7, 8); break;
         case SPU_OP_CBX: insert_mask(&g[rt], a.w[0] + b.w[0], 1); break;
         case SPU_OP_CHX: insert_mask(&g[rt], a.w[0] + b.w[0], 2); break;
         case SPU_OP_CWX: insert_mask(&g[rt], a.w[0] + b.w[0], 4); break;
         case SPU_OP_CDX: insert_mask(&g[rt], a.w[0] + b.w[0], 8); break;

         /* The whole register */
         case SPU_OP_SHLQBI:   to_bytes(&a, bt); shl_bits(bt, b.w[0] & 7); from_bytes(&g[rt], bt); break;
         case SPU_OP_SHLQBII:  to_bytes(&a, bt); shl_bits(bt, (uint32_t)i7 & 7); from_bytes(&g[rt], bt); break;
         case SPU_OP_SHLQBY:   to_bytes(&a, bt); shl_bits(bt, (b.w[0] & 31) * 8); from_bytes(&g[rt], bt); break;
         case SPU_OP_SHLQBYI:  to_bytes(&a, bt); shl_bits(bt, ((uint32_t)i7 & 31) * 8); from_bytes(&g[rt], bt); break;
         case SPU_OP_SHLQBYBI: to_bytes(&a, bt); shl_bits(bt, ((b.w[0] >> 3) & 31) * 8); from_bytes(&g[rt], bt); break;
         case SPU_OP_ROTQBI:   to_bytes(&a, bt); rotl_bits(bt, b.w[0] & 7); from_bytes(&g[rt], bt); break;
         case SPU_OP_ROTQBII:  to_bytes(&a, bt); rotl_bits(bt, (uint32_t)i7 & 7); from_bytes(&g[rt], bt); break;
         case SPU_OP_ROTQBY:   to_bytes(&a, bt); rotl_bits(bt, (b.w[0] & 15) * 8); from_bytes(&g[rt], bt); break;
         case SPU_OP_ROTQBYI:  to_bytes(&a, bt); rotl_bits(bt, ((uint32_t)i7 & 15) * 8); from_bytes(&g[rt], bt); break;
         case SPU_OP_ROTQBYBI: to_bytes(&a, bt); rotl_bits(bt, ((b.w[0] >> 3) & 15) * 8); from_bytes(&g[rt], bt); break;
         case SPU_OP_ROTQMBI:  to_bytes(&a, bt); shr_bits(bt, (0 - b.w[0]) & 7); from_bytes(&g[rt], bt); break;
         case SPU_OP_ROTQMBII: to_bytes(&a, bt); shr_bits(bt, (uint32_t)(0 - i7) & 7); from_bytes(&g[rt], bt); break;
         case SPU_OP_ROTQMBY:  to_bytes(&a, bt); shr_bits(bt, ((0 - b.w[0]) & 31) * 8); from_bytes(&g[rt], bt); break;
         case SPU_OP_ROTQMBYI: to_bytes(&a, bt); shr_bits(bt, ((uint32_t)(0 - i7) & 31) * 8); from_bytes(&g[rt], bt); break;
         case SPU_OP_ROTQMBYBI: to_bytes(&a, bt); shr_bits(bt, ((0 - (b.w[0] >> 3)) & 31) * 8); from_bytes(&g[rt], bt); break;

         /* Three registers in, one out: the target is elsewhere in the word */
         case SPU_OP_SELB:
            for (i = 0; i < 4; i++)
               t.w[i] = (b.w[i] & g[rc].w[i]) | (a.w[i] & ~g[rc].w[i]);
            g[rt4] = t;
            break;
         case SPU_OP_SHUFB:
         {
            uint8_t bc[16];
            to_bytes(&a, ba);
            to_bytes(&b, bb);
            to_bytes(&g[rc], bc);
            for (i = 0; i < 16; i++)
            {
               const unsigned c = bc[i];
               if ((c & 0xc0) == 0x80)
                  bt[i] = 0x00;
               else if ((c & 0xe0) == 0xc0)
                  bt[i] = 0xff;
               else if ((c & 0xe0) == 0xe0)
                  bt[i] = 0x80;
               else
                  bt[i] = c & 0x10 ? bb[c & 15] : ba[c & 15];
            }
            from_bytes(&g[rt4], bt);
            break;
         }
         case SPU_OP_MPYA:
            for (i = 0; i < 4; i++)
               t.w[i] = (uint32_t)(sx(a.w[i], 16) * sx(b.w[i], 16)) + g[rc].w[i];
            g[rt4] = t;
            break;
         /* As the core's compiled SPU code has them at its usual float
          * setting ("approximate", SPULLVMRecompiler.cpp): a product with
          * a zero in it is zero whatever the other is, and FMS and FNMS
          * hold the two they multiply to the largest float - the SPU has
          * no infinity or not-a-number, and games use all-ones masks as
          * numbers */
         case SPU_OP_FMA:  F4(x == 0.0f || y == 0.0f ? z : fmaf(x, y, z)); g[rt4] = t; break;
         case SPU_OP_FMS:  F4(fmaf(held(x), held(y), -z)); g[rt4] = t; break;
         case SPU_OP_FNMS: F4(fmaf(-held(x), held(y), z)); g[rt4] = t; break;

         /* Single precision */
         case SPU_OP_FA: F4(x + y); g[rt] = t; break;
         case SPU_OP_FS: F4(x - held(y)); g[rt] = t; break;
         case SPU_OP_FM: F4(x == 0.0f || y == 0.0f ? 0.0f : x * y); g[rt] = t; break;
         case SPU_OP_FCGT:  for (i = 0; i < 4; i++) t.w[i] = f_of(a.w[i]) > f_of(b.w[i]) ? 0xffffffffu : 0; g[rt] = t; break;
         case SPU_OP_FCEQ:  for (i = 0; i < 4; i++) t.w[i] = f_of(a.w[i]) == f_of(b.w[i]) ? 0xffffffffu : 0; g[rt] = t; break;
         case SPU_OP_FCMGT: for (i = 0; i < 4; i++) t.w[i] = f_of(a.w[i] & 0x7fffffffu) > f_of(b.w[i] & 0x7fffffffu) ? 0xffffffffu : 0; g[rt] = t; break;
         case SPU_OP_FCMEQ: for (i = 0; i < 4; i++) t.w[i] = f_of(a.w[i] & 0x7fffffffu) == f_of(b.w[i] & 0x7fffffffu) ? 0xffffffffu : 0; g[rt] = t; break;
         case SPU_OP_FREST:
            for (i = 0; i < 4; i++)
               t.w[i] = spu_ref_frest_fraction_lut[(a.w[i] >> 18) & 0x1f] | ref_frest_exponent_lut[(a.w[i] >> 23) & 0xff] | (a.w[i] & 0x80000000u);
            g[rt] = t;
            break;
         case SPU_OP_FRSQEST:
            for (i = 0; i < 4; i++)
               t.w[i] = spu_ref_frsqest_fraction_lut[(a.w[i] >> 18) & 0x3f] | ref_frsqest_exponent_lut[(a.w[i] >> 23) & 0xff];
            g[rt] = t;
            break;
         case SPU_OP_FI:
            /* As the core's compiled SPU code has it (SPULLVMRecompiler.cpp):
             * in whole numbers, the fraction cut off and not rounded, and
             * the exponent a step down where the product is the greater */
            for (i = 0; i < 4; i++)
            {
               const uint32_t base  = (b.w[i] & 0x007ffc00u) << 9;
               const uint32_t ymul  = (b.w[i] & 0x3ff) * (a.w[i] & 0x7ffff);
               const int      under = ymul > base;
               const uint32_t bnew  = (base - ymul) >> (under ? 8 : 9);
               uint32_t       expo  = (b.w[i] & 0xff800000u) - (under ? 0x00800000u : 0);
               if ((expo & 0x7fffffffu) > 0x7f7fffffu)
                  expo = (expo & 0x80000000u) | 0x7f7fffffu;
               t.w[i] = expo | (bnew & 0x007fffffu);
            }
            g[rt] = t;
            break;
         case SPU_OP_CSFLT:
            for (i = 0; i < 4; i++)
               t.w[i] = u_of((float)(int32_t)a.w[i] * cvt_scale((int)i8 - 155));
            g[rt] = t;
            break;
         case SPU_OP_CUFLT:
            for (i = 0; i < 4; i++)
               t.w[i] = u_of(((float)(int32_t)(a.w[i] & 0x7fffffffu) + (a.w[i] & 0x80000000u ? 2147483648.0f : 0.0f)) * cvt_scale((int)i8 - 155));
            g[rt] = t;
            break;
         case SPU_OP_CFLTS:
            for (i = 0; i < 4; i++)
            {
               const float s = f_of(a.w[i]) * cvt_scale(173 - (int)i8);
               if (s >= 2147483648.0f)
                  t.w[i] = 0x7fffffffu;
               else if (s < -2147483648.0f || s != s)
                  t.w[i] = 0x80000000u;
               else
                  t.w[i] = (uint32_t)(int32_t)s;
            }
            g[rt] = t;
            break;
         case SPU_OP_CFLTU:
            for (i = 0; i < 4; i++)
            {
               const float s = f_of(a.w[i]) * cvt_scale(173 - (int)i8);
               if (s >= 4294967296.0f)
                  t.w[i] = 0xffffffffu;
               else if (!(s > 0.0f))
                  t.w[i] = 0;
               else
                  t.w[i] = (uint32_t)s;
            }
            g[rt] = t;
            break;

         /* Local storage */
         case SPU_OP_LQD:  load_q(spu, &g[rt], a.w[0] + ((uint32_t)i10 << 4)); break;
         case SPU_OP_LQX:  load_q(spu, &g[rt], a.w[0] + b.w[0]); break;
         case SPU_OP_LQA:  load_q(spu, &g[rt], (uint32_t)si16 << 2); break;
         case SPU_OP_LQR:  load_q(spu, &g[rt], pc + ((uint32_t)si16 << 2)); break;
         case SPU_OP_STQD: store_q(spu, &g[rt], a.w[0] + ((uint32_t)i10 << 4)); break;
         case SPU_OP_STQX: store_q(spu, &g[rt], a.w[0] + b.w[0]); break;
         case SPU_OP_STQA: store_q(spu, &g[rt], (uint32_t)si16 << 2); break;
         case SPU_OP_STQR: store_q(spu, &g[rt], pc + ((uint32_t)si16 << 2)); break;

         /* Branches */
         case SPU_OP_BR:    next = pc + ((uint32_t)si16 << 2); break;
         case SPU_OP_BRA:   next = (uint32_t)si16 << 2; break;
         case SPU_OP_BRSL:
            g[rt].w[0] = (pc + 4) & 0x3fffc;
            g[rt].w[1] = g[rt].w[2] = g[rt].w[3] = 0;
            next = pc + ((uint32_t)si16 << 2);
            break;
         case SPU_OP_BRASL:
            g[rt].w[0] = (pc + 4) & 0x3fffc;
            g[rt].w[1] = g[rt].w[2] = g[rt].w[3] = 0;
            next = (uint32_t)si16 << 2;
            break;
         case SPU_OP_BI:    next = a.w[0]; break;
         case SPU_OP_BISL:
            next = a.w[0];
            g[rt].w[0] = (pc + 4) & 0x3fffc;
            g[rt].w[1] = g[rt].w[2] = g[rt].w[3] = 0;
            break;
         case SPU_OP_BRZ:   if (t.w[0] == 0) next = pc + ((uint32_t)si16 << 2); break;
         case SPU_OP_BRNZ:  if (t.w[0] != 0) next = pc + ((uint32_t)si16 << 2); break;
         case SPU_OP_BRHZ:  if ((t.w[0] & 0xffff) == 0) next = pc + ((uint32_t)si16 << 2); break;
         case SPU_OP_BRHNZ: if ((t.w[0] & 0xffff) != 0) next = pc + ((uint32_t)si16 << 2); break;
         case SPU_OP_BIZ:   if (t.w[0] == 0) next = a.w[0]; break;
         case SPU_OP_BINZ:  if (t.w[0] != 0) next = a.w[0]; break;
         case SPU_OP_BIHZ:  if ((t.w[0] & 0xffff) == 0) next = a.w[0]; break;
         case SPU_OP_BIHNZ: if ((t.w[0] & 0xffff) != 0) next = a.w[0]; break;

         /* Halts: the condition of an assertion */
#define HALT_IF(cond) if (cond) { spu->steps += n; return SPU_REF_HALT; } break
         case SPU_OP_HEQ:   HALT_IF(a.w[0] == b.w[0]);
         case SPU_OP_HGT:   HALT_IF((int32_t)a.w[0] > (int32_t)b.w[0]);
         case SPU_OP_HLGT:  HALT_IF(a.w[0] > b.w[0]);
         case SPU_OP_HEQI:  HALT_IF(a.w[0] == (uint32_t)i10);
         case SPU_OP_HGTI:  HALT_IF((int32_t)a.w[0] > i10);
         case SPU_OP_HLGTI: HALT_IF(a.w[0] > (uint32_t)i10);

         default:
            spu->steps += n;
            return SPU_REF_BAD;
      }

      spu->pc = next & 0x3fffc;
   }

   spu->steps += n;
   return SPU_REF_STEPS;
}
