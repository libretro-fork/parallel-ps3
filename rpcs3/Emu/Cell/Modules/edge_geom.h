/* The EDGE geometry SPURS job, for the host: what the SPU job does with a
 * model's vertexes and indexes for one draw (unpack, skin, cull, pack,
 * output), stage by stage, with the results the job's own code gives.
 * Made from Dark Souls' copy of the job (BLES01765: Sony's EDGE library
 * with From Software's own vertex input stage); another game's copy is to
 * be another edge_geom_build_t, not another implementation. See
 * rpcs3/libretro/docs/edge_geometry_job.md. Being written: the stages
 * here are the ones done so far. C89. */

#ifndef RPCS3_EDGE_GEOM_H
#define RPCS3_EDGE_GEOM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EDGE_GEOM_TABLES 16

/* What a uniform table was taken for (the job's own marks) */
#define EDGE_GEOM_TABLE_FREE      0
#define EDGE_GEOM_TABLE_POSITIONS 1
#define EDGE_GEOM_TABLE_SKIN_A    2
#define EDGE_GEOM_TABLE_SKIN_B    3

/* One of a vertex's four values in a uniform table: a float or a word */
typedef union edge_geom_cell
{
   float    f;
   uint32_t u;
} edge_geom_cell_t;

/* Which build of the job: where things are that differ between builds */
typedef struct edge_geom_build
{
   const char *name;
   /* Where the job binary is in the game's executable, for the tests that
    * compare with it, and its stages' entries in it */
   uint32_t file_offset;
   uint32_t size;
   uint32_t entry_start;        /* clears its data, relocates, calls main */
   uint32_t entry_main_call;    /* the call of main: the start-up is done */
   uint32_t entry_vertex_input;
   uint32_t entry_skin;         /* (the context, the matrices, how many) */
   uint32_t entry_indexes;      /* (the context, the index input) */
} edge_geom_build_t;

extern const edge_geom_build_t edge_geom_build_dark_souls;

/* The job's working state. The tables are the caller's memory: 16 bytes a
 * vertex, with the vertex count rounded up to 8, as the job has them. */
typedef struct edge_geom
{
   uint8_t           config[16];                    /* the job's configuration, as its input has it */
   unsigned          num_vertexes;                  /* from the configuration */
   unsigned          num_tables;                    /* from the configuration */
   edge_geom_cell_t *tables[EDGE_GEOM_TABLES];
   uint8_t           table_use[EDGE_GEOM_TABLES];   /* EDGE_GEOM_TABLE_* */
   edge_geom_cell_t *positions;                     /* the table the positions are in */
   edge_geom_cell_t *skin_a;                        /* the skinning stage's two */
   edge_geom_cell_t *skin_b;
} edge_geom_t;

/* The state for a job with the 16 bytes of @config, its tables @storage
 * (edge_geom_table_cells() cells for each table the configuration asks
 * for). 0 when the configuration asks for more tables than there are. */
int edge_geom_begin(edge_geom_t *g, const uint8_t *config, edge_geom_cell_t *storage);

/* The cells of one table for @num_vertexes */
size_t edge_geom_table_cells(unsigned num_vertexes);

/* Dark Souls' vertex input: the vertexes at @in unpacked into the first
 * free tables - positions, and for a skinned model its bone numbers and
 * weights. The layout is by the configuration's skinning flavour. As the
 * job does, it works on two or four vertexes at a time and reads that far
 * past the last (the input is followed by the job's other inputs). 1 when
 * done; 0 for an input the job itself stops at or when no
 * table is free. The layout is the packed one when the configuration's
 * input format is 0xFE. */
int edge_geom_ds_vertex_input(edge_geom_t *g, const uint8_t *in);

/* Skinning: each vertex's position through the matrix of its bone. @matrices
 * are the job's input as it is, @count of them, in the format the
 * configuration says (byte 7): 0 is three rows of four floats, 1 four rows
 * (the last unused), 3 and up the job's own form. @scratch is room for 12
 * floats a matrix. With one bone a vertex (flavours 4 to 6) the bone is
 * the low byte of the vertex's first bone word; with up to four (1 to 3)
 * the matrices of its four bone words are blended by its four weights. A
 * number past the last matrix reads what follows the matrices, as the job
 * does. Four vertexes at a time, as the job. 1 when done or when the job
 * does nothing (no skinning, no matrices, the configuration's flag 0x10);
 * 0 for what is not here yet (matrix format 2) and for a configuration
 * the job reports as an error (flags without 0x80).
 *
 * The job also transforms the tables it takes for normals and the like,
 * which in this game are the bone numbers and the weights themselves:
 * that is not done here (nothing after this stage has been found to read
 * them). */
int edge_geom_skin(edge_geom_t *g, const uint8_t *matrices, unsigned count, float *scratch);

/* The library's compressed triangle list, @count indexes (three a
 * triangle), into @out. The stream: a count of the values that are not in
 * sequence, a bias, the number of bytes of one-bit choices (halfwords),
 * the bits of a delta (a byte) and a byte unused; then the choices, a bit
 * for each value taken - 0 the next number in sequence, 1 a value given
 * as a delta; then two bits a triangle - 3 for three new values, 0 to 2 to
 * keep two corners of the triangle before and take one; then the deltas,
 * each added (less the bias) to the delta-given value eight before it.
 * All highest bit first. (The stream's form is as the White Knight
 * Chronicles 2 recompilation project's notes have it for that game's
 * build of the library, MIT; it is checked here against Dark Souls'.)
 * 1 when done; 0 for a stream that is short of what its header and
 * @count ask for within @size bytes, or whose deltas are wider than 15
 * bits. */
int edge_geom_decompress_indexes(const uint8_t *in, size_t size, unsigned count, uint16_t *out);

#ifdef __cplusplus
}
#endif

#endif
