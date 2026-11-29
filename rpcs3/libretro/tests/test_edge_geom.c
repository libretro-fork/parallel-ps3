/* The EDGE geometry job for the host (Emu/Cell/Modules/edge_geom.c)
 * against the game's own job, run on the tests' reference SPU: each stage
 * on made-up inputs, the results compared byte for byte.
 *
 * The job is the game's and is not in the tree: the test takes the path
 * of the game's decrypted executable (EBOOT.ELF) in EDGE_GEOM_EBOOT, and
 * passes without comparing anything when that is not set. C89. */

#include "test_common.h"
#include "spu_ref.h"
#include "../../Emu/Cell/Modules/edge_geom.h"

#include <stdlib.h>
#include <string.h>

#define JOB_AT    0x10000  /* where the job is put in local storage */
#define CTX_AT    0x03000  /* the library's context */
#define INPUT_AT  0x20000
#define TABLES_AT 0x30000
#define TABLE_GAP 0x01000
#define RETURN_AT 0x3fffc

static const edge_geom_build_t *s_build = &edge_geom_build_dark_souls;
static spu_ref_t *s_spu;
static uint8_t *s_job;
static uint32_t s_seed = 12345;

static uint8_t next_byte(void)
{
   s_seed = s_seed * 1664525u + 1013904223u;
   return (uint8_t)(s_seed >> 24);
}

static int no_rdch(spu_ref_t *spu, unsigned ch, uint32_t *value)
{
   (void)spu; (void)ch; (void)value;
   return 0;
}

static int no_wrch(spu_ref_t *spu, unsigned ch, uint32_t value)
{
   (void)spu; (void)ch; (void)value;
   return 0;
}

/* The job in local storage, started up (its data cleared, relocated) */
static int start_job(void)
{
   memset(s_spu, 0, sizeof(*s_spu));
   s_spu->rdch = no_rdch;
   s_spu->wrch = no_wrch;
   memcpy(s_spu->ls + JOB_AT, s_job, s_build->size);
   s_spu->pc = JOB_AT + s_build->entry_start;
   s_spu->gpr[1].w[0] = 0x3f000;
   return spu_ref_run(s_spu, JOB_AT + s_build->entry_main_call, 1000000) == SPU_REF_RETURNED;
}

/* A stage of the job called with the context and one more argument */
static int call_stage(uint32_t entry, uint32_t arg)
{
   s_spu->pc = JOB_AT + entry;
   s_spu->gpr[0].w[0] = RETURN_AT;
   s_spu->gpr[1].w[0] = 0x3e000;
   s_spu->gpr[3].w[0] = CTX_AT;
   s_spu->gpr[4].w[0] = arg;
   return spu_ref_run(s_spu, RETURN_AT, 50000000) == SPU_REF_RETURNED;
}

/* The cells of a host table as the job has them in local storage */
static int same_table(const edge_geom_cell_t *cells, uint32_t at, unsigned vertexes)
{
   unsigned i;
   for (i = 0; i < vertexes * 4; i++)
   {
      if (spu_ref_ls32(s_spu, at + i * 4) != cells[i].u)
         return 0;
   }
   return 1;
}

static void vertex_input(unsigned num_vertexes, unsigned flavour, int floats)
{
   static edge_geom_cell_t storage[4 * 4 * 264];
   edge_geom_t g;
   uint8_t config[16];
   unsigned i, done;

   memset(config, 0, sizeof(config));
   config[0] = 4;
   config[6] = (uint8_t)flavour;
   config[8] = (uint8_t)(num_vertexes >> 8);
   config[9] = (uint8_t)num_vertexes;

   /* The same input for both: bytes of any value, or floats of a model's size */
   for (i = 0; i < 0x2000; i++)
      s_spu->ls[INPUT_AT + i] = next_byte();
   if (floats)
   {
      for (i = 0; i < 0x800; i++)
      {
         float f = ((float)s_spu->ls[INPUT_AT + i * 4] - 128.0f) * 0.37f + (float)s_spu->ls[INPUT_AT + i * 4 + 1] * 0.001f;
         uint32_t u;
         memcpy(&u, &f, 4);
         spu_ref_set_ls32(s_spu, INPUT_AT + i * 4, u);
      }
   }

   /* The job's: its context as its set-up leaves it for this */
   memset(s_spu->ls + CTX_AT, 0, 0x200);
   memcpy(s_spu->ls + CTX_AT, config, 16);
   for (i = 0; i < 4; i++)
      spu_ref_set_ls32(s_spu, CTX_AT + 0x10 + i * 4, TABLES_AT + i * TABLE_GAP);
   memset(s_spu->ls + TABLES_AT, 0xee, 4 * TABLE_GAP);
   TEST_CHECK(call_stage(s_build->entry_vertex_input, INPUT_AT));

   /* The host's */
   memset(storage, 0xee, sizeof(storage));
   TEST_CHECK(edge_geom_begin(&g, config, storage));
   TEST_CHECK(edge_geom_ds_vertex_input(&g, s_spu->ls + INPUT_AT));

   done = flavour ? (num_vertexes + 1) & ~1u : (num_vertexes + 3) & ~3u;

   for (i = 0; i < 4; i++)
   {
      /* A table is filled as far as the stage goes and no further, and
       * marked for what it holds */
      TEST_CHECK(s_spu->ls[CTX_AT + 0x160 + i] == g.table_use[i]);
      if (g.table_use[i])
         TEST_CHECK(same_table(g.tables[i], TABLES_AT + i * TABLE_GAP, done));
      TEST_CHECK(spu_ref_ls32(s_spu, TABLES_AT + i * TABLE_GAP + (g.table_use[i] ? done * 16 : 0)) == 0xeeeeeeeeu);
      if (g.table_use[i] && done * 4 < edge_geom_table_cells(num_vertexes))
         TEST_CHECK(g.tables[i][done * 4].u == 0xeeeeeeeeu);
   }

   TEST_CHECK(spu_ref_ls32(s_spu, CTX_AT + 0x5c) == TABLES_AT);
   TEST_CHECK(g.positions == g.tables[0]);
   TEST_CHECK((spu_ref_ls32(s_spu, CTX_AT + 0x60) != 0) == (g.skin_a != NULL));
   TEST_CHECK((spu_ref_ls32(s_spu, CTX_AT + 0x64) != 0) == (g.skin_b != NULL));
}

/* The packed layout: a header of the test's making - any scale and
 * offset, bone numbers of @bits bits and @bones_each to a vertex, the
 * weights after them - and bytes of any value for the rest */
static void packed_input(unsigned num_vertexes, unsigned flavour, unsigned bits, unsigned bones_each)
{
   static edge_geom_cell_t storage[4 * 4 * 264];
   edge_geom_t g;
   uint8_t config[16];
   unsigned i, capacity = (num_vertexes + 7) & ~7u;

   memset(config, 0, sizeof(config));
   config[0] = 4;
   config[2] = 0xfe;
   config[6] = (uint8_t)flavour;
   config[8] = (uint8_t)(num_vertexes >> 8);
   config[9] = (uint8_t)num_vertexes;

   for (i = 0; i < 0x4000; i++)
      s_spu->ls[INPUT_AT + i] = next_byte();
   for (i = 0; i < 8; i++)
   {
      float f = ((float)s_spu->ls[INPUT_AT + i * 4] - 100.0f) * 0.013f;
      uint32_t u;
      memcpy(&u, &f, 4);
      spu_ref_set_ls32(s_spu, INPUT_AT + i * 4, u);
   }
   /* The two parts on 16-byte boundaries, as the job needs the weights */
   spu_ref_set_ls32(s_spu, INPUT_AT + 0x20, 0x680);
   spu_ref_set_ls32(s_spu, INPUT_AT + 0x24, 0xb00);
   s_spu->ls[INPUT_AT + 0x28] = (uint8_t)bits;
   s_spu->ls[INPUT_AT + 0x29] = (uint8_t)bones_each;

   memset(s_spu->ls + CTX_AT, 0, 0x200);
   memcpy(s_spu->ls + CTX_AT, config, 16);
   for (i = 0; i < 4; i++)
      spu_ref_set_ls32(s_spu, CTX_AT + 0x10 + i * 4, TABLES_AT + i * TABLE_GAP);
   memset(s_spu->ls + TABLES_AT, 0xee, 4 * TABLE_GAP);
   TEST_CHECK(call_stage(s_build->entry_vertex_input, INPUT_AT));

   memset(storage, 0xee, sizeof(storage));
   TEST_CHECK(edge_geom_begin(&g, config, storage));
   TEST_CHECK(edge_geom_ds_vertex_input(&g, s_spu->ls + INPUT_AT));

   /* Each table as far as the job's is its own (the job writes up to 8
    * vertexes past that; the host stops with the table), and its mark */
   for (i = 0; i < 4; i++)
      TEST_CHECK(s_spu->ls[CTX_AT + 0x160 + i] == g.table_use[i]);
   TEST_CHECK(same_table(g.tables[0], TABLES_AT, capacity));
   if (flavour)
   {
      /* Bone numbers: 4 vertexes at a time, or zeros to the table's end */
      const unsigned done = bits ? (num_vertexes + 3) & ~3u : capacity;
      TEST_CHECK(same_table(g.tables[1], TABLES_AT + TABLE_GAP, done));
      if (done < capacity)
         TEST_CHECK(g.tables[1][done * 4].u == 0xeeeeeeeeu && spu_ref_ls32(s_spu, TABLES_AT + TABLE_GAP + done * 16) == 0xeeeeeeeeu);
   }
   if (flavour >= 1 && flavour <= 3)
      TEST_CHECK(same_table(g.tables[2], TABLES_AT + 2 * TABLE_GAP, capacity));
   TEST_CHECK(spu_ref_ls32(s_spu, CTX_AT + 0x5c) == TABLES_AT && g.positions == g.tables[0]);
   TEST_CHECK(spu_ref_ls32(s_spu, CTX_AT + 0x60) == TABLES_AT + TABLE_GAP && g.skin_a == g.tables[1]);
   TEST_CHECK(spu_ref_ls32(s_spu, CTX_AT + 0x64) == TABLES_AT + 2 * TABLE_GAP && g.skin_b == g.tables[2]);
}

