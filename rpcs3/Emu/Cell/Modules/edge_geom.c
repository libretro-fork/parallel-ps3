/* The EDGE geometry SPURS job, for the host (edge_geom.h). C89. */

#include "edge_geom.h"

#include <string.h>

/* One rounding for a multiply and add, as the SPU has it and as the
 * core's compiled SPU code has it on a host with FMA */
extern float fmaf(float x, float y, float z);

const edge_geom_build_t edge_geom_build_dark_souls =
{
   "Dark Souls (BLES01765)",
   0x16dc780, 0xac60,
   0x00e0, 0x010c,
   0x7388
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
         pos[v * 4 + k].f = fmaf((float)(((unsigned)src[k * 2] << 8) | src[k * 2 + 1]), scale[k], bias[k]);
      pos[v * 4 + 3].f = fmaf(0.0f, scale[3], bias[3]);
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
            weights[v * 4 + k].f = fmaf((float)(x >= 0x8000 ? x - 0x10000 : x), weight_scale, weight_bias);
         }
      }
   }

   return 1;
}
