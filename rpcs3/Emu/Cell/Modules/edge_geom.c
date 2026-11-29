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

int edge_geom_ds_vertex_input(edge_geom_t *g, const uint8_t *in)
{
   /* (2 x + 1) / 65535 for a signed halfword x, as the job's two constants */
   const float weight_scale = float_of(0x38000080u);
   const float weight_bias  = float_of(0x37800080u);
   const unsigned flavour = g->config[6] & 15;
   edge_geom_cell_t *pos, *bones = NULL, *weights = NULL;
   unsigned stride, count, v, k;

   if (g->config[2] == 0xfe || flavour > 6)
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
