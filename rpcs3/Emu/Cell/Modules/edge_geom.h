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
   uint32_t entry_cull_transform; /* the culling transform (called with the context) */
   uint32_t entry_cull;           /* triangle culling (context, mode, 0) */
   uint32_t cull_join_constant;   /* the instruction "Geometry Jobs Cull Back Faces" replaces */
   uint32_t entry_offset_indexes; /* (context, offset, count) */
   uint32_t entry_index_size;     /* (context, count) */
   uint32_t entry_allocate;       /* (context, control, bytes, record, SPU) */
   unsigned wait_reads;           /* decrementer reads in the allocation's pause */
   uint32_t entry_main;           /* main (job context, descriptor) */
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

/* The culling transform: every position of the batch to the screen, with
 * the sides of the view it is outside of. @view is the 0xA0 bytes at the
 * job's context +0xA0, big-endian as the job has them:
 *   +0x00  the model's matrix, three rows of four floats
 *   +0x30  the scissor: x, y, width, height (halfwords; x + width and
 *          y + height wrap at 16 bits, as the job's do)
 *   +0x38  the two ends of the depth range (floats, either order)
 *   +0x40  the view and projection matrix, four rows of four floats
 *   +0x80  the viewport's scale (x, y, z; a fourth float unused)
 *   +0x90  the viewport's offset (the same)
 * @out takes four cells a vertex, the count rounded up to four vertexes
 * (the job writes that many, to the table after the last the
 * configuration counts): x and y on the screen, the flags, and zero.
 * The flags: 0x80 right of the scissor, 0x40 left of it, 0x20 and 0x10
 * past it in y, 0x08 past the far end of the depth range and 0x04 before
 * the near end, 0x02 in front of the eye (w above zero). The positions'
 * fourth cells are not read.
 *
 * The arithmetic is the job's, operation for operation: the rows of the
 * two matrices joined by multiply-adds, each clip value three
 * multiply-adds from the row's last element, the division by w a
 * reciprocal (the SPU's estimate, one step of Newton's) with w's sign
 * taken back out, and the viewport one multiply-add. */
void edge_geom_cull_transform(const edge_geom_t *g, const uint8_t *view, edge_geom_cell_t *out);

/* Triangle culling: the triangles of @indexes (three a triangle, @count
 * indexes) that cannot be seen are taken out, the rest moved up in their
 * order; returns how many indexes are left. @screen is what
 * edge_geom_cull_transform made. @mode is the word the job is given for
 * the stage (its descriptor +0x78): 0 nothing is culled; 1 the triangles
 * outside the view and those too small to be drawn; 2 and 3 also those
 * facing away, 3 with the winding the other way round from 2 (and the
 * configuration's index flavours 0 and 2 the other way round from 1 and
 * 3); anything above 3 leaves none, as in the job. @samples is the byte
 * at the job's context +0x140 (+0x70 of the view's buffer): how the
 * screen is sampled.
 *
 * A triangle goes when its three corners are outside the same side of
 * the view (any of the transform's flags 0xFC on all three). The other
 * two tests are made only when all three are in front of the eye and
 * none is before the near end of the depth range:
 * - facing away: twice the signed area on the screen above zero;
 * - too small: with @samples other than 5, the corners' x, or their y,
 *   all round to the same whole number (of half pixels with @samples 3
 *   and 4); with 5, the box around the triangle, in quarter pixels, does
 *   not reach a sampling place from where it starts.
 *
 * FACING AWAY, AND THE CORE: with @samples other than 5 the job joins
 * its tests with a float multiply-subtract on all-ones masks, which on a
 * PS3 comes out as "any of them" because the SPU has no infinity. The
 * core's compiled SPU code at its usual float setting gives infinity
 * there, whose lowest bit - the one the job looks at - is clear: no
 * triangle is ever culled for facing away, on this core or on RPCS3.
 * This function does what the PS3 does. The game patch "Geometry Jobs
 * Cull Back Faces" changes one constant of the job so that its own code
 * comes out as on a PS3 too, and it is against the job patched so that
 * the tests compare.
 *
 * One more thing kept as the job has it: with @samples 5 the two bits
 * meant to be the quarter pixel the box starts at in y are taken from
 * the next triangle of each four, sixteen bits up (so they are 0, or 3
 * for a negative y); past the last triangle they are taken as 0 here,
 * where the job reads whatever follows the indexes. */
unsigned edge_geom_cull_triangles(const edge_geom_t *g, const edge_geom_cell_t *screen,
      uint16_t *indexes, unsigned count, unsigned mode, unsigned samples);

/* The second stage after culling (job 0x5C08): @offset (the job
 * descriptor's word at +0x7C; its low 16 bits) added to every index, so
 * the indexes point into where the batch's vertexes will be in the
 * output. As the job does it: sixteen indexes at a time it adds to each
 * pair as one 32-bit number, so a second index that goes past 0xFFFF
 * carries one into the first of its pair; the rest one by one, with no
 * carry. */
