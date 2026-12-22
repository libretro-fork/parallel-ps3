/* The Direct3D 12 renderer's pipelines: see d3d12_pipeline.h. Windows only.
 * C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d12.h>

#include <stdlib.h>
#include <string.h>

#include "d3d12_pipeline.h"

/* The interface identifier, defined in libretro_d3d12_device.c */
EXTERN_C const GUID IID_ID3D12PipelineState;

static uint32_t rsx_d3d12_pipeline_hash(const struct rsx_d3d12_pipeline_key *key)
{
   const uint8_t *p = (const uint8_t*)key;
   uint32_t h = 2166136261u;
   size_t i;
   for (i = 0; i < sizeof(*key); i++)
      h = (h ^ p[i]) * 16777619u;
   return h;
}

static bool rsx_d3d12_pipelines_room(struct rsx_d3d12_pipelines *pipelines, uint32_t slots)
{
   struct rsx_d3d12_pipeline_key *keys = (struct rsx_d3d12_pipeline_key*)calloc(slots, sizeof(*keys));
   ID3D12PipelineState **objects       = (ID3D12PipelineState**)calloc(slots, sizeof(*objects));
   uint32_t i;

   if (!keys || !objects)
   {
      free(keys);
      free(objects);
      return false;
   }
   for (i = 0; i < pipelines->pipelines_slots; i++)
   {
      uint32_t at;
      if (!pipelines->pipelines_objects[i])
         continue;
      at = rsx_d3d12_pipeline_hash(&pipelines->pipelines_keys[i]) & (slots - 1);
      while (objects[at])
         at = (at + 1) & (slots - 1);
      keys[at]    = pipelines->pipelines_keys[i];
      objects[at] = pipelines->pipelines_objects[i];
   }
   free(pipelines->pipelines_keys);
   free(pipelines->pipelines_objects);
   pipelines->pipelines_keys    = keys;
   pipelines->pipelines_objects = objects;
   pipelines->pipelines_slots   = slots;
   return true;
}

bool rsx_d3d12_pipelines_make(struct rsx_d3d12_pipelines *pipelines, ID3D12Device *device, ID3D12RootSignature *root)
{
   memset(pipelines, 0, sizeof(*pipelines));
   if (!device || !root)
      return false;
   pipelines->pipelines_device = device;
   pipelines->pipelines_root   = root;
   if (!rsx_d3d12_pipelines_room(pipelines, 1024))
   {
      memset(pipelines, 0, sizeof(*pipelines));
      return false;
   }
   return true;
}

void rsx_d3d12_pipelines_free(struct rsx_d3d12_pipelines *pipelines)
{
   uint32_t i;
   for (i = 0; i < pipelines->pipelines_slots; i++)
      if (pipelines->pipelines_objects[i])
         ID3D12PipelineState_Release(pipelines->pipelines_objects[i]);
   free(pipelines->pipelines_keys);
   free(pipelines->pipelines_objects);
   memset(pipelines, 0, sizeof(*pipelines));
}

