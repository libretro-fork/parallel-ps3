/* A fragment stage's run on Vulkan (shader_runner.c), kept so that the same
 * stage can be run again elsewhere and held to it. C89. */

#ifndef SHADER_RUN_CASE_H
#define SHADER_RUN_CASE_H

#include <stddef.h>
#include <stdint.h>

/* What a run that came out SAME was made of, for the same stage to be run
 * again as Direct3D bytecode (shader_runner_d3d11.c) and held to what the
 * first module drew. */
#define SHADER_RUN_CASE_RESOURCES 64
#define SHADER_RUN_CASE_SEEDS     3
#define SHADER_RUN_CASE_BLOCK     16384u
#define SHADER_RUN_CASE_SIDE      8u

enum shader_run_case_kind
{
   SHADER_RUN_CASE_UNIFORM_BLOCK = 1, /* block: which of the blocks */
   SHADER_RUN_CASE_STORAGE_BLOCK,
   SHADER_RUN_CASE_TEXEL_BUFFER,      /* SHADER_RUN_CASE_BLOCK bytes, byte k = k * 13 + binding */
   SHADER_RUN_CASE_TEXTURE            /* as make_texture fills it from dim, depth, real and salt */
};

struct shader_run_case_resource
{
   uint8_t  kind;
   uint8_t  dim;          /* SPIR-V's: 0 1D, 1 2D, 2 3D, 3 cube */
   uint8_t  depth;
   uint8_t  real;         /* float, not integer, texels */
   uint8_t  multisampled;
   uint8_t  block;
   uint8_t  pad[2];
   uint32_t set, binding, count, salt;
};

struct shader_run_case
{
   int         valid;
   int         vertex;    /* a vertex stage's run: no vs, no targets, and
                             what was drawn is what transform feedback
                             captured of 4 vertices, 288 bytes each (the
                             position, then the output at location L at 16 +
                             16 * L; 0xee where nothing was written) */
   uint32_t    nattributes; /* a vertex stage's inputs from a vertex buffer */
   const char *vs;        /* the vertex stage it was drawn with, as GLSL */
   size_t      vs_len;
   uint32_t    color_count;
   uint8_t     out_kind[12]; /* per target: 0 no output, 1 float, 2 int, 3 uint */
   uint32_t    nresources, nblocks, has_push;
   struct shader_run_case_resource resources[SHADER_RUN_CASE_RESOURCES];
   /* per data set: the blocks' bytes one after another, the push constants,
    * and what was drawn (each target with an output, 16 bytes a pixel, then
    * depth as floats, then stencil as bytes; or what was captured) */
   uint8_t    *blocks[SHADER_RUN_CASE_SEEDS];
   uint8_t     push[SHADER_RUN_CASE_SEEDS][128];
   uint8_t    *drawn[SHADER_RUN_CASE_SEEDS];
   size_t      drawn_len;
};

#endif