#define MATRICES_AT 0x28000

/* Skinning after the vertex input: any matrices in the format @format,
 * bones within @count of them, weights of any value (a model's add up to
 * one; these need not) */
/* The same bits, but that a not-a-number is any not-a-number: which of
 * two not-a-numbers a multiply-add passes on, and so its sign, is the
 * instruction's choice (the C library's, the compiler's, the core's
 * compiled SPU code's), and nothing the job does with one depends on it */
static int same_cells(const edge_geom_cell_t *a, const edge_geom_cell_t *b, unsigned n)
{
   unsigned i;
   for (i = 0; i < n; i++)
   {
      const int a_nan = (a[i].u & 0x7fffffffu) > 0x7f800000u, b_nan = (b[i].u & 0x7fffffffu) > 0x7f800000u;
      if (a[i].u != b[i].u && !(a_nan && b_nan))
         return 0;
   }
   return 1;
}

static unsigned s_skin_turn;

static void skin(unsigned num_vertexes, unsigned flavour, unsigned format, unsigned count)
{
   static edge_geom_cell_t storage[4 * 4 * 264];
   static float scratch[64 * 12];
   edge_geom_t g;
   uint8_t config[16];
   const unsigned stride = format == 1 ? 64 : 48;
   const unsigned vertex = flavour <= 3 ? 24 : 16;
   unsigned i;

   memset(config, 0, sizeof(config));
   config[0] = 0x84;
   config[6] = (uint8_t)flavour;
   config[7] = (uint8_t)format;
   config[8] = (uint8_t)(num_vertexes >> 8);
   config[9] = (uint8_t)num_vertexes;

   /* Vertexes: floats of a model's size, a bone below @count */
   for (i = 0; i < 264 * vertex; i++)
      s_spu->ls[INPUT_AT + i] = next_byte();
   for (i = 0; i < 264; i++)
   {
      unsigned k;
      for (k = 0; k < 3; k++)
      {
         float f = ((float)s_spu->ls[INPUT_AT + i * vertex + k * 4] - 128.0f) * 0.37f + (float)s_spu->ls[INPUT_AT + i * vertex + k * 4 + 1] * 0.001f;
         uint32_t u;
         memcpy(&u, &f, 4);
         spu_ref_set_ls32(s_spu, INPUT_AT + i * vertex + k * 4, u);
      }
      for (k = 0; k < 4; k++)
         s_spu->ls[INPUT_AT + i * vertex + 12 + k] = (uint8_t)(s_spu->ls[INPUT_AT + i * vertex + 12 + k] % count);
   }

   /* Matrices: floats about a rotation's size, a translation larger */
   for (i = 0; i < count * stride / 4; i++)
   {
      float f = ((float)next_byte() - 128.0f) * (i % 4 == 3 ? 0.9f : 0.011f) + (float)next_byte() * 0.0001f;
      uint32_t u;
      memcpy(&u, &f, 4);
      spu_ref_set_ls32(s_spu, MATRICES_AT + i * 4, u);
   }

   /* Every third time, special values among them: zeros of either sign
    * (a product with a zero keeps the addend), infinities, not-a-number,
    * the largest float, a denormal */
   if (s_skin_turn++ % 3 == 2)
   {
      static const uint32_t special[10] = { 0x00000000, 0x80000000, 0x3f800000, 0xbf800000, 0x40200000, 0x7f800000, 0xff800000, 0x7fc00000, 0x7f7fffff, 0x00000003 };
      for (i = 0; i < count * stride / 4; i++)
      {
         if (next_byte() % 5 == 0)
            spu_ref_set_ls32(s_spu, MATRICES_AT + i * 4, special[next_byte() % 10]);
      }
      for (i = 0; i < 264; i++)
      {
         unsigned k;
         for (k = 0; k < 3; k++)
         {
            if (next_byte() % 5 == 0)
               spu_ref_set_ls32(s_spu, INPUT_AT + i * vertex + k * 4, special[next_byte() % 10]);
         }
      }
   }

   /* The host first: the job rewrites the matrices where they are */
   memset(storage, 0xee, sizeof(storage));
   TEST_CHECK(edge_geom_begin(&g, config, storage));
   TEST_CHECK(edge_geom_ds_vertex_input(&g, s_spu->ls + INPUT_AT));
   TEST_CHECK(edge_geom_skin(&g, s_spu->ls + MATRICES_AT, count, scratch));

   /* The build for hosts with FMA, where the test's host has it: the same */
#if defined(__x86_64__) || defined(__i386__)
   if (__builtin_cpu_supports("fma"))
   {
      static edge_geom_cell_t fma_storage[4 * 4 * 264];
      edge_geom_t f;
      memset(fma_storage, 0xee, sizeof(fma_storage));
      TEST_CHECK(edge_geom_begin_fma(&f, config, fma_storage));
      TEST_CHECK(edge_geom_ds_vertex_input_fma(&f, s_spu->ls + INPUT_AT));
      TEST_CHECK(edge_geom_skin_fma(&f, s_spu->ls + MATRICES_AT, count, scratch));
      TEST_CHECK(same_cells(fma_storage, storage, sizeof(storage) / 4));
   }
#endif

   memset(s_spu->ls + CTX_AT, 0, 0x200);
   memcpy(s_spu->ls + CTX_AT, config, 16);
   /* Four tables and the extra one the job keeps a batch's matrices in */
   for (i = 0; i < 5; i++)
      spu_ref_set_ls32(s_spu, CTX_AT + 0x10 + i * 4, TABLES_AT + i * TABLE_GAP);
   memset(s_spu->ls + TABLES_AT, 0xee, 5 * TABLE_GAP);
   TEST_CHECK(call_stage(s_build->entry_vertex_input, INPUT_AT));
   s_spu->gpr[5].w[0] = count;
   TEST_CHECK(call_stage(s_build->entry_skin, MATRICES_AT));

   /* The positions, four vertexes at a time and no further */
   TEST_CHECK(same_table(g.tables[0], TABLES_AT, (num_vertexes + 3) & ~3u));
   if (((num_vertexes + 3) & ~3u) < edge_geom_table_cells(num_vertexes) / 4)
      TEST_CHECK(g.tables[0][((num_vertexes + 3) & ~3u) * 4].u == 0xeeeeeeeeu
            && spu_ref_ls32(s_spu, TABLES_AT + ((num_vertexes + 3) & ~3u) * 16) == 0xeeeeeeeeu);
}

static void put_bits(uint8_t *p, size_t *at, unsigned value, unsigned width)
{
   unsigned i;
   for (i = 0; i < width; i++, (*at)++)
   {
      if ((value >> (width - 1 - i)) & 1)
         p[*at >> 3] |= (uint8_t)(0x80 >> (*at & 7));
   }
}

/* The compressed triangle list: a stream of the test's making - the first
 * triangle three new values, the rest any of the four commands, values in
 * sequence or given as deltas of @width bits, any bias - decompressed by
 * the job (in place, over its input) and by the host */
/* A compressed triangle list of the test's making into @stream: the first
 * triangle three new values, the rest any of the four commands, values in
 * sequence or given as deltas of @width bits, a bias of up to @bias_mask.
 * Returns its size */