void edge_geom_offset_indexes(uint16_t *indexes, unsigned count, unsigned offset);

/* The bytes the indexes take in the output (job 0x7FF8): the count
 * rounded up to eight, two bytes each, rounded up to 128. */
unsigned edge_geom_index_output_size(unsigned count);

/* Memory of the PS3 the output allocation works on, by effective
 * address. The lines are 128 bytes on 128. */
typedef struct edge_geom_memory
{
   void *user;
   /* The line at @ea, reserved (GETLLAR) */
   void (*get_line)(void *user, uint32_t ea, uint8_t *line);
   /* Written only if the line has not changed since get_line (PUTLLC):
    * 1 written, 0 not */
   int (*put_line_reserved)(void *user, uint32_t ea, const uint8_t *line);
   /* Written whatever (PUTLLUC) */
   void (*put_line)(void *user, uint32_t ea, const uint8_t *line);
   /* The big-endian word at @ea (a GET of 4 bytes) */
   uint32_t (*get_word)(void *user, uint32_t ea);
   /* The ring is full and the job pauses (2400 reads of its decrementer)
    * before it reads the consumer's word at @ea again; @last is what it
    * read. 1 to go on; 0 to give up (the emulator is stopping): the
    * allocation then fails, as with no room */
   int (*wait)(void *user, uint32_t ea, uint32_t last);
   /* @size bytes written at @ea (a PUT; with @fenced, after every PUT
    * before it, as the job's PUTF). @size is 16-byte multiples, or for
    * the hole the hole's size (4, or a multiple of 16) */
   void (*put)(void *user, uint32_t ea, const void *data, uint32_t size, int fenced);
} edge_geom_memory_t;

/* Output space for a batch (job 0x1F28): @bytes (the batch's size, the
 * job descriptor's word at +0x70 is @control) for the SPU numbered @spu.
 * @record is the job's 32-byte result: +0 where the space is, +4 the same
 * as the graphics chip addresses it, +8 its location (main or local
 * memory), +12 its end, +16 the ring consumer's address (0 when not from
 * the ring), byte +20 1 when the ring wrapped round, +21 0; bytes not
 * listed are left as they were. 1 when there is space.
 *
 * @control with bit 1 set is the space itself (the job writes there with
 * no ring): bit 0 its location. Otherwise it is the address of a line of
 * the buffer all SPUs share - +0 its start, +4 the same for the graphics
 * chip, +8 its end, +12 how far it is taken, +16 its location, +20 how
 * much did not fit - and after it, a line for each SPU's ring: +0 start,
 * +4 for the graphics chip, +8 end, +12 how far it is written (the
 * producer), +16 location, +20 the address of the word the graphics chip
 * moves on as it reads (the consumer), +24 the consumer as last read.
 *
 * As the job: an SPU whose ring starts where it ends takes only from the
 * shared buffer. Otherwise the ring is tried first, with the consumer as
 * last read and then as read again; then the shared buffer; and when
 * neither has room, the ring again, waiting for the consumer to move. A
 * batch bigger than half the ring never comes from the ring. */
int edge_geom_allocate(const edge_geom_memory_t *m, uint32_t control, uint32_t bytes,
      unsigned spu, uint8_t *record);

/* The largest batch edge_geom_run takes; a bigger one is declined (the
 * job's local storage could not hold one much bigger) */
#define EDGE_GEOM_MAX_VERTEXES 2048
#define EDGE_GEOM_MAX_INDEXES  0x6000
#define EDGE_GEOM_MAX_MATRICES 256
#define EDGE_GEOM_MAX_HOLE     (255 * 4)

/* One job, as the SPURS job manager hands it over */
typedef struct edge_geom_job
{
   const uint8_t *input[8];   /* the DMA list's buffers, as loaded; each readable 16 bytes past its size,
                               * as the job's are in its local storage (the index stream is read up to
                               * two bytes past, and the vertexes up to three vertexes past, as the job does) */
   uint32_t input_size[8];
   uint32_t control;          /* descriptor +0x70: the output buffers */
   uint32_t hole;             /* +0x74: the hole in the command buffer */
   uint32_t cull;             /* +0x78: the culling mode */
   uint32_t offset;           /* +0x7C: added to the indexes */
   const uint8_t *model;      /* +0x80: the model's matrix, three rows */
   unsigned spu;              /* the SPU it runs on */
   unsigned drawn;            /* out: the indexes drawn (0 for none) */
   unsigned declined;         /* out: EDGE_GEOM_DECLINED_*, why the job was not done */
} edge_geom_job_t;