ID3D12PipelineState *rsx_d3d12_pipeline(struct rsx_d3d12_pipelines *pipelines,
      const struct rsx_d3d12_pipeline_key *key,
      const void *vertex, size_t vertex_size, const void *fragment, size_t fragment_size)
{
   D3D12_GRAPHICS_PIPELINE_STATE_DESC desc;
   D3D11_BLEND_DESC blend;
   D3D11_DEPTH_STENCIL_DESC depth;
   D3D11_RASTERIZER_DESC raster;
   ID3D12PipelineState *made = NULL;
   uint32_t at, i;

   if (!pipelines->pipelines_slots)
      return NULL;
   at = rsx_d3d12_pipeline_hash(key) & (pipelines->pipelines_slots - 1);
   while (pipelines->pipelines_objects[at])
   {
      if (!memcmp(&pipelines->pipelines_keys[at], key, sizeof(*key)))
         return pipelines->pipelines_objects[at];
      at = (at + 1) & (pipelines->pipelines_slots - 1);
   }

   /* The state as the Direct3D 11 renderer has it, in Direct3D 12's
    * structures: the same fields with the same values under other names */
   rsx_d3d11_state_blend_desc(&key->pipeline_blend, &blend);
   rsx_d3d11_state_depth_desc(&key->pipeline_depth, &depth);
   rsx_d3d11_state_raster_desc(&key->pipeline_raster, &raster);

   memset(&desc, 0, sizeof(desc));
   desc.pRootSignature     = pipelines->pipelines_root;
   desc.VS.pShaderBytecode = vertex;
   desc.VS.BytecodeLength  = vertex_size;
   desc.PS.pShaderBytecode = fragment;
   desc.PS.BytecodeLength  = fragment_size;
   desc.SampleMask         = 0xFFFFFFFFu;

   desc.BlendState.AlphaToCoverageEnable  = blend.AlphaToCoverageEnable;
   desc.BlendState.IndependentBlendEnable = blend.IndependentBlendEnable;
   for (i = 0; i < 8; i++)
   {
      D3D12_RENDER_TARGET_BLEND_DESC *to         = &desc.BlendState.RenderTarget[i];
      const D3D11_RENDER_TARGET_BLEND_DESC *from = &blend.RenderTarget[i];
      to->BlendEnable           = from->BlendEnable;
      to->SrcBlend              = (D3D12_BLEND)from->SrcBlend;
      to->DestBlend             = (D3D12_BLEND)from->DestBlend;
      to->BlendOp               = (D3D12_BLEND_OP)from->BlendOp;
      to->SrcBlendAlpha         = (D3D12_BLEND)from->SrcBlendAlpha;
      to->DestBlendAlpha        = (D3D12_BLEND)from->DestBlendAlpha;
      to->BlendOpAlpha          = (D3D12_BLEND_OP)from->BlendOpAlpha;
      to->LogicOp               = D3D12_LOGIC_OP_NOOP;
      to->RenderTargetWriteMask = from->RenderTargetWriteMask;
   }

   desc.RasterizerState.FillMode              = (D3D12_FILL_MODE)raster.FillMode;
   desc.RasterizerState.CullMode              = (D3D12_CULL_MODE)raster.CullMode;
   desc.RasterizerState.FrontCounterClockwise = raster.FrontCounterClockwise;
   desc.RasterizerState.DepthBias             = raster.DepthBias;
   desc.RasterizerState.DepthBiasClamp        = raster.DepthBiasClamp;
   desc.RasterizerState.SlopeScaledDepthBias  = raster.SlopeScaledDepthBias;
   desc.RasterizerState.DepthClipEnable       = raster.DepthClipEnable;
   desc.RasterizerState.MultisampleEnable     = raster.MultisampleEnable;

   desc.DepthStencilState.DepthEnable      = depth.DepthEnable;
   desc.DepthStencilState.DepthWriteMask   = (D3D12_DEPTH_WRITE_MASK)depth.DepthWriteMask;
   desc.DepthStencilState.DepthFunc        = (D3D12_COMPARISON_FUNC)depth.DepthFunc;
   desc.DepthStencilState.StencilEnable    = depth.StencilEnable;
   desc.DepthStencilState.StencilReadMask  = depth.StencilReadMask;
   desc.DepthStencilState.StencilWriteMask = depth.StencilWriteMask;
   desc.DepthStencilState.FrontFace.StencilFailOp      = (D3D12_STENCIL_OP)depth.FrontFace.StencilFailOp;
   desc.DepthStencilState.FrontFace.StencilDepthFailOp = (D3D12_STENCIL_OP)depth.FrontFace.StencilDepthFailOp;
   desc.DepthStencilState.FrontFace.StencilPassOp      = (D3D12_STENCIL_OP)depth.FrontFace.StencilPassOp;
   desc.DepthStencilState.FrontFace.StencilFunc        = (D3D12_COMPARISON_FUNC)depth.FrontFace.StencilFunc;
   desc.DepthStencilState.BackFace.StencilFailOp       = (D3D12_STENCIL_OP)depth.BackFace.StencilFailOp;
   desc.DepthStencilState.BackFace.StencilDepthFailOp  = (D3D12_STENCIL_OP)depth.BackFace.StencilDepthFailOp;
   desc.DepthStencilState.BackFace.StencilPassOp       = (D3D12_STENCIL_OP)depth.BackFace.StencilPassOp;
   desc.DepthStencilState.BackFace.StencilFunc         = (D3D12_COMPARISON_FUNC)depth.BackFace.StencilFunc;
   if (key->pipeline_depth_format == DXGI_FORMAT_UNKNOWN)
   {
      /* no depth buffer: nothing of it is tested or written */
      desc.DepthStencilState.DepthEnable   = FALSE;
      desc.DepthStencilState.StencilEnable = FALSE;
   }

   desc.PrimitiveTopologyType = (D3D12_PRIMITIVE_TOPOLOGY_TYPE)key->pipeline_topology;
   desc.IBStripCutValue       = (D3D12_INDEX_BUFFER_STRIP_CUT_VALUE)key->pipeline_strip_cut;
   desc.NumRenderTargets      = key->pipeline_blend.blend_targets > 4 ? 4 : key->pipeline_blend.blend_targets;
   for (i = 0; i < desc.NumRenderTargets; i++)
      desc.RTVFormats[i] = (DXGI_FORMAT)key->pipeline_formats[i];
   desc.DSVFormat        = (DXGI_FORMAT)key->pipeline_depth_format;
   desc.SampleDesc.Count = key->pipeline_samples > 1 ? key->pipeline_samples : 1;

   if (FAILED(ID3D12Device_CreateGraphicsPipelineState(pipelines->pipelines_device, &desc,
               &IID_ID3D12PipelineState, (void**)&made)) || !made)
   {
      pipelines->pipelines_refused++;
      return NULL;
   }

   if ((pipelines->pipelines_used + 1) * 4 > pipelines->pipelines_slots * 3)
   {
      if (!rsx_d3d12_pipelines_room(pipelines, pipelines->pipelines_slots * 2))
      {
         ID3D12PipelineState_Release(made);
         return NULL;
      }
      at = rsx_d3d12_pipeline_hash(key) & (pipelines->pipelines_slots - 1);
      while (pipelines->pipelines_objects[at])
         at = (at + 1) & (pipelines->pipelines_slots - 1);
   }
   pipelines->pipelines_keys[at]    = *key;
   pipelines->pipelines_objects[at] = made;
   pipelines->pipelines_used++;
   return made;
}

#endif /* _WIN32 */