static size_t index_stream(uint8_t *stream, unsigned triangles, unsigned width, unsigned bias_mask)
{
   static uint8_t choices[0x400], commands[0x400], deltas[0x1000];
   size_t choice_at = 0, command_at = 0, delta_at = 0;
   unsigned given = 0, tokens = 0, t, k, bias, choice_bytes;

   memset(choices, 0, sizeof(choices));
   memset(commands, 0, sizeof(commands));
   memset(deltas, 0, sizeof(deltas));

   for (t = 0; t < triangles; t++)
   {
      const unsigned command = t ? next_byte() & 3 : 3;
      put_bits(commands, &command_at, command, 2);
      for (k = 0; k < (command == 3 ? 3u : 1u); k++, tokens++)
      {
         /* With a width, a third of the values are given, and the first is */
         const unsigned is_given = width && (!given || next_byte() % 3 == 0);
         put_bits(choices, &choice_at, is_given, 1);
         if (is_given)
         {
            put_bits(deltas, &delta_at, ((unsigned)next_byte() << 8) | next_byte(), width);
            given++;
         }
      }
   }

   bias = ((unsigned)next_byte() << 8 | next_byte()) & bias_mask;
   choice_bytes = (tokens + 7) / 8;
   memset(stream, 0, 0x2000);
   stream[0] = (uint8_t)(given >> 8);
   stream[1] = (uint8_t)given;
   stream[2] = (uint8_t)(bias >> 8);
   stream[3] = (uint8_t)bias;
   stream[4] = (uint8_t)(choice_bytes >> 8);
   stream[5] = (uint8_t)choice_bytes;
   stream[6] = (uint8_t)width;
   memcpy(stream + 8, choices, choice_bytes);
   memcpy(stream + 8 + choice_bytes, commands, (triangles + 3) / 4);
   memcpy(stream + 8 + choice_bytes + (triangles + 3) / 4, deltas, (delta_at + 7) / 8);
   return 8 + choice_bytes + (triangles + 3) / 4 + (delta_at + 7) / 8;
}

static void indexes(unsigned triangles, unsigned width, unsigned flavour)
{
   static uint8_t stream[0x2000];
   static uint16_t out[0x1000];
   const size_t total = index_stream(stream, triangles, width, next_byte() & 1 ? 0xffff : 0xff);
   unsigned i;
   uint32_t at;

   /* The host, from its own copy: the job decompresses over its input */
   TEST_CHECK(edge_geom_decompress_indexes(stream, total + 2, triangles * 3, out));
   /* Short by a byte, it is refused */
   TEST_CHECK(!edge_geom_decompress_indexes(stream, total + 1, triangles * 3, out + 0x800) || !triangles);

   memset(s_spu->ls + INPUT_AT, 0xcc, 0x8000);
   memcpy(s_spu->ls + INPUT_AT, stream, total);
   memset(s_spu->ls + CTX_AT, 0, 0x200);
   s_spu->ls[CTX_AT + 6] = (uint8_t)(flavour << 4);
   s_spu->ls[CTX_AT + 0x190] = (uint8_t)((triangles * 3) >> 8);
   s_spu->ls[CTX_AT + 0x191] = (uint8_t)(triangles * 3);
   spu_ref_set_ls32(s_spu, CTX_AT + 0x58, INPUT_AT + (uint32_t)((total + 15) & ~(size_t)15));
   TEST_CHECK(call_stage(s_build->entry_indexes, INPUT_AT));

   /* Where the job says its indexes are */
   at = spu_ref_ls32(s_spu, CTX_AT + 0x50);
   TEST_CHECK(at == INPUT_AT);
   for (i = 0; i < triangles * 3; i++)
   {
      if ((((unsigned)s_spu->ls[at + i * 2] << 8) | s_spu->ls[at + i * 2 + 1]) != out[i])
         break;
   }
   TEST_CHECK(i == triangles * 3);
}

static void put_float(uint32_t at, float f)
{
   uint32_t u;
   memcpy(&u, &f, 4);
   spu_ref_set_ls32(s_spu, at, u);
}

static float some_float(float low, float high)
{
   return low + (high - low) * (float)(((unsigned)next_byte() << 8) | next_byte()) / 65535.0f;
}

/* The builds for hosts with FMA and with AVX-512, where the test's host
 * has them: the same cells as the build as it is, and nothing past them */
