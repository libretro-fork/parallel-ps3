/* The native EDGE geometry job (edge_geom.c) built for x86 hosts with
 * FMA: its multiply-adds the host's instruction, inline, where the build
 * as it is calls the C library's fmaf (done in software where the build
 * does not assume FMA). Its public functions are the same ones with _fma
 * after the name; edge_geom_run_fma is the one to call, on a host with
 * FMA3 only. C89. */

#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)

#if defined(__clang__)
#pragma clang attribute push (__attribute__((target("fma,avx"))), apply_to = function)
#elif defined(__GNUC__)
#pragma GCC target("fma,avx")
#endif

#define EDGE_GEOM_FMA_BUILD
#define edge_geom_build_dark_souls     edge_geom_build_dark_souls_fma
#define edge_geom_begin                edge_geom_begin_fma
#define edge_geom_table_cells          edge_geom_table_cells_fma
#define edge_geom_ds_vertex_input      edge_geom_ds_vertex_input_fma
#define edge_geom_skin                 edge_geom_skin_fma
#define edge_geom_decompress_indexes   edge_geom_decompress_indexes_fma
#define edge_geom_cull_transform       edge_geom_cull_transform_fma
#define edge_geom_cull_triangles       edge_geom_cull_triangles_fma
#define edge_geom_offset_indexes       edge_geom_offset_indexes_fma
#define edge_geom_index_output_size    edge_geom_index_output_size_fma
#define edge_geom_allocate             edge_geom_allocate_fma
#define edge_geom_run                  edge_geom_run_fma

#include "edge_geom.c"

#if defined(__clang__)
#pragma clang attribute pop
#endif

#else

/* No such build off x86: edge_geom.c's fmaf is the host's instruction */
typedef int edge_geom_fma_unused;

#endif
