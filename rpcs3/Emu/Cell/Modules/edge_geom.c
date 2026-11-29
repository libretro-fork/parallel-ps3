/* The EDGE geometry SPURS job, for the host (edge_geom.h). C89. */

#include "edge_geom.h"

#include <string.h>

/* One rounding for a multiply and add, as the SPU has it and as the
 * core's compiled SPU code has it on a host with FMA. Built as it is,
 * the C library's fmaf (on x86 without FMA in the build, a function done
 * in software: slow); built by edge_geom_fma.c, the host's FMA
 * instruction, inline */
#ifdef EDGE_GEOM_FMA_BUILD
#include <immintrin.h>
static float host_fma(float a, float b, float c)
{
   return _mm_cvtss_f32(_mm_fmadd_ss(_mm_set_ss(a), _mm_set_ss(b), _mm_set_ss(c)));
}
#else
extern float fmaf(float x, float y, float z);
#define host_fma fmaf
#endif

const edge_geom_build_t edge_geom_build_dark_souls =
{
   "Dark Souls (BLES01765)",
   0x16dc780, 0xac60,
   0x00e0, 0x010c,
   0x7388,
   0x8060,
   0x69f0,
   0x45e0,
   0x49c0,
   0x4c7c,
   0x5c08,
   0x7ff8,
   0x1f28,
   2400,
   0x5410
};