static void host_builds_transform(const edge_geom_t *g, const uint8_t *view, const edge_geom_cell_t *expected, unsigned cells)
{
#if defined(__x86_64__) || defined(__i386__)
   static edge_geom_cell_t out[4 * 320];
   unsigned wide;
   if (!__builtin_cpu_supports("fma"))
      return;
   for (wide = 0; wide < 2; wide++)
   {
      if (wide && !(__builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512vl") && __builtin_cpu_supports("avx512dq") && __builtin_cpu_supports("avx512bw")))
         break;
      edge_geom_host_avx512 = (int)wide;
      memset(out, 0xee, sizeof(out));
      edge_geom_cull_transform_fma(g, view, out);
      TEST_CHECK(same_cells(out, expected, cells * 4) && out[cells * 4].u == 0xeeeeeeeeu);
   }
   edge_geom_host_avx512 = 0;
#else
   (void)g; (void)view; (void)expected; (void)cells;
#endif
}

/* The culling transform: matrices, scissor, depth range and viewport of
 * the test's making; positions of a model's size, with a few the
 * division has to cope with (@hard 1: w of zero, of either sign, too small
 * for a normal float, and huge) */
static void cull_transform(unsigned num_vertexes, int hard)
{
   static edge_geom_cell_t positions[4 * 304], out[4 * 304];
   const unsigned rounded = (num_vertexes + 3) & ~3u;
   const uint32_t out_at = TABLES_AT + 3 * TABLE_GAP * 2;
   edge_geom_t g;
   unsigned i, k;

   memset(s_spu->ls + CTX_AT, 0, 0x200);
   s_spu->ls[CTX_AT + 0] = 0x83;
   s_spu->ls[CTX_AT + 8] = (uint8_t)(num_vertexes >> 8);
   s_spu->ls[CTX_AT + 9] = (uint8_t)num_vertexes;
   for (i = 0; i < 4; i++)
      spu_ref_set_ls32(s_spu, CTX_AT + 0x10 + i * 4, TABLES_AT + i * TABLE_GAP * 2);
   spu_ref_set_ls32(s_spu, CTX_AT + 0x5c, TABLES_AT);

   for (k = 0; k < 12; k++)
      put_float(CTX_AT + 0xa0 + k * 4, hard == 1 ? (k % 5 ? (next_byte() & 1 ? -0.0f : 0.0f) : 1.0f) : some_float(-2.0f, 2.0f));
   for (k = 0; k < 16; k++)
      put_float(CTX_AT + 0xe0 + k * 4, some_float(-2.0f, 2.0f));
   if (hard == 1)
   {
      /* w is z, to the bit */
      static const float last_row[4] = { 0.0f, 0.0f, 1.0f, 0.0f };
      for (k = 0; k < 4; k++)
         put_float(CTX_AT + 0x110 + k * 4, last_row[k]);
   }
   for (k = 0; k < 8; k++)
      s_spu->ls[CTX_AT + 0xd0 + k] = (k & 1) ? next_byte() : (uint8_t)(next_byte() & (k < 4 ? (hard ? 0xff : 0) : 7));
   put_float(CTX_AT + 0xd8, some_float(0.0f, 1.0f));
   put_float(CTX_AT + 0xdc, some_float(0.0f, 1.0f));
   put_float(CTX_AT + 0x120, some_float(100.0f, 900.0f));
   put_float(CTX_AT + 0x124, some_float(-600.0f, -100.0f));
   put_float(CTX_AT + 0x128, some_float(0.1f, 1.0f));
   put_float(CTX_AT + 0x130, some_float(100.0f, 900.0f));
   put_float(CTX_AT + 0x134, some_float(100.0f, 600.0f));
   put_float(CTX_AT + 0x138, some_float(0.0f, 1.0f));
   if (hard == 2)
   {
      /* Every vertex on an edge of the scissor and an end of the depth
       * range, to the bit: on the edge is not outside */
      const unsigned x = ((unsigned)s_spu->ls[CTX_AT + 0xd0] << 8) | s_spu->ls[CTX_AT + 0xd1];
      const unsigned y = ((unsigned)s_spu->ls[CTX_AT + 0xd2] << 8) | s_spu->ls[CTX_AT + 0xd3];
      const unsigned w = ((unsigned)s_spu->ls[CTX_AT + 0xd4] << 8) | s_spu->ls[CTX_AT + 0xd5];
      const unsigned h = ((unsigned)s_spu->ls[CTX_AT + 0xd6] << 8) | s_spu->ls[CTX_AT + 0xd7];
      const unsigned which = next_byte();
      for (k = 0; k < 3; k++)
         put_float(CTX_AT + 0x120 + k * 4, 0.0f);
      put_float(CTX_AT + 0x130, (float)(which & 1 ? x : (x + w) & 0xffff));
      put_float(CTX_AT + 0x134, (float)(which & 2 ? y : (y + h) & 0xffff));
      spu_ref_set_ls32(s_spu, CTX_AT + 0x138, spu_ref_ls32(s_spu, which & 4 ? CTX_AT + 0xd8 : CTX_AT + 0xdc));
   }

   memset(s_spu->ls + TABLES_AT, 0xee, 8 * TABLE_GAP);
   for (i = 0; i < rounded * 4; i++)
   {
      /* w of zero either sign, too small for a normal float, huge, and with
       * the mantissas whose estimate's interpolation goes below its base */
      static const uint32_t hard_w[16] = { 0x00000000, 0x80000000, 0x00000001, 0x807fffff, 0x00800000, 0x7f7fffff, 0xff7fffff, 0x7e800000,
                                           0x3fffffff, 0xbfffffff, 0x407fffff, 0x3ffffc00, 0x3fc7ffff, 0x3f87ffff, 0x3ff7ffff, 0xc0ffffff };
      positions[i].f = some_float(-3.0f, 3.0f);
      if (hard == 1 && i % 4 == 2 && next_byte() % 3 == 0)
         positions[i].u = hard_w[next_byte() & 15];
      /* x and y of zero, either sign, against rows with zeros of either sign */
      if (hard == 1 && i % 4 < 2 && next_byte() % 4 == 0)
         positions[i].u = next_byte() & 1 ? 0x80000000u : 0;
      spu_ref_set_ls32(s_spu, TABLES_AT + i * 4, positions[i].u);
   }

   if (hard == 3)
   {
      /* Special values in the matrices and the positions: zeros of either
       * sign against the others, infinities, not-a-number, the largest
       * float, a denormal */
      static const uint32_t special[10] = { 0x00000000, 0x80000000, 0x3f800000, 0xbf800000, 0x40200000, 0x7f800000, 0xff800000, 0x7fc00000, 0x7f7fffff, 0x00000003 };
      for (k = 0; k < 12 + 16; k++)
      {
         if (next_byte() % 3 == 0)
            spu_ref_set_ls32(s_spu, CTX_AT + (k < 12 ? 0xa0 + k * 4 : 0xe0 + (k - 12) * 4), special[next_byte() % 10]);
      }
      for (i = 0; i < rounded * 4; i++)
      {
         if (next_byte() % 4 == 0)
         {
            positions[i].u = special[next_byte() % 10];
            spu_ref_set_ls32(s_spu, TABLES_AT + i * 4, positions[i].u);
         }
      }
   }

   TEST_CHECK(call_stage(s_build->entry_cull_transform, 0));

   memset(&g, 0, sizeof(g));
   g.num_vertexes = num_vertexes;
   g.positions    = positions;
   memset(out, 0xee, sizeof(out));
   edge_geom_cull_transform(&g, s_spu->ls + CTX_AT + 0xa0, out);
   host_builds_transform(&g, s_spu->ls + CTX_AT + 0xa0, out, rounded);

   /* What the job wrote, and that neither wrote past it */
   TEST_CHECK(same_table(out, out_at, rounded));
   TEST_CHECK(spu_ref_ls32(s_spu, out_at + rounded * 16) == 0xeeeeeeeeu && out[rounded * 4].u == 0xeeeeeeeeu);
}

#define INDEXES_AT 0x20000

static uint16_t s_other[2][3 * 152];
static unsigned s_other_count[2];
static int s_other_ran[2];

/* Triangle culling: a view looking down z, vertexes spread a little past
 * its edges and its depth range (or, @tiny 1 and 2, all within a few pixels of
 * one place, or within a fraction of a pixel, for the triangles too small
 * to draw), some behind the eye; triangles of any
 * three of them. With @fixed the job has the one instruction of the game
 * patch "Geometry Jobs Cull Back Faces" and the host is to give the same
 * triangles; without it the job, on the core's floats, is to keep every
 * triangle that only faces away - what mode 1 keeps */
static void cull(unsigned mode, unsigned samples, unsigned index_flavour, int tiny, int fixed)
{
   /* w is z, and depth runs from the plane z = 1: 1 - 1/z, halved and
    * moved to 1 - 1/2z, against a range the near and far both cut */
   static const float view_rows[16] = { 1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, -1,  0, 0, 1, 0 };
   static const uint8_t fixed_word[4] = { 0x41, 0x1f, 0xc0, 0x46 }; /* ilhu r70, 0x3f80 */
   static edge_geom_cell_t positions[4 * 208], screen[4 * 208];
   static uint16_t indexes[3 * 152], as_mode_1[3 * 152];
   const unsigned num_vertexes = 3 + next_byte() % 200;
   const unsigned triangles = 1 + next_byte() % 150;
   const unsigned rounded = (num_vertexes + 7) & ~7u;
   edge_geom_t g;
   unsigned i, k, got, want, mode_1;
   uint8_t original[4];

   memcpy(original, s_spu->ls + JOB_AT + s_build->cull_join_constant, 4);
   if (fixed)
      memcpy(s_spu->ls + JOB_AT + s_build->cull_join_constant, fixed_word, 4);

   memset(s_spu->ls + CTX_AT, 0, 0x200);
   s_spu->ls[CTX_AT + 0] = 0x83;
   s_spu->ls[CTX_AT + 6] = (uint8_t)(index_flavour << 4);
   s_spu->ls[CTX_AT + 8] = (uint8_t)(num_vertexes >> 8);
   s_spu->ls[CTX_AT + 9] = (uint8_t)num_vertexes;
   s_spu->ls[CTX_AT + 0x140] = (uint8_t)samples;
   s_spu->ls[CTX_AT + 0x190] = (uint8_t)((triangles * 3) >> 8);
   s_spu->ls[CTX_AT + 0x191] = (uint8_t)(triangles * 3);
   for (i = 0; i < 4; i++)
      spu_ref_set_ls32(s_spu, CTX_AT + 0x10 + i * 4, TABLES_AT + i * TABLE_GAP * 2);
   spu_ref_set_ls32(s_spu, CTX_AT + 0x50, INDEXES_AT);
   spu_ref_set_ls32(s_spu, CTX_AT + 0x58, INDEXES_AT + 0x4000);
   spu_ref_set_ls32(s_spu, CTX_AT + 0x5c, TABLES_AT);
   for (k = 0; k < 12; k++)
      put_float(CTX_AT + 0xa0 + k * 4, k % 5 ? 0.0f : 1.0f);
   for (k = 0; k < 16; k++)
      put_float(CTX_AT + 0xe0 + k * 4, view_rows[k]);
   s_spu->ls[CTX_AT + 0xd4] = 0x05; /* 1280 by 720 */
   s_spu->ls[CTX_AT + 0xd6] = 0x02;
   s_spu->ls[CTX_AT + 0xd7] = 0xd0;
   put_float(CTX_AT + 0xd8, 0.3f);
   put_float(CTX_AT + 0xdc, 0.8f);
   put_float(CTX_AT + 0x120, 640.0f);
   put_float(CTX_AT + 0x124, -360.0f);
   put_float(CTX_AT + 0x128, 0.5f);
   put_float(CTX_AT + 0x130, 640.0f);
   put_float(CTX_AT + 0x134, 360.0f);
   put_float(CTX_AT + 0x138, 0.5f);

   memset(s_spu->ls + TABLES_AT, 0, 8 * TABLE_GAP);
   for (i = 0; i < rounded; i++)
   {
      const float z = some_float(0.2f, 3.0f);
      positions[i * 4 + 0].f = (tiny ? 0.3f + some_float(-0.004f, 0.004f) * (tiny >= 2 ? 0.1f : 1.0f) : some_float(-1.3f, 1.3f)) * z;
      positions[i * 4 + 1].f = (tiny ? -0.2f + some_float(-0.004f, 0.004f) * (tiny >= 2 ? 0.1f : 1.0f) : some_float(-1.3f, 1.3f)) * z;
      /* @tiny 3: half of them above the top of the screen (a negative y on
       * it), for the bits the quarter-pixel test takes from the next
       * triangle's y; 4: half of them so far out the quarter pixels are
       * held at the ends of 32 bits */
      if (tiny == 3 && (i & 1))
         positions[i * 4 + 1].f = some_float(1.0f, 1.3f) * z;
      if (tiny == 4 && (i & 1))
      {
         positions[i * 4 + 0].f = some_float(-2e9f, 2e9f) * z;
         positions[i * 4 + 1].f = some_float(-2e9f, 2e9f) * z;
      }
      positions[i * 4 + 2].f = next_byte() % 32 ? z : -z;
      positions[i * 4 + 3].f = 1.0f;
      if (!i)
      {
         /* What the job reads past the last triangle: on the screen */
         positions[0].f = 0.1f;
         positions[1].f = -0.1f;
         positions[2].f = 1.0f;
      }
      for (k = 0; k < 4; k++)
         spu_ref_set_ls32(s_spu, TABLES_AT + i * 16 + k * 4, positions[i * 4 + k].u);
   }

   memset(s_spu->ls + INDEXES_AT, 0, 0x4000);
   for (i = 0; i < triangles * 3; i++)
   {
      indexes[i] = (uint16_t)((((unsigned)next_byte() << 8) | next_byte()) % num_vertexes);
      s_spu->ls[INDEXES_AT + i * 2]     = (uint8_t)(indexes[i] >> 8);
      s_spu->ls[INDEXES_AT + i * 2 + 1] = (uint8_t)indexes[i];
   }
   memcpy(as_mode_1, indexes, sizeof(indexes));

   s_spu->gpr[5].w[0] = 0;
   TEST_CHECK(call_stage(s_build->entry_cull, mode));
   memcpy(s_spu->ls + JOB_AT + s_build->cull_join_constant, original, 4);

   memset(&g, 0, sizeof(g));
   g.config[6]    = (uint8_t)(index_flavour << 4);
   g.num_vertexes = num_vertexes;
   g.positions    = positions;
   edge_geom_cull_transform(&g, s_spu->ls + CTX_AT + 0xa0, screen);
   /* The builds for hosts with FMA and AVX-512, where the test's host has
    * them, from the same list: the same triangles kept */
#if defined(__x86_64__) || defined(__i386__)
   if (__builtin_cpu_supports("fma"))
   {
      static uint16_t other[3 * 152];
      unsigned wide;
      for (wide = 0; wide < 2; wide++)
      {
         if (wide && !(__builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512vl") && __builtin_cpu_supports("avx512dq") && __builtin_cpu_supports("avx512bw")))
            break;
         edge_geom_host_avx512 = (int)wide;
         memcpy(other, indexes, sizeof(other));
         s_other_count[wide] = edge_geom_cull_triangles_fma(&g, screen, other, triangles * 3, mode, samples);
         memcpy(s_other[wide], other, sizeof(other));
         s_other_ran[wide] = 1;
      }
      edge_geom_host_avx512 = 0;
   }
#endif
   got    = edge_geom_cull_triangles(&g, screen, indexes, triangles * 3, mode, samples);
   for (k = 0; k < 2; k++)
   {
      if (s_other_ran[k])
      {
         TEST_CHECK(s_other_count[k] == got && !memcmp(s_other[k], indexes, got * 2));
         s_other_ran[k] = 0;
      }
   }
   mode_1 = edge_geom_cull_triangles(&g, screen, as_mode_1, triangles * 3, mode > 3 ? mode : mode ? 1 : 0, samples);

   /* The job's count (returned, and left in its context) and its indexes */
   want = ((unsigned)s_spu->ls[CTX_AT + 0x190] << 8) | s_spu->ls[CTX_AT + 0x191];
   TEST_CHECK(s_spu->gpr[3].w[0] == want);
   if (!fixed && samples != 5)
   {
      /* The job as the game has it, on the core's floats */
      TEST_CHECK(want == mode_1);
      TEST_CHECK(got <= want);
      return;
   }
   TEST_CHECK(got == want);
   for (i = 0; i < want && i < got; i++)
   {
      if ((((unsigned)s_spu->ls[INDEXES_AT + i * 2] << 8) | s_spu->ls[INDEXES_AT + i * 2 + 1]) != indexes[i])
         break;
   }
   TEST_CHECK(i == want);
}

/* The offset added to the indexes, and the size they take in the
 * output: indexes of any value (so some pairs carry), counts that are
 * and are not a multiple of sixteen */
static void offset_indexes(unsigned count)
{
   static uint16_t indexes[0x900];
   const unsigned offset = ((unsigned)next_byte() << 24) | ((unsigned)next_byte() << 8) | next_byte();
   unsigned i;

   memset(s_spu->ls + CTX_AT, 0, 0x200);
   spu_ref_set_ls32(s_spu, CTX_AT + 0x50, INDEXES_AT);
   memset(s_spu->ls + INDEXES_AT, 0xee, 0x2010);
   for (i = 0; i < count; i++)
   {
      indexes[i] = (uint16_t)(((unsigned)next_byte() << 8) | next_byte());
      if (next_byte() & 1)
         indexes[i] &= 0x3ff;
      s_spu->ls[INDEXES_AT + i * 2]     = (uint8_t)(indexes[i] >> 8);
      s_spu->ls[INDEXES_AT + i * 2 + 1] = (uint8_t)indexes[i];
   }

   /* The upper 16 bits of the job's offset word are not used */
   s_spu->gpr[5].w[0] = count;
   TEST_CHECK(call_stage(s_build->entry_offset_indexes, offset));
   edge_geom_offset_indexes(indexes, count, offset);
   for (i = 0; i < count; i++)
   {
      if ((((unsigned)s_spu->ls[INDEXES_AT + i * 2] << 8) | s_spu->ls[INDEXES_AT + i * 2 + 1]) != indexes[i])
         break;
   }
   TEST_CHECK(i == count);
   TEST_CHECK(s_spu->ls[INDEXES_AT + count * 2] == 0xee || count * 2 >= 0x2000);

   TEST_CHECK(call_stage(s_build->entry_index_size, count));
   TEST_CHECK(s_spu->gpr[3].w[0] == edge_geom_index_output_size(count));
}

/* A model of the SPU's MFC and of PS3 memory, for the output allocation:
 * GET, GETLLAR, PUTLLC and PUTLLUC on one megabyte of memory; the
 * decrementer counted. Another SPU is made to take space from the shared
 * buffer just before one of the job's PUTLLC (or the host's), so a
 * reservation is lost; the graphics chip's consumer moves on each time
 * the job has paused */
#define MEM_SIZE   0x100000
#define CONTROL_AT 0x10000
#define LABELS_AT  0x20000
#define RECORD_AT  0x3800

static uint8_t s_mem[MEM_SIZE], s_host_mem[MEM_SIZE];
static uint32_t s_lsa, s_ea, s_size, s_atomic, s_reserved_at, s_control, s_label_at;
static uint8_t s_reserved[128];
static int s_reservation;
static unsigned s_decrementer_reads, s_putllc, s_interfere_at, s_host_waits, s_host_putllc, s_host_reads;
static uint32_t s_labels[8];

static uint32_t mem32(const uint8_t *p)
{
   return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void set_mem32(uint8_t *p, uint32_t v)
{
   p[0] = (uint8_t)(v >> 24);
   p[1] = (uint8_t)(v >> 16);
   p[2] = (uint8_t)(v >> 8);
   p[3] = (uint8_t)v;
}

static uint32_t label_after(unsigned waits)
{
   return s_labels[waits < 7 ? waits : 7];
}

static void other_spu_takes(uint8_t *mem)
{
   set_mem32(mem + s_control + 12, mem32(mem + s_control + 12) + 128);
}

static int mfc_rdch(spu_ref_t *spu, unsigned ch, uint32_t *value)
{
   (void)spu;
   switch (ch)
   {
      case 8:  s_decrementer_reads++; *value = 0x7fffffffu - s_decrementer_reads; return 1;
      case 13: *value = 1; return 1;          /* interrupts were on */
      case 24: *value = 0xffffffffu; return 1;
      case 27: *value = s_atomic; return 1;
   }
   return 0;
}

static int mfc_wrch(spu_ref_t *spu, unsigned ch, uint32_t value)
{
   const uint32_t line = s_ea & ~127u;
   switch (ch)
   {
      case 16: s_lsa = value; return 1;
      case 17: return 1;
      case 18: s_ea = value; return 1;
      case 19: s_size = value; return 1;
      case 20: case 22: case 23: return 1;
      case 21:
         if (s_ea >= MEM_SIZE - 0x4000 || s_size > 0x4000)
            return 0;
         switch (value)
         {
            case 0x20: case 0x22: /* PUT, PUTF */
               memcpy(s_mem + s_ea, spu->ls + (s_lsa & 0x3ffff), s_size);
               return 1;
            case 0x40: case 0x42: /* GET, GETF */
               if (s_ea == s_label_at)
                  set_mem32(s_mem + s_ea, label_after(s_decrementer_reads / s_build->wait_reads));
               memcpy(spu->ls + (s_lsa & 0x3ffff), s_mem + s_ea, s_size);
               return 1;
            case 0xd0: /* GETLLAR */
               memcpy(spu->ls + (s_lsa & 0x3ff80), s_mem + line, 128);
               memcpy(s_reserved, s_mem + line, 128);
               s_reserved_at = line;
               s_reservation = 1;
               s_atomic = 4;
               return 1;
            case 0xb4: /* PUTLLC */
               if (s_putllc++ == s_interfere_at)
                  other_spu_takes(s_mem);
               s_atomic = 1;
               if (s_reservation && s_reserved_at == line && !memcmp(s_reserved, s_mem + line, 128))
               {
                  memcpy(s_mem + line, spu->ls + (s_lsa & 0x3ff80), 128);
                  s_atomic = 0;
               }
               s_reservation = 0;
               return 1;
            case 0xb0: /* PUTLLUC */
               memcpy(s_mem + line, spu->ls + (s_lsa & 0x3ff80), 128);
               s_reservation = 0;
               s_atomic = 2;
               return 1;
         }
         return 0;
   }
   return 0;
}

static void host_get_line(void *user, uint32_t ea, uint8_t *line)
{
   (void)user;
   memcpy(line, s_host_mem + ea, 128);
   memcpy(s_reserved, s_host_mem + ea, 128);
   s_reserved_at = ea;
   s_reservation = 1;
}

static int host_put_line_reserved(void *user, uint32_t ea, const uint8_t *line)
{
   int stored = 0;
   (void)user;
   if (s_host_putllc++ == s_interfere_at)
      other_spu_takes(s_host_mem);
   if (s_reservation && s_reserved_at == ea && !memcmp(s_reserved, s_host_mem + ea, 128))
   {
      memcpy(s_host_mem + ea, line, 128);
      stored = 1;
   }
   s_reservation = 0;
   return stored;
}

static void host_put_line(void *user, uint32_t ea, const uint8_t *line)
{
   (void)user;
   memcpy(s_host_mem + ea, line, 128);
   s_reservation = 0;
}

static uint32_t host_get_word(void *user, uint32_t ea)
{
   (void)user;
   /* (A host that reads without pausing gets room after a while, so a
    * wrong host fails the test rather than going round for ever) */
   if (ea == s_label_at)
      set_mem32(s_host_mem + ea, label_after(++s_host_reads > 64 ? 7 : s_host_waits));
   return mem32(s_host_mem + ea);
}

static int host_wait(void *user, uint32_t ea, uint32_t last)
{
   (void)user; (void)ea; (void)last;
   s_host_waits++;
   return 1;
}

static uint32_t s_put_at[2], s_put_size[2];
static unsigned s_puts;

static int s_put_fenced[2];

static void host_put(void *user, uint32_t ea, const void *data, uint32_t size, int fenced)
{
   (void)user;
   if (s_puts < 2)
      s_put_fenced[s_puts] = fenced;
   memcpy(s_host_mem + ea, data, size);
   if (s_puts < 2)
   {
      s_put_at[s_puts]   = ea;
      s_put_size[s_puts] = size;
   }
   s_puts++;
}

static uint32_t some_word(void)
{
   return ((uint32_t)next_byte() << 24) | ((uint32_t)next_byte() << 16) | ((uint32_t)next_byte() << 8) | next_byte();
}

/* Memory for an allocation: the shared buffer and six SPUs' rings of the
 * test's making (some SPUs with no ring, rings near full and wrapping,
 * consumers last seen and as they move), or space given directly */
static void allocate_setup(unsigned spu)
{
   const uint32_t shared_at = 0x40000 + (next_byte() % 64) * 128u;
   const uint32_t shared_size = (next_byte() % 64) * 128u;
   unsigned i, k;

   memset(s_mem, 0, MEM_SIZE);
   s_control = next_byte() % 8 ? CONTROL_AT : 0x30000u | 2u | (next_byte() & 1u);

   set_mem32(s_mem + CONTROL_AT + 0,  shared_at);
   set_mem32(s_mem + CONTROL_AT + 4,  0xc0000000u + shared_at + (next_byte() % 8) * 16u);
   set_mem32(s_mem + CONTROL_AT + 8,  shared_at + shared_size);
   set_mem32(s_mem + CONTROL_AT + 12, shared_at + (shared_size ? (next_byte() % (shared_size / 128 + 1)) * 128u : 0));
   set_mem32(s_mem + CONTROL_AT + 16, next_byte() & 1);
   set_mem32(s_mem + CONTROL_AT + 20, (next_byte() % 4) * 128u);
   for (k = 0; k < 6; k++)
   {
      uint8_t *slot = s_mem + CONTROL_AT + 128 + k * 128;
      const uint32_t begin = 0x80000 + k * 0x10000u;
      const uint32_t size  = next_byte() % 4 ? (1 + next_byte() % 100) * 128u : 0;
      set_mem32(slot + 0,  begin);
      set_mem32(slot + 4,  0xd0000000u + begin + (next_byte() % 8) * 16u);
      set_mem32(slot + 8,  begin + size);
      set_mem32(slot + 12, begin + (size ? (next_byte() % (size / 128)) * 128u : 0));
      set_mem32(slot + 16, 1);
      set_mem32(slot + 20, LABELS_AT + k * 16);
      set_mem32(slot + 24, next_byte() % 3 ? begin + (next_byte() % (size / 128 + 1)) * 128u : 0);
      for (i = 28; i < 128; i++)
         slot[i] = next_byte();
   }

   /* Where the consumer is after each pause; in the end where the
    * producer is, which always leaves room */
   {
      const uint8_t *slot = s_mem + CONTROL_AT + 128 + spu * 128;
      const uint32_t begin = mem32(slot), end = mem32(slot + 8);
      s_label_at = LABELS_AT + spu * 16;
      for (i = 0; i < 7; i++)
         s_labels[i] = end > begin ? begin + (next_byte() % ((end - begin) / 128 + 1)) * 128u : 0;
      s_labels[7] = mem32(slot + 12);
      if (next_byte() % 3 == 0)
         s_labels[0] = s_labels[7];
   }
   s_interfere_at = next_byte() % 4;

}

/* One output allocation: the shared buffer and six SPUs' rings of the
 * test's making (some SPUs with no ring, rings near full and wrapping,
 * consumers last seen and as they move), or space given directly */
static void allocate(void)
{
   static const edge_geom_memory_t host = { NULL, host_get_line, host_put_line_reserved, host_put_line, host_get_word, host_wait, host_put };
   const unsigned spu = next_byte() % 6;
   const uint32_t bytes = (1 + next_byte() % 40) * (next_byte() & 1 ? 128u : 100u);
   uint8_t record[32];
   unsigned i;
   int got;

   allocate_setup(spu);
   memcpy(s_host_mem, s_mem, MEM_SIZE);

   for (i = 0; i < 32; i++)
      s_spu->ls[RECORD_AT + i] = record[i] = (uint8_t)(0xa0 + i);
   memset(s_spu->ls + CTX_AT, 0, 0x200);
   s_spu->ls[CTX_AT + 0x157] = 5;   /* the tag the job reads the consumer with */
   s_decrementer_reads = s_putllc = 0;
   s_reservation = 0;
   s_spu->rdch = mfc_rdch;
   s_spu->wrch = mfc_wrch;
   s_spu->gpr[5].w[0] = bytes;
   s_spu->gpr[6].w[0] = RECORD_AT;
   s_spu->gpr[7].w[0] = spu;
   TEST_CHECK(call_stage(s_build->entry_allocate, s_control));
   s_spu->rdch = no_rdch;
   s_spu->wrch = no_wrch;

   s_host_waits = s_host_putllc = s_host_reads = 0;
   s_reservation = 0;
   got = edge_geom_allocate(&host, s_control, bytes, spu, record);

   TEST_CHECK((uint32_t)got == s_spu->gpr[3].w[0]);
   TEST_CHECK(!memcmp(record, s_spu->ls + RECORD_AT, 32));
   TEST_CHECK(!memcmp(s_host_mem, s_mem, MEM_SIZE));
   TEST_CHECK(s_host_waits == s_decrementer_reads / s_build->wait_reads);
}

/* Whole jobs: main on the reference SPU with the MFC model, the
 * inputs where the job manager puts them; edge_geom_run on a copy of the
 * inputs and of memory. Every byte of memory must come out the same but
 * the indexes' padding and the arguments of the hole's last command */
#define JOB_CTX_AT  0x02f00
#define JOB_DESC_AT 0x02e00
#define IO_AT       0x20000
#define SCRATCH_AT  0x30000
#define HOLE_AREA   0xf0000

static edge_geom_scratch_t s_scratch;
static uint8_t s_fma_mem[MEM_SIZE];
static unsigned s_fma_drawn;
static int s_fma_ran;

static void put_f(uint8_t *p, float f)
{
   uint32_t u;
   memcpy(&u, &f, 4);
   set_mem32(p, u);
}

static void whole_job(void)
{
   static const edge_geom_memory_t host = { NULL, host_get_line, host_put_line_reserved, host_put_line, host_get_word, host_wait, host_put };
   static uint8_t copy[8][0x2000];
   static uint16_t decoded[0x1000];
   const unsigned skin = next_byte() % 7;
   const unsigned format = skin ? next_byte() % 2 : 0;
   const unsigned index_flavour = next_byte() % 3 == 0 ? 0 : 2 + (next_byte() & 1);
   const unsigned tables = skin == 0 ? 1 : skin <= 3 ? 3 : 2;
   const unsigned matrices = 1 + next_byte() % 12;
   const unsigned hole_quads = next_byte() % 3 ? 4 + next_byte() % 12 : next_byte() % 4;
   const unsigned spu = next_byte() % 6;
   unsigned triangles = 1 + next_byte() % 120, num_vertexes = 0, i, k, stride;
   uint32_t size[8], at, hole, total_in;
   uint8_t *in[8], *config;
   edge_geom_job_t job;
   int got;

   memset(size, 0, sizeof(size));

   /* Indexes first: they say how many vertexes there are */
   memset(copy[0], 0, sizeof(copy[0]));
   if (index_flavour)
   {
      do
      {
         size[0] = (uint32_t)index_stream(copy[0], triangles, next_byte() % 4, 0) + 2;
         TEST_CHECK(edge_geom_decompress_indexes(copy[0], size[0], triangles * 3, decoded));
         for (num_vertexes = 0, i = 0; i < triangles * 3; i++)
            num_vertexes = decoded[i] + 1u > num_vertexes ? decoded[i] + 1u : num_vertexes;
      } while (num_vertexes > 280 && (triangles = 1 + triangles / 2) != 0);
   }
   else
   {
      num_vertexes = 3 + next_byte() % 200;
      for (i = 0; i < triangles * 3; i++)
      {
         const unsigned v = (((unsigned)next_byte() << 8) | next_byte()) % num_vertexes;
         copy[0][i * 2] = (uint8_t)(v >> 8);
         copy[0][i * 2 + 1] = (uint8_t)v;
      }
      size[0] = triangles * 6;
   }

   /* Matrices: near the identity, so the model stays in view */
   size[2] = matrices * (format ? 64u : 48u);
   for (k = 0; k < matrices; k++)
   {
      for (i = 0; i < (format ? 16u : 12u); i++)
         put_f(copy[2] + k * (format ? 64 : 48) + i * 4, (i % 5 ? 0.0f : 1.0f) + some_float(-0.1f, 0.1f) + (i == 3 ? some_float(-0.3f, 0.3f) : 0.0f));
   }

   /* Vertexes: on a screen-sized spread in front of the eye, a few behind */
   stride = skin == 0 ? 12 : skin <= 3 ? 24 : 16;
   size[3] = ((num_vertexes + 3) & ~3u) * stride;
   for (i = 0; i < (num_vertexes + 3) / 4 * 4; i++)
   {
      uint8_t *v = copy[3] + i * stride;
      const float z = some_float(0.3f, 3.0f);
      put_f(v + 0, some_float(-1.2f, 1.2f) * z);
      put_f(v + 4, some_float(-1.2f, 1.2f) * z);
      put_f(v + 8, next_byte() % 24 ? z : -z);
      if (skin)
      {
         for (k = 0; k < 4; k++)
            v[12 + k] = (uint8_t)(next_byte() % matrices);
      }
      if (skin && skin <= 3)
      {
         for (k = 0; k < 4; k++)
         {
            const unsigned weight = k ? next_byte() * 16u : 0x7fffu - next_byte() * 32u;
            v[16 + k * 2]     = (uint8_t)(weight >> 8);
            v[16 + k * 2 + 1] = (uint8_t)weight;
         }
      }
   }

   /* The view (to the context's +0xD0): scissor, depth range, w = z,
    * viewport, how the screen is sampled */
   size[6] = 0x80;
   memset(copy[6], 0, 0x80);
   copy[6][4] = 0x05;
   copy[6][6] = 0x02;
   copy[6][7] = 0xd0;
   put_f(copy[6] + 0x08, 0.0f);
   put_f(copy[6] + 0x0c, 1.0f);
   for (k = 0; k < 16; k++)
      put_f(copy[6] + 0x10 + k * 4, k == 0 || k == 5 || k == 10 || k == 14 ? 1.0f : 0.0f);
   put_f(copy[6] + 0x50, 640.0f);
   put_f(copy[6] + 0x54, -360.0f);
   put_f(copy[6] + 0x58, 0.5f);
   put_f(copy[6] + 0x60, 640.0f);
   put_f(copy[6] + 0x64, 360.0f);
   put_f(copy[6] + 0x68, 0.5f);
   copy[6][0x70] = (uint8_t)(next_byte() % 7);

   /* The configuration */
   size[7] = 16;
   config = copy[7];
   memset(config, 0, 16);
   config[0] = (uint8_t)(0x80 | tables);
   config[1] = (uint8_t)hole_quads;
   config[6] = (uint8_t)((index_flavour << 4) | skin);
   config[7] = (uint8_t)format;
   config[8] = (uint8_t)(num_vertexes >> 8);
   config[9] = (uint8_t)num_vertexes;
   config[10] = (uint8_t)((triangles * 3) >> 8);
   config[11] = (uint8_t)(triangles * 3);

   /* Memory and the output buffers: as for the allocation test */
   allocate_setup(spu);
   hole = HOLE_AREA + (next_byte() % 16) * 16;
   for (i = 0; i < 0x2000; i++)
      s_mem[HOLE_AREA + i] = next_byte();
   memcpy(s_host_mem, s_mem, MEM_SIZE);

   /* The job's: inputs one after another from the I/O buffer */
   memset(s_spu->ls + IO_AT, 0, 0x10000);
   memset(s_spu->ls + JOB_DESC_AT, 0, 0x100);
   memset(s_spu->ls + JOB_CTX_AT, 0, 0x100);
   at = IO_AT;
   for (i = 0; i < 8; i++)
   {
      in[i] = s_spu->ls + at;
      memcpy(in[i], copy[i], size[i]);
      spu_ref_set_ls32(s_spu, JOB_DESC_AT + 0x30 + i * 8, size[i]);
      spu_ref_set_ls32(s_spu, JOB_DESC_AT + 0x34 + i * 8, 0x80000000u + i * 0x10000u);
      at += (size[i] + 15) & ~15u;
   }
   total_in = at - IO_AT;
   s_spu->ls[JOB_DESC_AT + 0x0b] = 64;
   spu_ref_set_ls32(s_spu, JOB_DESC_AT + 0x14, total_in);
   s_spu->ls[JOB_DESC_AT + 0x1e] = 0x08;   /* 0x800 quadwords of scratch */
   spu_ref_set_ls32(s_spu, JOB_DESC_AT + 0x70, s_control);
   spu_ref_set_ls32(s_spu, JOB_DESC_AT + 0x74, hole);
   spu_ref_set_ls32(s_spu, JOB_DESC_AT + 0x78, next_byte() % 4);
   spu_ref_set_ls32(s_spu, JOB_DESC_AT + 0x7c, ((uint32_t)next_byte() << 24) | (next_byte() % 4 ? 0 : next_byte()));
   for (k = 0; k < 12; k++)
      put_f(s_spu->ls + JOB_DESC_AT + 0x80 + k * 4, k % 5 ? 0.0f : 1.0f);
   spu_ref_set_ls32(s_spu, JOB_CTX_AT + 0x00, IO_AT);
   spu_ref_set_ls32(s_spu, JOB_CTX_AT + 0x20, SCRATCH_AT);
   spu_ref_set_ls32(s_spu, JOB_CTX_AT + 0x24, 5);
   s_spu->ls[0x1c8] = 0; s_spu->ls[0x1c9] = 0; s_spu->ls[0x1ca] = 0; s_spu->ls[0x1cb] = (uint8_t)spu;

   /* The host's: the same inputs, its own copy */
   memset(&job, 0, sizeof(job));
   for (i = 0; i < 8; i++)
   {
      job.input[i]      = size[i] ? copy[i] : NULL;
      job.input_size[i] = size[i];
   }
   job.control = s_control;
   job.hole    = hole;
   job.cull    = spu_ref_ls32(s_spu, JOB_DESC_AT + 0x78);
   job.offset  = spu_ref_ls32(s_spu, JOB_DESC_AT + 0x7c);
   job.model   = s_spu->ls + JOB_DESC_AT + 0x80;
   job.spu     = spu;

   /* The job with the game patch "Geometry Jobs Cull Back Faces": the host
    * culls as a PS3 does (see the triangle culling test) */
   {
      static const uint8_t fixed_word[4] = { 0x41, 0x1f, 0xc0, 0x46 };
      memcpy(s_spu->ls + JOB_AT + s_build->cull_join_constant, fixed_word, 4);
   }
   s_decrementer_reads = s_putllc = 0;
   s_reservation = 0;
   s_spu->rdch = mfc_rdch;
   s_spu->wrch = mfc_wrch;
   s_spu->pc = JOB_AT + s_build->entry_main;
   s_spu->gpr[0].w[0] = RETURN_AT;
   s_spu->gpr[1].w[0] = 0x3f000;
   s_spu->gpr[3].w[0] = JOB_CTX_AT;
   s_spu->gpr[4].w[0] = JOB_DESC_AT;
   TEST_CHECK(spu_ref_run(s_spu, RETURN_AT, 100000000) == SPU_REF_RETURNED);
   s_spu->rdch = no_rdch;
   s_spu->wrch = no_wrch;
   memcpy(s_spu->ls + JOB_AT + s_build->cull_join_constant, s_job + s_build->cull_join_constant, 4);

   /* The build for hosts with FMA, where the test's host has it, on its
    * own copy of memory: the same as the build as it is, to the byte */
#if defined(__x86_64__) || defined(__i386__)
   if (__builtin_cpu_supports("fma"))
   {
      static uint8_t plain_mem[MEM_SIZE];
      static unsigned turn;
      edge_geom_job_t fma_job = job;
      /* Every other job with the 16-wide transform, where the host has it */
      edge_geom_host_avx512 = __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512vl")
         && __builtin_cpu_supports("avx512dq") && __builtin_cpu_supports("avx512bw") && (turn++ & 1);
      memcpy(plain_mem, s_host_mem, MEM_SIZE);
      s_host_waits = s_host_putllc = s_host_reads = 0;
      s_reservation = 0;
      s_puts = 0;
      TEST_CHECK(edge_geom_run_fma(&fma_job, &host, &s_scratch));
      memcpy(s_fma_mem, s_host_mem, MEM_SIZE);
      memcpy(s_host_mem, plain_mem, MEM_SIZE);
      s_fma_drawn = fma_job.drawn;
      s_fma_ran = 1;
   }
#endif
   s_host_waits = s_host_putllc = s_host_reads = 0;
   s_reservation = 0;
   s_puts = 0;
   got = edge_geom_run(&job, &host, &s_scratch);
   if (s_fma_ran)
   {
      TEST_CHECK(!memcmp(s_fma_mem, s_host_mem, MEM_SIZE) && s_fma_drawn == job.drawn);
      s_fma_ran = 0;
   }
   TEST_CHECK(got);
   if (!got)
      return;

   /* What is left unspecified: the indexes' padding to 16 bytes and the
    * arguments of the hole's last command (the job's own leftovers) */
   TEST_CHECK(s_puts == 1 || s_puts == 2);
   if (s_puts)
   {
      const unsigned n = hole_quads ? hole_quads * 4 : 1;
      unsigned at = 0, drawn = 0, ended = 0;
      TEST_CHECK(s_put_fenced[s_puts - 1] && s_put_at[s_puts - 1] == hole && s_put_size[s_puts - 1] == n * 4);
      /* Walk the commands: the indexes the draws take, and the
       * do-nothing command at the end, whose arguments are the job's
       * leftovers */
      while (at < n)
      {
         const uint32_t header = mem32(s_host_mem + hole + at * 4);
         const unsigned args = (header >> 18) & 0x7ff;
         if ((header & 0xffff) == 0x100 && at + 1 + args == n)
         {
            memcpy(s_host_mem + hole + (at + 1) * 4, s_mem + hole + (at + 1) * 4, args * 4);
            break;
         }
         if ((header & 0xffff) == 0x1808 && args == 1 && at + 1 < n && !mem32(s_host_mem + hole + (at + 1) * 4))
            ended = 1;
         if ((header & 0xffff) == 0x1824)
         {
            for (k = 0; k < args && at + 1 + k < n; k++)
               drawn += (mem32(s_host_mem + hole + (at + 1 + k) * 4) >> 24) + 1;
         }
         at += header ? 1 + args : 1;
      }
      if (s_puts == 2)
      {
         /* The indexes: in a put of 16-byte multiples before the hole;
          * past the last drawn, the job's leftovers */
         TEST_CHECK(!s_put_fenced[0] && s_put_size[0] == ((job.drawn * 2 + 15) & ~15u));
         TEST_CHECK(!ended || drawn == job.drawn);
         memcpy(s_host_mem + s_put_at[0] + job.drawn * 2, s_mem + s_put_at[0] + job.drawn * 2, s_put_size[0] - job.drawn * 2);
      }
   }

   TEST_CHECK(!memcmp(s_host_mem, s_mem, MEM_SIZE));
   if (memcmp(s_host_mem, s_mem, MEM_SIZE))
   {
      for (i = 0; i < MEM_SIZE && s_host_mem[i] == s_mem[i]; i++)
         ;
      printf("  first difference at %x (hole %x, %u quads; puts %u; skin %u index flavour %u cull %u)\n",
            i, hole, hole_quads, s_puts, skin, index_flavour, job.cull);
   }
}

int main(void)
{
   const char *path = getenv("EDGE_GEOM_EBOOT");
   static const unsigned counts[] = { 1, 2, 3, 4, 5, 8, 9, 31, 64, 250 };
   size_t len = 0;
   uint8_t *file;
   unsigned flavour, c;

   if (!path || !*path)
   {
      printf("test_edge_geom: skipped (EDGE_GEOM_EBOOT is not set)\n");
      return 0;
   }

   file = test_read_file(path, &len);
   TEST_CHECK(file != NULL && len >= s_build->file_offset + s_build->size);
   if (!file || len < s_build->file_offset + s_build->size)
      return 1;
   s_job = file + s_build->file_offset;
   TEST_CHECK(memcmp(s_job + 0x30, "JOBCRT", 6) == 0);

   s_spu = (spu_ref_t*)malloc(sizeof(*s_spu));
   if (!s_spu)
      return 1;
   TEST_CHECK(start_job());

   /* The vertex input: every layout it has, counts on and off its two- and
    * four-vertex steps, bytes of any value and floats of a model's size */
   for (flavour = 0; flavour <= 6; flavour++)
   {
      for (c = 0; c < sizeof(counts) / sizeof(counts[0]); c++)
      {
         vertex_input(counts[c], flavour, 0);
         vertex_input(counts[c], flavour, 1);
      }
   }

   /* The packed layout: without skinning, and with every size of bone
    * number and every number of bones the job takes */
   for (c = 0; c < sizeof(counts) / sizeof(counts[0]); c++)
   {
      unsigned bits, bones_each;

      packed_input(counts[c], 0, 0, 0);

      for (bits = 0; bits <= 8; bits++)
      {
         for (bones_each = 1; bones_each <= 4; bones_each++)
         {
            if (bones_each >= 2)
               packed_input(counts[c], 1 + bits % 3, bits, bones_each);
            packed_input(counts[c], 4 + bits % 3, bits, bones_each);
         }
      }
   }

   /* Skinning: the six flavours (three with up to four bones and weights,
    * three with one bone), matrices as rows (three and four) and in the
    * job's own form, one matrix and many */
   for (c = 0; c < sizeof(counts) / sizeof(counts[0]); c++)
   {
      static const unsigned formats[] = { 0, 1, 3 };
      unsigned f;

      for (flavour = 1; flavour <= 6; flavour++)
      {
         for (f = 0; f < 3; f++)
         {
            skin(counts[c], flavour, formats[f], 1);
            skin(counts[c], flavour, formats[f], 37);
         }
      }
   }

   /* Index decompression: both compressed flavours, a triangle to 400,
    * every width of delta the host takes */
   {
      static const unsigned triangle_counts[] = { 1, 2, 3, 5, 8, 13, 21, 40, 77, 134, 200, 400 };
      unsigned width, round;

      for (c = 0; c < sizeof(triangle_counts) / sizeof(triangle_counts[0]); c++)
      {
         for (width = 0; width <= 15; width++)
         {
            for (round = 0; round < 3; round++)
               indexes(triangle_counts[c], width, 2 + (round & 1));
         }
      }
   }

   /* The culling transform: a vertex to 300; plain, hard, and on the edges */
   for (c = 0; c < 240; c++)
      cull_transform(1 + (((unsigned)next_byte() << 8) | next_byte()) % 300, c % 4);

   /* Triangle culling: every mode (and two the job has no meaning for),
    * every way of sampling, both windings; the job with the game patch's
    * instruction, and as the game has it */
   {
      unsigned mode, samples, round;
      for (mode = 0; mode <= 5; mode++)
      {
         for (samples = 0; samples <= 6; samples++)
         {
            for (round = 0; round < 30; round++)
               cull(mode, samples, round & 3, round % 5, round < 20);
         }
      }
   }

   /* The offset and the output size: counts 0 to 70, and some long ones */
   for (c = 0; c <= 70; c++)
      offset_indexes(c);
   for (c = 0; c < 20; c++)
      offset_indexes(3 * (1 + next_byte() % 0xff) * 3);

   /* The output allocation */
   for (c = 0; c < 1500; c++)
      allocate();

   /* Whole jobs */
   for (c = 0; c < 400; c++)
      whole_job();

   free(s_spu);
   free(file);
   if (test_failures)
      return 1;
   printf("test_edge_geom: ok\n");
   return 0;
}