/* Why edge_geom_run did not do a job */
#define EDGE_GEOM_DECLINED_NOT           0  /* it did */
#define EDGE_GEOM_DECLINED_INPUTS        1  /* an input missing or short */
#define EDGE_GEOM_DECLINED_TABLES        2  /* more than four uniform tables */
#define EDGE_GEOM_DECLINED_VERTEXES      3  /* more vertexes than EDGE_GEOM_MAX_VERTEXES */
#define EDGE_GEOM_DECLINED_INDEXES       4  /* more indexes than EDGE_GEOM_MAX_INDEXES */
#define EDGE_GEOM_DECLINED_HOLE          5  /* the hole not on 16 bytes, or too big */
#define EDGE_GEOM_DECLINED_VERTEX_INPUT  6  /* a vertex layout not done here */
#define EDGE_GEOM_DECLINED_MATRICES      7  /* more matrices than EDGE_GEOM_MAX_MATRICES */
#define EDGE_GEOM_DECLINED_SKINNING      8  /* a skinning not done here (matrix format 2, ...) */
#define EDGE_GEOM_DECLINED_INDEX_STREAM  9  /* the index input refused */
#define EDGE_GEOM_DECLINED_INDEX_RANGE   10 /* an index past the vertexes */
#define EDGE_GEOM_DECLINED_COUNT         11

/* Everything a job works in, the caller's (about 600 KB: keep one per
 * thread, made once) */
typedef struct edge_geom_scratch
{
   edge_geom_cell_t tables[5 * 4 * EDGE_GEOM_MAX_VERTEXES];
   edge_geom_cell_t screen[4 * EDGE_GEOM_MAX_VERTEXES];
   float matrices[12 * EDGE_GEOM_MAX_MATRICES];
   uint16_t indexes[EDGE_GEOM_MAX_INDEXES];
   uint32_t hole[EDGE_GEOM_MAX_HOLE];
} edge_geom_scratch_t;

/* The whole job (Dark Souls' main, 0x5410) for the host: the vertexes
 * unpacked and skinned, the triangles decompressed, culled and moved to
 * the batch's place, the indexes put in the output space and the draw
 * commands into the hole in the command buffer - or, when no triangle is
 * left or there is no space, the hole filled with a command that does
 * nothing. Inputs: 0 the indexes, 2 the matrices, 3 the vertexes, 6 the
 * view (0x80 bytes), 7 the configuration.
 *
 * What it writes, through @m: the indexes, padded with zeros to 16 bytes
 * (the job pads with leftovers of its own), the output buffers' lines as
 * edge_geom_allocate, and the whole hole, fenced after the indexes; the
 * arguments of the do-nothing command at the hole's end are zeros (the
 * job's are whatever its local storage held; the graphics chip skips
 * them).
 *
 * 1 when done; 0 when the job is one this does not take (more than the
 * limits above, a stage not done here, the job's own stops), with
 * nothing written. */
int edge_geom_run(edge_geom_job_t *job, const edge_geom_memory_t *m, edge_geom_scratch_t *scratch);

/* For the build for x86 hosts with FMA3: set to 1 where the host has
 * AVX-512 (F, VL, DQ and BW), and the transform for culling is done 16
 * vertexes at a time (edge_geom_avx512.c) */
extern int edge_geom_host_avx512;

/* The culling transform's vertexes, 16 at a time: @setup as
 * edge_geom.c's cull_setup makes it. Only where the host has AVX-512 */
void edge_geom_transform_avx512(const float *setup, const edge_geom_cell_t *positions, unsigned vertexes, edge_geom_cell_t *out);

/* Triangle culling (edge_geom_cull_triangles), 16 triangles at a time:
 * @facing_sign the sign bit that turns the area for the mode and the
 * index flavour. Only where the host has AVX-512 */
unsigned edge_geom_cull_triangles_avx512(const edge_geom_cell_t *screen, uint16_t *indexes, unsigned count,
      unsigned mode, unsigned samples, uint32_t facing_sign);

/* The same built for x86 hosts with FMA3 (edge_geom_fma.c): the same
 * results, with the multiply-adds inline. Only on x86, and only to be
 * called where the host has FMA3 */
int edge_geom_run_fma(edge_geom_job_t *job, const edge_geom_memory_t *m, edge_geom_scratch_t *scratch);

/* Its stages, for the tests */
int edge_geom_begin_fma(edge_geom_t *g, const uint8_t *config, edge_geom_cell_t *storage);
int edge_geom_ds_vertex_input_fma(edge_geom_t *g, const uint8_t *in);
int edge_geom_skin_fma(edge_geom_t *g, const uint8_t *matrices, unsigned count, float *scratch);
void edge_geom_cull_transform_fma(const edge_geom_t *g, const uint8_t *view, edge_geom_cell_t *out);
unsigned edge_geom_cull_triangles_fma(const edge_geom_t *g, const edge_geom_cell_t *screen,
      uint16_t *indexes, unsigned count, unsigned mode, unsigned samples);

#ifdef __cplusplus
}
#endif

#endif
