/* The Direct3D 12 renderer's pipelines: a vertex and a fragment program and
 * the state a draw is made in, as the one object Direct3D 12 wants of them.
 *
 * The state is the Direct3D 11 renderer's keys (d3d11_state.h: the
 * console's blend, depth, stencil and rasterizer state as it has them), and
 * what they are as Direct3D is asked of that renderer's module, so the two
 * renderers cannot differ in it. A pipeline is made once and found again by
 * its key. The table grows; no pipeline is let go of while the renderer
 * runs, as a list not yet run may draw with it.
 *
 * The renderer's thread alone. Windows only. C89. */

#ifndef RSX_D3D12_PIPELINE_H
#define RSX_D3D12_PIPELINE_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d12.h>

#include <stddef.h>
#include <stdint.h>

#include <boolean.h>

#include "../D3D11/d3d11_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* All of it is the key: to be zeroed whole before it is filled */
struct rsx_d3d12_pipeline_key
{
   uint64_t pipeline_vertex;      /* which programs: any numbers that name them */
   uint64_t pipeline_fragment;
   struct rsx_d3d11_blend_key  pipeline_blend;
   struct rsx_d3d11_depth_key  pipeline_depth;
   struct rsx_d3d11_raster_key pipeline_raster;
   uint32_t pipeline_formats[4];  /* the targets', DXGI_FORMAT; pipeline_blend.blend_targets of them */
   uint32_t pipeline_depth_format;/* DXGI_FORMAT_UNKNOWN: no depth buffer */
   uint8_t  pipeline_topology;    /* D3D12_PRIMITIVE_TOPOLOGY_TYPE */
   uint8_t  pipeline_samples;     /* 0 or 1: one */
   uint8_t  pipeline_strip_cut;   /* D3D12_INDEX_BUFFER_STRIP_CUT_VALUE: the index a strip starts over at */
   uint8_t  pipeline_unused;
};

struct rsx_d3d12_pipelines
{
   ID3D12Device        *pipelines_device;
   ID3D12RootSignature *pipelines_root;
   struct rsx_d3d12_pipeline_key *pipelines_keys;
   ID3D12PipelineState **pipelines_objects;
   uint32_t             pipelines_slots;   /* a power of two */
   uint32_t             pipelines_used;
   uint32_t             pipelines_refused; /* how many Direct3D did not make */
};

bool rsx_d3d12_pipelines_make(struct rsx_d3d12_pipelines *pipelines, ID3D12Device *device, ID3D12RootSignature *root);

/* The queue past every list that drew with them */
void rsx_d3d12_pipelines_free(struct rsx_d3d12_pipelines *pipelines);

/* The pipeline of key, made of the two programs' DXIL the first time. NULL
 * when Direct3D does not make it. */
ID3D12PipelineState *rsx_d3d12_pipeline(struct rsx_d3d12_pipelines *pipelines,
      const struct rsx_d3d12_pipeline_key *key,
      const void *vertex, size_t vertex_size, const void *fragment, size_t fragment_size);

#ifdef __cplusplus
}
#endif

#endif