static uint32_t be32(const uint8_t *p)
{
   return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static float be_float(const uint8_t *p)
{
   const uint32_t u = be32(p);
   float f;
   memcpy(&f, &u, 4);
   return f;
}

static float float_of(uint32_t u)
{
   float f;
   memcpy(&f, &u, 4);
   return f;
}

static uint32_t bits_of(float f)
{
   uint32_t u;
   memcpy(&u, &f, 4);
   return u;
}

/* The SPU's float arithmetic as the core's compiled SPU code does it at
 * its usual setting (SPULLVMRecompiler.cpp, "approximate"), which is what
 * the job runs on: a product with a zero in it is zero whatever the
 * other number is (job_fm) or leaves the addend as it was (job_fma), and
 * a multiply-subtract first holds infinity and not-a-number to the
 * largest float of their sign (job_fnms). For ordinary numbers these are
 * the plain operations, each rounding once. */
static float job_fm(float a, float b)
{
   return a == 0.0f || b == 0.0f ? 0.0f : a * b;
}

static float job_fma(float a, float b, float c)
{
   return a == 0.0f || b == 0.0f ? c : host_fma(a, b, c);
}

static float job_held(float f)
{
   uint32_t u = bits_of(f);
   if ((u & 0x7fffffffu) > 0x7f7fffffu)
      u = (u & 0x80000000u) | 0x7f7fffffu;
   return float_of(u);
}

static float job_fs(float a, float b)
{
   return a - job_held(b);
}

static float job_fnms(float a, float b, float c)
{
   return host_fma(-job_held(a), job_held(b), c);
}

size_t edge_geom_table_cells(unsigned num_vertexes)
{
   return (size_t)((num_vertexes + 7) & ~7u) * 4;
}

int edge_geom_begin(edge_geom_t *g, const uint8_t *config, edge_geom_cell_t *storage)
{
   unsigned i;

   memset(g, 0, sizeof(*g));
   memcpy(g->config, config, 16);
   g->num_tables   = config[0] & 15;
   g->num_vertexes = ((unsigned)config[8] << 8) | config[9];

   for (i = 0; i < g->num_tables; i++)
      g->tables[i] = storage + i * edge_geom_table_cells(g->num_vertexes);

   return 1;
}

/* The first free table, marked as taken for @use: NULL when none is */
static edge_geom_cell_t *take_table(edge_geom_t *g, unsigned use)
{
   unsigned i;

   for (i = 0; i < EDGE_GEOM_TABLES; i++)
   {
      if (g->table_use[i] == EDGE_GEOM_TABLE_FREE)
      {
         if (!g->tables[i])
            return NULL;
         g->table_use[i] = (uint8_t)use;
         return g->tables[i];
      }
   }

   return NULL;
}

/* The packed layout (format 0xFE). A 48-byte header: a scale and an offset
 * (four floats each), where the bone numbers are and where the weights are
 * (two words, from the header's start), how many bits a bone number has
 * and how many bones a vertex has (two bytes). Then 6 bytes a vertex:
 * three unsigned halfwords, each times the scale plus the offset. The
 * bone numbers are a stream of bits, the first bit the highest; the
 * weights are a byte each for all of a vertex's bones but the last, whose
 * weight is what is left of 255. The job does this 4, 8 or 16 vertexes at
 * a time and writes that far; what is written here ends with the table. */
static int ds_packed_input(edge_geom_t *g, const uint8_t *in)
{
   const float weight_scale = float_of(0x3b808080u); /* not quite 1 / 255: the job's constant */
   const unsigned flavour = g->config[6] & 15;
   const unsigned bits = in[0x28], bones_each = in[0x29];
   const unsigned capacity = (g->num_vertexes + 7) & ~7u;
   const uint8_t *src;
   edge_geom_cell_t *pos, *bones, *weights;
   float scale[4], bias[4];
   unsigned count, v, k;

   if (g->num_tables < 3)
      return 0;
   if (flavour >= 1 && flavour <= 3 && (bones_each < 2 || bones_each > 4))
      return 0; /* the job stops itself here */
   if (flavour && (bits > 8 || bones_each > 4))
      return 0;

   for (k = 0; k < 4; k++)
   {
      scale[k] = be_float(in + k * 4);
      bias[k]  = be_float(in + 16 + k * 4);
   }

   /* Whatever the tables held, the first three are these now */
   g->table_use[0] = EDGE_GEOM_TABLE_POSITIONS;
   g->table_use[1] = EDGE_GEOM_TABLE_SKIN_A;
   g->table_use[2] = EDGE_GEOM_TABLE_SKIN_B;
   g->positions = pos     = g->tables[0];
   g->skin_a    = bones   = g->tables[1];
   g->skin_b    = weights = g->tables[2];

   for (v = 0, src = in + 0x30; v < capacity; v++, src += 6)
   {
      for (k = 0; k < 3; k++)
         pos[v * 4 + k].f = job_fma((float)(((unsigned)src[k * 2] << 8) | src[k * 2 + 1]), scale[k], bias[k]);
      pos[v * 4 + 3].f = job_fma(0.0f, scale[3], bias[3]);
   }

   if (!flavour || flavour > 6)
      return 1;

   /* Bone numbers */
   src = in + be32(in + 0x20);

   if (!bits)
   {
      count = (g->num_vertexes + 15) & ~15u;
      if (count > capacity)
         count = capacity;
      memset(bones, 0, (size_t)count * 4 * sizeof(*bones));
   }
   else
   {
      const uint32_t mask = ((uint32_t)1 << bits) - 1;
      uint32_t at = 0;

      count = (g->num_vertexes + 3) & ~3u;

      for (v = 0; v < count; v++)
      {
         for (k = 0; k < 4; k++)
         {
            uint32_t value = 0;

            if (k < bones_each)
            {
               /* @bits bits from bit @at of the stream */
               const uint32_t window = ((uint32_t)src[at >> 3] << 16) | ((uint32_t)src[(at >> 3) + 1] << 8) | src[(at >> 3) + 2];
               value = (window >> (24 - (at & 7) - bits)) & mask;
               at += bits;
            }

            bones[v * 4 + k].u = value;
         }
      }
   }

   if (flavour > 3)
      return 1;

   /* Weights */
   src = in + be32(in + 0x24);

   if (bones_each == 2)
   {
      count = (g->num_vertexes + 15) & ~15u;
      if (count > capacity)
         count = capacity;

      for (v = 0; v < count; v++)
      {
         weights[v * 4 + 0].f = (float)src[v] * weight_scale;
         weights[v * 4 + 1].f = (float)(255u - src[v]) * weight_scale;
         weights[v * 4 + 2].u = 0;
         weights[v * 4 + 3].u = 0;
      }
   }
   else if (bones_each == 3)
   {
      /* Two vertexes to a word: what is left of 255 for both is one
       * subtraction, and a first vertex whose two weights are more than
       * 255 borrows from the second's */
      for (v = 0; v < capacity; v += 2, src += 4)
      {
         const uint32_t sums = ((uint32_t)(src[0] + src[1]) << 16) | (uint32_t)(src[2] + src[3]);
         const uint32_t left = 0x00ff00ffu - sums;

         weights[v * 4 + 0].f = (float)src[0] * weight_scale;
         weights[v * 4 + 1].f = (float)src[1] * weight_scale;
         weights[v * 4 + 2].f = (float)(left >> 16) * weight_scale;
         weights[v * 4 + 3].u = 0;
         weights[v * 4 + 4].f = (float)src[2] * weight_scale;
         weights[v * 4 + 5].f = (float)src[3] * weight_scale;
         weights[v * 4 + 6].f = (float)(left & 255) * weight_scale;
         weights[v * 4 + 7].u = 0;
      }
   }
   else
   {
      count = (g->num_vertexes + 15) & ~15u;
      if (count > capacity)
         count = capacity;

      for (v = 0; v < count; v++, src += 3)
      {
         /* The three bytes summed in the middle of a word, as the job
          * does it: their sum is right when it is no more than 255 */
         const uint32_t word = ((uint32_t)src[0] << 24) | ((uint32_t)src[1] << 16) | ((uint32_t)src[2] << 8);
         const uint32_t high = (uint32_t)((int32_t)(int16_t)(uint16_t)((unsigned)src[2] << 8) * 256);
         const uint32_t left = ~(word + high + (word >> 8));

         weights[v * 4 + 0].f = (float)src[0] * weight_scale;
         weights[v * 4 + 1].f = (float)src[1] * weight_scale;
         weights[v * 4 + 2].f = (float)src[2] * weight_scale;
         weights[v * 4 + 3].f = (float)((left >> 16) & 255) * weight_scale;
      }
   }

   return 1;
}

int edge_geom_ds_vertex_input(edge_geom_t *g, const uint8_t *in)
{
   /* (2 x + 1) / 65535 for a signed halfword x, as the job's two constants */
   const float weight_scale = float_of(0x38000080u);
   const float weight_bias  = float_of(0x37800080u);
   const unsigned flavour = g->config[6] & 15;
   edge_geom_cell_t *pos, *bones = NULL, *weights = NULL;
   unsigned stride, count, v, k;

   if (g->config[2] == 0xfe)
      return ds_packed_input(g, in);
   if (flavour > 6)
      return 0;

   if (flavour == 0)
   {
      stride = 12;
      count  = (g->num_vertexes + 3) & ~3u;
   }
   else
   {
      stride = flavour <= 3 ? 24 : 16;
      count  = (g->num_vertexes + 1) & ~1u;
   }

   if (!(pos = take_table(g, EDGE_GEOM_TABLE_POSITIONS)))
      return 0;
   g->positions = pos;

   if (flavour)
   {
      if (!(bones = take_table(g, EDGE_GEOM_TABLE_SKIN_A)))
         return 0;
      g->skin_a = bones;
   }

   if (flavour >= 1 && flavour <= 3)
   {
      if (!(weights = take_table(g, EDGE_GEOM_TABLE_SKIN_B)))
         return 0;
      g->skin_b = weights;
   }

   for (v = 0; v < count; v++, in += stride)
   {
      pos[v * 4 + 0].f = be_float(in);
      pos[v * 4 + 1].f = be_float(in + 4);
      pos[v * 4 + 2].f = be_float(in + 8);
      pos[v * 4 + 3].f = 1.0f;

      if (bones)
      {
         for (k = 0; k < 4; k++)
            bones[v * 4 + k].u = in[12 + k];
      }

      if (weights)
      {
         for (k = 0; k < 4; k++)
         {
            const int x = (int)(((unsigned)in[16 + k * 2] << 8) | in[17 + k * 2]);
            weights[v * 4 + k].f = job_fma((float)(x >= 0x8000 ? x - 0x10000 : x), weight_scale, weight_bias);
         }
      }
   }

   return 1;
}

/* A matrix in the job's own form: q0 = (m00, m11, m22, tx), q1 = (m01,
 * m12, m20, ty), q2 = (m02, m10, m21, tz), for x' = m00 x + m01 y + m02 z
 * + tx and so on */
static void matrix_from_rows(float *q, const uint8_t *rows)
{
   q[0]  = be_float(rows + 0);   /* m00 */
   q[1]  = be_float(rows + 20);  /* m11 */
   q[2]  = be_float(rows + 40);  /* m22 */
   q[3]  = be_float(rows + 12);  /* tx */
   q[4]  = be_float(rows + 4);   /* m01 */
   q[5]  = be_float(rows + 24);  /* m12 */
   q[6]  = be_float(rows + 32);  /* m20 */
   q[7]  = be_float(rows + 28);  /* ty */
   q[8]  = be_float(rows + 8);   /* m02 */
   q[9]  = be_float(rows + 16);  /* m10 */
   q[10] = be_float(rows + 36);  /* m21 */
   q[11] = be_float(rows + 44);  /* tz */
}

static void matrix_as_is(float *q, const uint8_t *raw)
{
   unsigned k;
   for (k = 0; k < 12; k++)
      q[k] = be_float(raw + k * 4);
}

#ifdef EDGE_GEOM_FMA_BUILD
/* The job's multiply-add and multiply four lanes at a time (job_fma,
 * job_fm): a lane with a zero to multiply keeps the addend, or is +0 */
static __m128 vjob_fma(__m128 a, __m128 b, __m128 c)
{
   const __m128 zero = _mm_setzero_ps();
   const __m128 keep = _mm_or_ps(_mm_cmpeq_ps(a, zero), _mm_cmpeq_ps(b, zero));
   return _mm_blendv_ps(_mm_fmadd_ps(a, b, c), c, keep);
}

static __m128 vjob_fm(__m128 a, __m128 b)
{
   const __m128 zero = _mm_setzero_ps();
   const __m128 keep = _mm_or_ps(_mm_cmpeq_ps(a, zero), _mm_cmpeq_ps(b, zero));
   return _mm_andnot_ps(keep, _mm_mul_ps(a, b));
}

/* skin_position, a vertex in one register as the SPU does it: the three
 * multiply-adds of x', y' and z' (and the w lane's) side by side, the
 * position's lanes turned for each */
static void skin_position_v(edge_geom_cell_t *p, __m128 q0, __m128 q1, __m128 q2)
{
   const __m128 zero = _mm_setzero_ps();
   const __m128 pos  = _mm_loadu_ps(&p[0].f);
   const __m128 c0   = _mm_blend_ps(q0, _mm_set1_ps(1.0f), 8);
   const __m128 c1   = _mm_blend_ps(q1, zero, 8);
   const __m128 c2   = _mm_blend_ps(q2, zero, 8);
   const __m128 t01  = _mm_shuffle_ps(q0, q1, _MM_SHUFFLE(3, 3, 3, 3));
   const __m128 t    = _mm_shuffle_ps(t01, _mm_blend_ps(zero, q2, 8), _MM_SHUFFLE(0, 3, 2, 0));
   __m128 r          = vjob_fma(pos, c0, t);
   r = vjob_fma(_mm_shuffle_ps(pos, pos, _MM_SHUFFLE(3, 0, 2, 1)), c1, r);
   r = vjob_fma(_mm_shuffle_ps(pos, pos, _MM_SHUFFLE(3, 1, 0, 2)), c2, r);
   _mm_storeu_ps(&p[0].f, r);
}
#endif

/* One position through one matrix: three multiply-adds from the inside
 * out, each rounding once, in the job's order */
static void skin_position(edge_geom_cell_t *p, const float *q)
{
#ifdef EDGE_GEOM_FMA_BUILD
   skin_position_v(p, _mm_loadu_ps(q), _mm_loadu_ps(q + 4), _mm_loadu_ps(q + 8));
   return;
#else
   const float x = p[0].f, y = p[1].f, z = p[2].f, w = p[3].f;

   p[0].f = job_fma(z, q[8],  job_fma(y, q[4], job_fma(x, q[0], q[3])));
   p[1].f = job_fma(x, q[9],  job_fma(z, q[5], job_fma(y, q[1], q[7])));
   p[2].f = job_fma(y, q[10], job_fma(x, q[6], job_fma(z, q[2], q[11])));
   p[3].f = job_fma(w, 0.0f,  job_fma(w, 0.0f, job_fma(w, 1.0f, 0.0f)));
#endif
}

int edge_geom_skin(edge_geom_t *g, const uint8_t *matrices, unsigned count, float *scratch)
{
   const unsigned flavour = g->config[6] & 15;
   const unsigned format  = g->config[7];
   const unsigned stride  = format == 1 ? 64 : 48;
   unsigned vertexes, v, m;

   if ((g->config[0] & 0x10) || !count || !flavour)
      return 1;
   if (!(g->config[0] & 0x80))
      return 0;
   if (flavour > 6 || format == 2 || !g->positions || !g->skin_a)
      return 0;
   if (flavour <= 3 && !g->skin_b)
      return 0;

   for (m = 0; m < count; m++)
   {
      if (format <= 1)
         matrix_from_rows(scratch + m * 12, matrices + m * stride);
      else
         matrix_as_is(scratch + m * 12, matrices + m * 48);
   }

   vertexes = (g->num_vertexes + 3) & ~3u;

   if (flavour >= 4)
   {
      /* One bone: its matrix as it is */
      for (v = 0; v < vertexes; v++)
      {
         const unsigned bone = g->skin_a[v * 4].u & 0xff;

         if (bone < count)
            skin_position(g->positions + v * 4, scratch + bone * 12);
         else
         {
            /* Past the last matrix: whatever is there, as the job reads it */
            float q[12];
            matrix_as_is(q, matrices + bone * 48);
            skin_position(g->positions + v * 4, q);
         }
      }

      return 1;
   }

   /* Up to four bones: their matrices blended by the weights, value by
    * value - the first weight's product, then a multiply-add for each of
    * the others in turn - and the position through the blend */
   for (v = 0; v < vertexes; v++)
   {
      const edge_geom_cell_t *bones = g->skin_a + v * 4;
      const edge_geom_cell_t *weights = g->skin_b + v * 4;
      const float *m[4];
      float past[4][12], q[12];
      unsigned k, e;

      for (k = 0; k < 4; k++)
      {
         const unsigned bone = bones[k].u & 0xff;

         if (bone < count)
            m[k] = scratch + bone * 12;
         else
         {
            matrix_as_is(past[k], matrices + bone * 48);
            m[k] = past[k];
         }
      }

#ifdef EDGE_GEOM_FMA_BUILD
      {
         const __m128 w0 = _mm_set1_ps(weights[0].f), w1 = _mm_set1_ps(weights[1].f);
         const __m128 w2 = _mm_set1_ps(weights[2].f), w3 = _mm_set1_ps(weights[3].f);
         __m128 b[3];
         for (e = 0; e < 3; e++)
            b[e] = vjob_fma(w3, _mm_loadu_ps(m[3] + e * 4), vjob_fma(w2, _mm_loadu_ps(m[2] + e * 4),
                   vjob_fma(w1, _mm_loadu_ps(m[1] + e * 4), vjob_fm(w0, _mm_loadu_ps(m[0] + e * 4)))));
         skin_position_v(g->positions + v * 4, b[0], b[1], b[2]);
         (void)q;
      }
#else
      for (e = 0; e < 12; e++)
         q[e] = job_fma(weights[3].f, m[3][e], job_fma(weights[2].f, m[2][e], job_fma(weights[1].f, m[1][e], job_fm(weights[0].f, m[0][e]))));

      skin_position(g->positions + v * 4, q);
#endif
   }

   return 1;
}

/* @width bits from bit @at of @p, highest first (@width up to 16) */
static unsigned stream_bits(const uint8_t *p, size_t at, unsigned width)
{
   const uint32_t window = ((uint32_t)p[at >> 3] << 16) | ((uint32_t)p[(at >> 3) + 1] << 8) | p[(at >> 3) + 2];
   return (unsigned)(window >> (24 - (at & 7) - width)) & ((1u << width) - 1);
}

int edge_geom_decompress_indexes(const uint8_t *in, size_t size, unsigned count, uint16_t *out)
{
   const unsigned triangles = count / 3;
   unsigned given, bias, choice_bytes, width;
   const uint8_t *choices, *commands, *deltas;
   size_t prefix, choice_at = 0;
   uint16_t before[8];
   uint16_t corner[3];
   unsigned next_in_sequence = 0, given_at = 0, t, k;

   if (count % 3)
      return 0;
   if (!count)
      return 1;
   if (size < 8)
      return 0;

   given        = ((unsigned)in[0] << 8) | in[1];
   bias         = ((unsigned)in[2] << 8) | in[3];
   choice_bytes = ((unsigned)in[4] << 8) | in[5];
   width        = in[6];
   prefix       = 8 + (size_t)choice_bytes + (triangles + 3) / 4;

   /* Two bytes past each part are looked at (and not used). A stream that
    * gives its deltas a width and has none is one the job runs wild on */
   if (width > 15 || (width && !given) || prefix + ((size_t)given * width + 7) / 8 + 2 > size)
      return 0;

   choices  = in + 8;
   commands = choices + choice_bytes;
   deltas   = in + prefix;
   memset(before, 0, sizeof(before));
   corner[0] = corner[1] = corner[2] = 0;

   for (t = 0; t < triangles; t++)
   {
      const unsigned command = (commands[t >> 2] >> (6 - (t & 3) * 2)) & 3;
      const unsigned take = command == 3 ? 3 : 1;
      uint16_t taken[3];

      for (k = 0; k < take; k++)
      {
         if (choice_at >= (size_t)choice_bytes * 8)
            return 0;

         if (!((choices[choice_at >> 3] >> (7 - (choice_at & 7))) & 1))
            taken[k] = (uint16_t)next_in_sequence++;
         else
         {
            uint16_t *prior = &before[given_at & 7];
            if (given_at >= given)
               return 0;
            *prior = (uint16_t)(*prior + (width ? stream_bits(deltas, (size_t)given_at * width, width) : 0) - bias);
            taken[k] = *prior;
            given_at++;
         }

         choice_at++;
      }

      switch (command)
      {
         case 0:  corner[1] = corner[2]; corner[2] = taken[0]; break;
         case 1:  corner[0] = corner[2]; corner[2] = taken[0]; break;
         case 2:  { const uint16_t c0 = corner[0]; corner[0] = corner[1]; corner[1] = c0; corner[2] = taken[0]; break; }
         default: corner[0] = taken[0]; corner[1] = taken[1]; corner[2] = taken[2]; break;
      }

      out[t * 3 + 0] = corner[0];
      out[t * 3 + 1] = corner[1];
      out[t * 3 + 2] = corner[2];
   }

   return 1;
}

/* The reciprocal estimate's fractions, as the core has them
 * (spu_frest_fraction_lut, Emu/Cell/SPUThread.cpp) */
static const uint32_t frest_fraction[32] =
{
   0x7FFBE0, 0x7F87A6, 0x70EF72, 0x708B40, 0x638B12, 0x633AEA, 0x5792C4, 0x574AA0,
   0x4CCA7E, 0x4C9262, 0x430A44, 0x42D62A, 0x3A2E12, 0x39FDFA, 0x3215E4, 0x31F1D2,
   0x2AA9BE, 0x2A85AC, 0x23D59A, 0x23BD8E, 0x1D8576, 0x1D8576, 0x17AD5A, 0x17AD5A,
   0x124543, 0x124543, 0x0D392D, 0x0D392D, 0x08851A, 0x08851A, 0x041D07, 0x041D07
};

/* 1 / @w as the job has it: the SPU's estimate and its interpolation (in
 * whole numbers, as the core's compiled SPU code), then one step of
 * Newton's in two multiply-adds */
static float job_reciprocal(float w)
{
   const uint32_t a        = bits_of(w);
   const uint32_t exponent = (a >> 23) & 0xff;
   const uint32_t estimate = frest_fraction[(a >> 18) & 31] | (a & 0x80000000u)
      | (!exponent ? 0x7f800000u : exponent <= 253 ? (253 - exponent) << 23 : 0);
   const uint32_t base     = (estimate & 0x007ffc00u) << 9;
   const uint32_t ymul     = (estimate & 0x3ff) * (a & 0x7ffff);
   const int      under    = ymul > base;
   uint32_t       expo     = (estimate & 0xff800000u) - (under ? 0x00800000u : 0);
   float          r;

   if ((expo & 0x7fffffffu) > 0x7f7fffffu)
      expo = (expo & 0x80000000u) | 0x7f7fffffu;
   r = float_of(expo | (((base - ymul) >> (under ? 8 : 9)) & 0x007fffffu));

   return job_fma(job_fnms(r, w, 1.0f), r, r);
}

/* What the transform takes from the view, in the order
 * edge_geom_transform_avx512 takes it: the joined rows (16), the
 * viewport's scale (3) and offset (3), the scissor's x and y ends and the
 * depth range's ends, low then high (6) */
#define CULL_SETUP_FLOATS 28

static void cull_setup(const uint8_t *view, float *setup)
{
   const float depth_a = be_float(view + 0x38), depth_b = be_float(view + 0x3c);
   float local[12];
   unsigned i, k;

   for (k = 0; k < 12; k++)
      local[k] = be_float(view + k * 4);

   /* The view's rows through the model's: three rows and the row
    * (0, 0, 0, 1) the model leaves out */
   for (i = 0; i < 4; i++)
   {
      const float mx = be_float(view + 0x40 + i * 16),     my = be_float(view + 0x40 + i * 16 + 4);
      const float mz = be_float(view + 0x40 + i * 16 + 8), mw = be_float(view + 0x40 + i * 16 + 12);
      for (k = 0; k < 4; k++)
         setup[i * 4 + k] = job_fma(mw, k == 3 ? 1.0f : 0.0f, job_fma(mz, local[8 + k], job_fma(my, local[4 + k], job_fm(mx, local[k]))));
   }
   for (k = 0; k < 3; k++)
   {
      setup[16 + k] = be_float(view + 0x80 + k * 4);
      setup[19 + k] = be_float(view + 0x90 + k * 4);
   }
   setup[22] = (float)(((unsigned)view[0x30] << 8) | view[0x31]);
   setup[23] = (float)(((((unsigned)view[0x30] << 8) | view[0x31]) + (((unsigned)view[0x34] << 8) | view[0x35])) & 0xffff);
   setup[24] = (float)(((unsigned)view[0x32] << 8) | view[0x33]);
   setup[25] = (float)(((((unsigned)view[0x32] << 8) | view[0x33]) + (((unsigned)view[0x36] << 8) | view[0x37])) & 0xffff);
   setup[26] = depth_a > depth_b ? depth_b : depth_a;
   setup[27] = depth_a > depth_b ? depth_a : depth_b;
}

#ifdef EDGE_GEOM_FMA_BUILD
int edge_geom_host_avx512;
#endif

void edge_geom_cull_transform(const edge_geom_t *g, const uint8_t *view, edge_geom_cell_t *out)
{
   const unsigned vertexes = (g->num_vertexes + 3) & ~3u;
   float setup[CULL_SETUP_FLOATS];
   const float *row = setup, *scale = setup + 16, *offset = setup + 19;
   unsigned i, v;

   cull_setup(view, setup);

#ifdef EDGE_GEOM_FMA_BUILD
   if (edge_geom_host_avx512)
   {
      edge_geom_transform_avx512(setup, g->positions, vertexes, out);
      return;
   }
#endif

   for (v = 0; v < vertexes; v++)
   {
      const edge_geom_cell_t *p = g->positions + v * 4;
      const float x = p[0].f, y = p[1].f, z = p[2].f;
      float clip[4], rec, sx, sy, sz;
      uint32_t sign, flags;

      for (i = 0; i < 4; i++)
         clip[i] = job_fma(z, row[i * 4 + 2], job_fma(y, row[i * 4 + 1], job_fma(x, row[i * 4 + 0], row[i * 4 + 3])));

      rec  = job_reciprocal(clip[3]);
      sign = bits_of(clip[3]) & 0x80000000u;
      sx   = job_fma(float_of(bits_of(job_fm(clip[0], rec)) ^ sign), scale[0], offset[0]);
      sy   = job_fma(float_of(bits_of(job_fm(clip[1], rec)) ^ sign), scale[1], offset[1]);
      sz   = job_fma(float_of(bits_of(job_fm(clip[2], rec)) ^ sign), scale[2], offset[2]);

      flags = (sx > setup[23] ? 0x80 : 0) | (setup[22] > sx ? 0x40 : 0)
            | (sy > setup[25] ? 0x20 : 0) | (setup[24] > sy ? 0x10 : 0)
            | (sz > setup[27] ? 0x08 : 0) | (setup[26] > sz ? 0x04 : 0)
            | (clip[3] > 0.0f ? 0x02 : 0);

      out[v * 4 + 0].f = sx;
      out[v * 4 + 1].f = sy;
      out[v * 4 + 2].u = flags;
      out[v * 4 + 3].u = 0;
   }
}

/* A float to a whole number with two bits of fraction, as the SPU's
 * conversion: toward zero, held at the ends of 32 bits */
static uint32_t quarter_pixels(float v)
{
   const float s = v * 4.0f;
   if (s >= 2147483648.0f)
      return 0x7fffffffu;
   if (!(s >= -2147483648.0f))
      return 0x80000000u;
   return (uint32_t)(int32_t)s;
}

/* How far, in quarter pixels, a box starting at each quarter of a pixel
 * has to reach to take in a place the screen is sampled at (the job's
 * tables at 0x9B90 and 0x9BA0) */
static const uint8_t reach_x[16] = { 1, 0, 3, 2, 3, 1, 1, 0, 0, 3, 2, 1, 1, 1, 0, 2 };
static const uint8_t reach_y[16] = { 2, 0, 1, 1, 1, 3, 2, 0, 0, 1, 1, 3, 3, 1, 0, 2 };

/* A float to the nearest whole number the job's way: a half added (one
 * multiply-add, by @grid: 1, or 2 where there are two samples across a
 * pixel) and the fraction dropped toward zero */
static uint32_t whole_pixel(float v, float grid)
{
   const float s = job_fma(v, grid, 0.5f);
   if (s >= 2147483648.0f)
      return 0x7fffffffu;
   if (!(s >= -2147483648.0f))
      return 0x80000000u;
   return (uint32_t)(int32_t)s;
}

unsigned edge_geom_cull_triangles(const edge_geom_t *g, const edge_geom_cell_t *screen,
      uint16_t *indexes, unsigned count, unsigned mode, unsigned samples)
{
   const unsigned triangles = count / 3;
   const unsigned index_flavour = g->config[6] >> 4;
   const uint32_t sign = (mode == 2 ? 0 : 0x80000000u) ^ (index_flavour == 0 || index_flavour == 2 ? 0x80000000u : 0);
   const float grid = samples == 3 || samples == 4 ? 2.0f : 1.0f;
   unsigned t, kept = 0;

   if (!mode)
      return count;
   if (mode > 3)
      return 0;

#ifdef EDGE_GEOM_FMA_BUILD
   if (edge_geom_host_avx512)
      return edge_geom_cull_triangles_avx512(screen, indexes, count, mode, samples, sign);
#endif

   for (t = 0; t < triangles; t += 4)
   {
      uint32_t low_x[4], low_y[5], wide[4], high[4];
      unsigned reject = 0, k;

      low_y[4] = 0;
      for (k = 0; k < 4; k++)
      {
         const edge_geom_cell_t *a, *b, *c;
         float min_x, max_x, min_y, max_y, area;
         uint32_t all, any;

         low_x[k] = low_y[k] = wide[k] = high[k] = 0;
         if (t + k >= triangles)
         {
            reject |= 1u << k;
            continue;
         }

         a = screen + (size_t)indexes[(t + k) * 3 + 0] * 4;
         b = screen + (size_t)indexes[(t + k) * 3 + 1] * 4;
         c = screen + (size_t)indexes[(t + k) * 3 + 2] * 4;
         all = a[2].u & b[2].u & c[2].u;
         any = a[2].u | b[2].u | c[2].u;

         /* The box around it, in quarter pixels, worked out for each
          * triangle of the four whatever becomes of it (the next test
          * looks at the next one's) */
         min_x = a[0].f > b[0].f ? b[0].f : a[0].f;
         min_x = min_x > c[0].f ? c[0].f : min_x;
         max_x = a[0].f > b[0].f ? a[0].f : b[0].f;
         max_x = max_x > c[0].f ? max_x : c[0].f;
         min_y = a[1].f > b[1].f ? b[1].f : a[1].f;
         min_y = min_y > c[1].f ? c[1].f : min_y;
         max_y = a[1].f > b[1].f ? a[1].f : b[1].f;
         max_y = max_y > c[1].f ? max_y : c[1].f;
         low_x[k] = quarter_pixels(min_x);
         low_y[k] = quarter_pixels(min_y);
         wide[k]  = quarter_pixels(max_x) - low_x[k];
         high[k]  = quarter_pixels(max_y) - low_y[k];

         /* Outside one side of the view, all three */
         if (all & 0xfc)
         {
            reject |= 1u << k;
            continue;
         }
         /* The rest only for a triangle wholly in front of the eye and of
          * the near end of the depth range */
         if ((any & 4) || !(all & 2))
            continue;

         /* Facing away: twice the triangle's area on the screen, signed.
          * The two ways of sampling come to it by different operations */
         if (samples == 5)
            area = job_fs(job_fm(job_fs(b[0].f, a[0].f), job_fs(c[1].f, a[1].f)), job_fm(job_fs(b[1].f, a[1].f), job_fs(c[0].f, a[0].f)));
         else
            area = host_fma(job_held(job_fs(b[0].f, a[0].f)), job_held(job_fs(c[1].f, a[1].f)), -job_fm(job_fs(b[1].f, a[1].f), job_fs(c[0].f, a[0].f)));
         if (mode != 1 && float_of(bits_of(area) ^ sign) > 0.0f)
         {
            reject |= 1u << k;
            continue;
         }

         if (samples != 5)
         {
            /* One sample a pixel, at its middle: a triangle whose three
             * corners round to the same column, or to the same row,
             * covers none */
            const uint32_t ax = whole_pixel(a[0].f, grid), bx = whole_pixel(b[0].f, grid), cx = whole_pixel(c[0].f, grid);
            const uint32_t ay = whole_pixel(a[1].f, grid), by = whole_pixel(b[1].f, grid), cy = whole_pixel(c[1].f, grid);
            if ((ax == bx && bx == cx) || (ay == by && by == cy))
               reject |= 1u << k;
            continue;
         }

         reject  |= 0x10u << k;   /* to be looked at below */
      }

      for (k = 0; k < 4; k++)
      {
         if (reject & (0x10u << k))
         {
            /* The job takes the quarter of a pixel in y from the wrong
             * place: the two bits it uses are of the next triangle's y,
             * sixteen bits up */
            const unsigned at = (low_x[k] & 3) | (((low_y[k] << 16) | (low_y[k + 1] >> 16)) & 0xc);
            if ((int32_t)reach_y[at] > (int32_t)high[k] && (int32_t)reach_x[at] > (int32_t)wide[k])
               reject |= 1u << k;
         }
         if (!(reject & (1u << k)))
         {
            const uint16_t i0 = indexes[(t + k) * 3], i1 = indexes[(t + k) * 3 + 1], i2 = indexes[(t + k) * 3 + 2];
            indexes[kept * 3]     = i0;
            indexes[kept * 3 + 1] = i1;
            indexes[kept * 3 + 2] = i2;
            kept++;
         }
      }
   }

   return kept * 3;
}

void edge_geom_offset_indexes(uint16_t *indexes, unsigned count, unsigned offset)
{
   const unsigned paired = (count >> 4) << 4;
   const uint32_t add = (uint32_t)(offset & 0xffff) * 0x10001u;
   unsigned i;

   /* Sixteen indexes at a time the job adds a word to each pair: the
    * second index's carry goes into the first */
   for (i = 0; i < paired; i += 2)
   {
      const uint32_t pair = (((uint32_t)indexes[i] << 16) | indexes[i + 1]) + add;
      indexes[i]     = (uint16_t)(pair >> 16);
      indexes[i + 1] = (uint16_t)pair;
   }
   for (; i < count; i++)
      indexes[i] = (uint16_t)(indexes[i] + offset);
}

unsigned edge_geom_index_output_size(unsigned count)
{
   return ((((count + 7) & ~7u) * 2) + 127) & ~127u;
}

static void put_be32(uint8_t *p, uint32_t v)
{
   p[0] = (uint8_t)(v >> 24);
   p[1] = (uint8_t)(v >> 16);
   p[2] = (uint8_t)(v >> 8);
   p[3] = (uint8_t)v;
}

/* Space in this SPU's ring (job 0x0428). @slot is the ring's line, read
 * and kept by the caller; it is changed here (the producer, the consumer
 * last seen) and written back by the caller. 1 when the space was taken,
 * with the record filled in. */
static int ring_allocate(const edge_geom_memory_t *m, uint8_t *slot, uint32_t bytes, int blocking, uint8_t *record)
{
   const uint32_t begin    = be32(slot + 0);
   const uint32_t end      = be32(slot + 8);
   const uint32_t consumer = be32(slot + 20);
   const uint32_t wrapped_end = begin + bytes;
   uint32_t producer = be32(slot + 12);
   uint32_t cursor   = be32(slot + 24);
   int fresh = !cursor;

   if (bytes + bytes > end - begin)
      return 0;

   for (;;)
   {
      uint32_t start, new_end;

      if (fresh)
      {
         cursor = m->get_word(m->user, consumer);
         put_be32(slot + 24, cursor);
      }

      new_end = producer + bytes;
      if (!(cursor > producer && cursor <= new_end) && (new_end <= end || cursor > wrapped_end))
      {
         start = producer;
         if (new_end > end)
         {
            start      = begin;
            new_end    = wrapped_end;
            record[20] = 1;
         }
         put_be32(slot + 12, new_end);
         put_be32(record + 0, start);
         put_be32(record + 4, be32(slot + 4) + (start - begin));
         put_be32(record + 8, be32(slot + 16));
         return 1;
      }

      /* The consumer last seen did not leave room: read it again. Read
       * already: give up, or (@blocking) pause and read it again */
      if (fresh)
      {
         if (!blocking || !m->wait(m->user, consumer, cursor))
            return 0;
      }
      fresh = 1;
   }
}

/* Space in the buffer all SPUs share (the line at @control). 1 when the
 * line was written; @start is 0 when there was no room (the line's
 * count of what did not fit then goes up by @bytes) */
static void shared_allocate(const edge_geom_memory_t *m, uint32_t control, uint32_t bytes,
      uint8_t *record, uint32_t *start)
{
   uint8_t line[128];

   do
   {
      const uint32_t current = (m->get_line(m->user, control, line), be32(line + 12));
      if (current + bytes > be32(line + 8))
      {
         *start = 0;
         put_be32(line + 20, be32(line + 20) + bytes);
      }
      else
      {
         *start = current;
         put_be32(line + 12, current + bytes);
         /* Into the record before the line is known to be written, as in
          * the job: a later try that does not fit leaves it there */
         put_be32(record + 8, be32(line + 16));
      }
   } while (!m->put_line_reserved(m->user, control, line));

   put_be32(record + 0, *start);
   put_be32(record + 4, be32(line + 4) + (*start - be32(line + 0)));
}

int edge_geom_allocate(const edge_geom_memory_t *m, uint32_t control, uint32_t bytes,
      unsigned spu, uint8_t *record)
{
   const uint32_t rounded = (bytes + 127) & ~127u;
   const uint32_t slot_at = control + 128 + (spu << 7);
   uint8_t slot[128];
   uint32_t start;
   int ring = 0;

   record[20] = 0;
   record[21] = 0;

   if (control & 2)
   {
      put_be32(record + 0,  control & ~3u);
      put_be32(record + 4,  0xffffffffu);
      put_be32(record + 8,  control & 1);
      put_be32(record + 12, (control & ~3u) + bytes);
      put_be32(record + 16, 0);
      return 1;
   }

   m->get_line(m->user, slot_at, slot);
   if (be32(slot + 0) == be32(slot + 8))
   {
      /* No ring for this SPU: the shared buffer or nothing */
      shared_allocate(m, control, rounded, record, &start);
      if (!start)
         return 0;
   }
   else if (ring_allocate(m, slot, rounded, 0, record))
   {
      m->put_line(m->user, slot_at, slot);
      ring = 1;
   }
   else
   {
      shared_allocate(m, control, rounded, record, &start);
      if (!start)
      {
         /* Neither had room: wait for the ring */
         const int got = ring_allocate(m, slot, rounded, 1, record);
         m->put_line(m->user, slot_at, slot);
         if (!got)
            return 0;
         ring = 1;
      }
   }

   put_be32(record + 16, ring ? be32(slot + 20) : 0);
   put_be32(record + 12, be32(record + 0) + rounded);
   return 1;
}

/* The draw commands as the job lays them into the hole: methods with
 * their arguments, split so none runs over a 128-byte line of the
 * hole's address (a word with nothing room for an argument after it
 * becomes 0, a command that does nothing), and cut off at the end of the
 * hole */
typedef struct command_writer
{
   uint32_t *words;
   unsigned  count;
   unsigned  room;
   uint32_t  at;      /* the hole's address */
} command_writer_t;

static void command_word(command_writer_t *w, uint32_t word)
{
   if (w->count < w->room)
      w->words[w->count] = word;
   w->count++;
}

static void command(command_writer_t *w, uint32_t method, const uint32_t *args, unsigned n, int same_method)
{
   unsigned done = 0;
   while (done < n)
   {
      const unsigned free_words = (128 - ((w->at + w->count * 4) & 127)) / 4;
      unsigned take, i;
      if (free_words == 1)
      {
         command_word(w, 0);
         continue;
      }
      take = n - done < free_words - 1 ? n - done : free_words - 1;
      command_word(w, (same_method ? 0x40000000u : 0) | ((uint32_t)take << 18) | (method + (same_method ? 0 : done * 4)));
      for (i = 0; i < take; i++)
         command_word(w, args[done + i]);
      done += take;
   }
}

static void command1(command_writer_t *w, uint32_t method, uint32_t arg)
{
   command(w, method, &arg, 1, 0);
}

/* The rest of the hole: one command that does nothing, its arguments
 * left as they are. Returns the words to write */
static void command_end(command_writer_t *w)
{
   unsigned i;
   if (w->count < w->room)
   {
      w->words[w->count] = 0x40000100u | ((uint32_t)(w->room - w->count - 1) << 18);
      for (i = w->count + 1; i < w->room; i++)
         w->words[i] = 0;
   }
}

static void put_hole(const edge_geom_memory_t *m, uint32_t hole, const uint32_t *words, unsigned n)
{
   uint8_t bytes[4 * EDGE_GEOM_MAX_HOLE];
   unsigned i;
   for (i = 0; i < n; i++)
      put_be32(bytes + i * 4, words[i]);
   m->put(m->user, hole, bytes, n * 4, 1);
}

static int decline(edge_geom_job_t *job, unsigned why)
{
   job->declined = why;
   return 0;
}

int edge_geom_run(edge_geom_job_t *job, const edge_geom_memory_t *m, edge_geom_scratch_t *scratch)
{
   const uint8_t *config = job->input[7];
   const unsigned hole_quads = job->input[7] ? config[1] : 0;
   command_writer_t w;
   edge_geom_t g;
   uint8_t view[0xA0];
   unsigned count, matrix_size, k;
   uint8_t record[32];

   job->drawn = 0;
   if (!config || job->input_size[7] < 16 || !job->input[6] || job->input_size[6] < 0x80)
      return decline(job, EDGE_GEOM_DECLINED_INPUTS);
   if ((config[0] & 15) + 1 > 5)
      return decline(job, EDGE_GEOM_DECLINED_TABLES);
   if ((((unsigned)config[8] << 8) | config[9]) > EDGE_GEOM_MAX_VERTEXES)
      return decline(job, EDGE_GEOM_DECLINED_VERTEXES);
   count = ((unsigned)config[10] << 8) | config[11];
   if (count > EDGE_GEOM_MAX_INDEXES)
      return decline(job, EDGE_GEOM_DECLINED_INDEXES);
   if ((job->hole & 15) || (job->hole & 127) + (hole_quads ? hole_quads * 16 : 4) > 0x10000)
      return decline(job, EDGE_GEOM_DECLINED_HOLE);

   /* The vertexes */
   if (!edge_geom_begin(&g, config, scratch->tables) || !job->input[3])
      return decline(job, EDGE_GEOM_DECLINED_INPUTS);
   if (!edge_geom_ds_vertex_input(&g, job->input[3]))
      return decline(job, EDGE_GEOM_DECLINED_VERTEX_INPUT);

   /* Skinning: as many matrices as the input holds */
   matrix_size = config[7] ? 0x40 : 0x30;
   if (job->input_size[2] / matrix_size > EDGE_GEOM_MAX_MATRICES)
      return decline(job, EDGE_GEOM_DECLINED_MATRICES);
   if (!edge_geom_skin(&g, job->input[2], job->input_size[2] / matrix_size, scratch->matrices))
      return decline(job, EDGE_GEOM_DECLINED_SKINNING);

   /* The triangles */
   if (count)
   {
      const unsigned flavour = config[6] >> 4;
      if (!job->input[0])
         return decline(job, EDGE_GEOM_DECLINED_INPUTS);
      if (flavour == 2 || flavour == 3)
      {
         /* The decompression looks at up to two bytes past the stream, as
          * the job does: they are the caller's (see edge_geom_job_t) */
         if (!edge_geom_decompress_indexes(job->input[0], job->input_size[0] + 2, count, scratch->indexes))
            return decline(job, EDGE_GEOM_DECLINED_INDEX_STREAM);
      }
      else
      {
         if (job->input_size[0] < count * 2)
            return decline(job, EDGE_GEOM_DECLINED_INDEX_STREAM);
         for (k = 0; k < count; k++)
            scratch->indexes[k] = (uint16_t)(((unsigned)job->input[0][k * 2] << 8) | job->input[0][k * 2 + 1]);
      }
      for (k = 0; k < count; k++)
      {
         if (scratch->indexes[k] >= ((g.num_vertexes + 3) & ~3u))
            return decline(job, EDGE_GEOM_DECLINED_INDEX_RANGE);
      }
   }

   /* Culling, with the view as the job's context has it: the model's
    * matrix from the descriptor and the 0x80 bytes of input 6 */
   if (job->cull)
   {
      memcpy(view, job->model, 0x30);
      memcpy(view + 0x30, job->input[6], 0x70);
      edge_geom_cull_transform(&g, view, scratch->screen);
      count = edge_geom_cull_triangles(&g, scratch->screen, scratch->indexes, count, job->cull, job->input[6][0x70]);
   }
   edge_geom_offset_indexes(scratch->indexes, count, job->offset);

   w.words = scratch->hole;
   w.count = 0;
   w.room  = hole_quads ? hole_quads * 4 : 1;
   w.at    = job->hole;

   if (count)
   {
      uint8_t *bytes = (uint8_t *)scratch->tables;   /* free by now */
      for (k = 0; k < 32; k++)
         record[k] = 0;
      if (edge_geom_allocate(m, job->control, edge_geom_index_output_size(count), job->spu, record))
      {
         const uint32_t consumer = be32(record + 16);
         const uint32_t index_at = be32(record + 4) & 0x1fffffffu;
         uint32_t first = 0, args[2], draws[EDGE_GEOM_MAX_INDEXES / 256 + 2];
         unsigned left = count, prefix, n = 0;

         for (k = 0; k < count; k++)
         {
            bytes[k * 2]     = (uint8_t)(scratch->indexes[k] >> 8);
            bytes[k * 2 + 1] = (uint8_t)scratch->indexes[k];
         }
         for (k = count * 2; k & 15; k++)
            bytes[k] = 0;
         m->put(m->user, be32(record + 0), bytes, (count * 2 + 15) & ~15u, 0);
         job->drawn = count;

         /* A ring that went round: the graphics chip's caches of what was
          * there before are dropped first */
         if (consumer && record[20])
         {
            command1(&w, 0x1710, 0);
            for (k = 0; k < 3; k++)
               command1(&w, 0x1714, 0);
         }
         command1(&w, 0x1714, 0);
         args[0] = index_at;
         args[1] = (be32(record + 8) & 255) | 0x10;
         command(&w, 0x181c, args, 2, 0);
         command1(&w, 0x1808, 5);
         /* Up to the next 128 bytes of the indexes on their own */
         prefix = (((index_at + 127) & ~127u) - index_at) / 2;
         if (prefix && left > prefix)
         {
            command1(&w, 0x1824, (prefix - 1) << 24);
            first = prefix;
            left -= prefix;
         }
         while (left)
         {
            const unsigned take = left < 256 ? left : 256;
            draws[n++] = ((uint32_t)(take - 1) << 24) | first;
            first += take;
            left -= take;
         }
         for (k = 0; k < n; k += 2047)
            command(&w, 0x1824, draws + k, n - k < 2047 ? n - k : 2047, 1);
         command1(&w, 0x1808, 0);
         if (consumer)
         {
            command1(&w, 0x1d6c, consumer & 0xff0);
            command1(&w, 0x1d74, be32(record + 12));
         }
      }
   }

   command_end(&w);
   put_hole(m, job->hole, w.words, w.room);
   job->declined = EDGE_GEOM_DECLINED_NOT;
   return 1;
}
