/* The shader cases' fragment stages, run again on Direct3D 12 as DXIL.
 *
 * A case (shader_run_case.h, written by test_shader_corpus) has a fragment
 * stage and the vertex stage it was drawn with as Direct3D bytecode, what
 * they read, and what Vulkan drew with them. Each stage is made DXIL here
 * (rslc_dxil_from_dxbc) and a triangle is drawn with the two over an 8x8
 * target, for each of the case's sets of data; what is drawn is held to
 * what Vulkan drew.
 *
 *   shader_runner_d3d12.exe <the cases' directory> [a case's name...]
 *
 * A test: it waits for the GPU after every draw. */

#define COBJMACROS
#define WIDL_C_INLINE_WRAPPERS
#include <windows.h>
#include <d3d12.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rslc_share.h"
#include "shader_run_case.h"

#define SIDE     SHADER_RUN_CASE_SIDE
#define TARGETS  8
#define N_CBV    16
#define N_SRV    128
#define N_SMP    32

static ID3D12Device              *s_device;
static ID3D12CommandQueue        *s_queue;
static ID3D12CommandAllocator    *s_alloc;
static ID3D12GraphicsCommandList *s_list;
static ID3D12Fence               *s_fence;
static HANDLE                     s_event;
static UINT64                     s_fence_value;
static ID3D12RootSignature       *s_root;
static ID3D12DescriptorHeap      *s_heap_res, *s_heap_smp, *s_heap_rtv, *s_heap_dsv;
static UINT                       s_inc_res, s_inc_smp, s_inc_rtv;
static unsigned                   s_halves, s_vertex_cases;

static void must(int ok, const char *what)
{
   if (!ok)
   {
      printf("could not make %s\n", what);
      exit(2);
   }
}

static uint32_t rd32(const uint8_t *p)
{
   uint32_t v;
   memcpy(&v, p, 4);
   return v;
}

/* Runs what the list holds and waits for it */
static void run_list(void)
{
   ID3D12CommandList *lists[1];
   must(SUCCEEDED(ID3D12GraphicsCommandList_Close(s_list)), "a closed list");
   lists[0] = (ID3D12CommandList*)s_list;
   ID3D12CommandQueue_ExecuteCommandLists(s_queue, 1, lists);
   s_fence_value++;
   ID3D12CommandQueue_Signal(s_queue, s_fence, s_fence_value);
   if (ID3D12Fence_GetCompletedValue(s_fence) < s_fence_value)
   {
      ID3D12Fence_SetEventOnCompletion(s_fence, s_fence_value, s_event);
      WaitForSingleObject(s_event, INFINITE);
   }
   must(SUCCEEDED(ID3D12CommandAllocator_Reset(s_alloc)), "a reset allocator");
   must(SUCCEEDED(ID3D12GraphicsCommandList_Reset(s_list, s_alloc, NULL)), "a reset list");
}

struct made
{
   ID3D12Resource *resources[SHADER_RUN_CASE_RESOURCES * 3 + TARGETS * 2 + 8];
   unsigned        nresources;
   uint8_t        *blocks[SHADER_RUN_CASE_RESOURCES];   /* by the case's block index: where it is mapped */
   ID3D12Resource *block_res[SHADER_RUN_CASE_RESOURCES];
};

static void made_free(struct made *m)
{
   unsigned i;
   for (i = 0; i < m->nresources; i++)
      ID3D12Resource_Release(m->resources[i]);
   memset(m, 0, sizeof(*m));
}

static ID3D12Resource *make_buffer(struct made *m, UINT64 size, D3D12_HEAP_TYPE heap, uint8_t **mapped)
{
   D3D12_HEAP_PROPERTIES props;
   D3D12_RESOURCE_DESC desc;
   ID3D12Resource *res = NULL;
   memset(&props, 0, sizeof(props));
   props.Type = heap;
   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width            = size;
   desc.Height           = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   must(SUCCEEDED(ID3D12Device_CreateCommittedResource(s_device, &props, D3D12_HEAP_FLAG_NONE, &desc,
               heap == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST,
               NULL, &IID_ID3D12Resource, (void**)&res)), "a buffer");
   m->resources[m->nresources++] = res;
   if (mapped)
      must(SUCCEEDED(ID3D12Resource_Map(res, 0, NULL, (void**)mapped)), "a buffer's map");
   return res;
}

static ID3D12Resource *make_image(struct made *m, D3D12_RESOURCE_DIMENSION dimension, DXGI_FORMAT format,
      UINT width, UINT height, UINT depth_or_layers, UINT samples, D3D12_RESOURCE_FLAGS flags,
      D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE *clear)
{
   D3D12_HEAP_PROPERTIES props;
   D3D12_RESOURCE_DESC desc;
   ID3D12Resource *res = NULL;
   memset(&props, 0, sizeof(props));
   props.Type = D3D12_HEAP_TYPE_DEFAULT;
   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = dimension;
   desc.Width            = width;
   desc.Height           = height;
   desc.DepthOrArraySize = (UINT16)depth_or_layers;
   desc.MipLevels        = 1;
   desc.Format           = format;
   desc.SampleDesc.Count = samples;
   desc.Flags            = flags;
   must(SUCCEEDED(ID3D12Device_CreateCommittedResource(s_device, &props, D3D12_HEAP_FLAG_NONE, &desc, state,
               clear, &IID_ID3D12Resource, (void**)&res)), "a texture");
   m->resources[m->nresources++] = res;
   return res;
}

static void transition(ID3D12Resource *res, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
   D3D12_RESOURCE_BARRIER b;
   memset(&b, 0, sizeof(b));
   b.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
   b.Transition.pResource   = res;
   b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
   b.Transition.StateBefore = from;
   b.Transition.StateAfter  = to;
   ID3D12GraphicsCommandList_ResourceBarrier(s_list, 1, &b);
}

static D3D12_CPU_DESCRIPTOR_HANDLE slot_of(ID3D12DescriptorHeap *heap, UINT inc, UINT index)
{
   D3D12_CPU_DESCRIPTOR_HANDLE h = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap);
   h.ptr += (SIZE_T)inc * index;
   return h;
}

/* A texture, filled as shader_runner.c fills it */
static void make_texture(struct made *m, const struct shader_run_case_resource *c)
{
   static uint8_t texels[8 * 8 * 6 * 4];
   uint32_t dim    = c->dim;
   uint32_t width  = dim == 2 ? 4u : 8u;
   uint32_t height = dim == 0 ? 1u : dim == 2 ? 4u : 8u;
   uint32_t deep   = dim == 2 ? 4u : 1u;
   uint32_t layers = dim == 3 ? 6u : 1u;
   size_t   count  = (size_t)width * height * deep * layers, i;
   DXGI_FORMAT format = c->depth ? DXGI_FORMAT_R32_FLOAT
      : c->real ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UINT;
   D3D12_SHADER_RESOURCE_VIEW_DESC view;
   ID3D12Resource *res;

   memset(&view, 0, sizeof(view));
   view.Format                  = format;
   view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;

   if (c->multisampled)
   {
      /* every sample one value, as the Vulkan run clears it */
      D3D12_CLEAR_VALUE clear;
      memset(&clear, 0, sizeof(clear));
      if (c->depth)
      {
         D3D12_DEPTH_STENCIL_VIEW_DESC dsv;
         D3D12_CPU_DESCRIPTOR_HANDLE at = slot_of(s_heap_dsv, 0, 0);
         clear.Format             = DXGI_FORMAT_D32_FLOAT;
         clear.DepthStencil.Depth = 0.5f;
         res = make_image(m, D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_R32_TYPELESS, width, height, 1, 4,
               D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear);
         memset(&dsv, 0, sizeof(dsv));
         dsv.Format        = DXGI_FORMAT_D32_FLOAT;
         dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DMS;
         ID3D12Device_CreateDepthStencilView(s_device, res, &dsv, at);
         ID3D12GraphicsCommandList_ClearDepthStencilView(s_list, at, D3D12_CLEAR_FLAG_DEPTH, 0.5f, 0, 0, NULL);
         transition(res, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
      }
      else
      {
         static const FLOAT real_value[4] = { 0.25f, 0.5f, 0.75f, 1.0f };
         static const FLOAT int_value[4]  = { 1.0f, 2.0f, 3.0f, 4.0f };
         D3D12_CPU_DESCRIPTOR_HANDLE at = slot_of(s_heap_rtv, s_inc_rtv, TARGETS);
         clear.Format = format;
         memcpy(clear.Color, c->real ? real_value : int_value, sizeof(clear.Color));
         res = make_image(m, D3D12_RESOURCE_DIMENSION_TEXTURE2D, format, width, height, 1, 4,
               D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET, &clear);
         ID3D12Device_CreateRenderTargetView(s_device, res, NULL, at);
         ID3D12GraphicsCommandList_ClearRenderTargetView(s_list, at, c->real ? real_value : int_value, 0, NULL);
         transition(res, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
      }
      run_list();
      view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
   }
   else
   {
      /* through a buffer: each row at a pitch of 256, each slice or layer after the last */
      uint32_t slices = deep * layers, s, y;
      uint32_t pitch  = 256, slice_size = pitch * height;
      uint8_t *up     = NULL;
      ID3D12Resource *upload = make_buffer(m, (UINT64)slice_size * slices, D3D12_HEAP_TYPE_UPLOAD, &up);

      for (i = 0; i < count; i++)
      {
         if (c->depth)
         {
            float v = (float)((i * 5 + c->salt * 3) % 11) / 10.0f;
            memcpy(texels + i * 4, &v, 4);
         }
         else
         {
            unsigned k;
            for (k = 0; k < 4; k++)
               texels[i * 4 + k] = (uint8_t)(c->real ? i * 37 + k * 71 + c->salt * 29 : (i + k + c->salt) & 7);
         }
      }
      for (s = 0; s < slices; s++)
         for (y = 0; y < height; y++)
            memcpy(up + (size_t)s * slice_size + (size_t)y * pitch,
                  texels + ((size_t)s * height + y) * width * 4, width * 4);

      res = make_image(m, dim == 0 ? D3D12_RESOURCE_DIMENSION_TEXTURE1D
            : dim == 2 ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D,
            format, width, height, dim == 2 ? deep : layers, 1, D3D12_RESOURCE_FLAG_NONE,
            D3D12_RESOURCE_STATE_COPY_DEST, NULL);
      for (s = 0; s < (dim == 2 ? 1u : layers); s++)
      {
         D3D12_TEXTURE_COPY_LOCATION dst, src;
         memset(&dst, 0, sizeof(dst));
         memset(&src, 0, sizeof(src));
         dst.pResource        = res;
         dst.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
         dst.SubresourceIndex = s;
         src.pResource                          = upload;
         src.Type                               = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
         src.PlacedFootprint.Offset             = (UINT64)s * slice_size;
         src.PlacedFootprint.Footprint.Format   = format;
         src.PlacedFootprint.Footprint.Width    = width;
         src.PlacedFootprint.Footprint.Height   = height;
         src.PlacedFootprint.Footprint.Depth    = dim == 2 ? deep : 1;
         src.PlacedFootprint.Footprint.RowPitch = pitch;
         ID3D12GraphicsCommandList_CopyTextureRegion(s_list, &dst, 0, 0, 0, &src, NULL);
      }
      transition(res, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
      run_list();

      if (dim == 0)
      {
         view.ViewDimension       = D3D12_SRV_DIMENSION_TEXTURE1D;
         view.Texture1D.MipLevels = 1;
      }
      else if (dim == 2)
      {
         view.ViewDimension       = D3D12_SRV_DIMENSION_TEXTURE3D;
         view.Texture3D.MipLevels = 1;
      }
      else if (dim == 3)
      {
         view.ViewDimension         = D3D12_SRV_DIMENSION_TEXTURECUBE;
         view.TextureCube.MipLevels = 1;
      }
      else
      {
         view.ViewDimension       = D3D12_SRV_DIMENSION_TEXTURE2D;
         view.Texture2D.MipLevels = 1;
      }
   }
   ID3D12Device_CreateShaderResourceView(s_device, res, &view, slot_of(s_heap_res, s_inc_res, N_CBV + c->binding));
}

/* A buffer read as texels (one byte each) or as raw words */
static void view_buffer(ID3D12Resource *res, uint32_t binding, int raw, int real)
{
   D3D12_SHADER_RESOURCE_VIEW_DESC view;
   memset(&view, 0, sizeof(view));
   view.ViewDimension           = D3D12_SRV_DIMENSION_BUFFER;
   view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
   if (raw)
   {
      view.Format             = DXGI_FORMAT_R32_TYPELESS;
      view.Buffer.NumElements = SHADER_RUN_CASE_BLOCK / 4;
      view.Buffer.Flags       = D3D12_BUFFER_SRV_FLAG_RAW;
   }
   else
   {
      view.Format             = real ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8_UINT;
      view.Buffer.NumElements = SHADER_RUN_CASE_BLOCK;
   }
   ID3D12Device_CreateShaderResourceView(s_device, res, &view, slot_of(s_heap_res, s_inc_res, N_CBV + binding));
}

static void view_constants(ID3D12Resource *res, uint32_t binding, UINT size)
{
   D3D12_CONSTANT_BUFFER_VIEW_DESC view;
   view.BufferLocation = ID3D12Resource_GetGPUVirtualAddress(res);
   view.SizeInBytes    = size;
   ID3D12Device_CreateConstantBufferView(s_device, &view, slot_of(s_heap_res, s_inc_res, binding));
}

static float s_tolerance = 1.0e-4f;

static int floats_differ(const uint8_t *a, const uint8_t *b)
{
   float x, y, scale;
   if (!memcmp(a, b, 4))
      return 0;
   memcpy(&x, a, 4);
   memcpy(&y, b, 4);
   if (x != x && y != y)
      return 0;
   scale = (float)fabs(x) > (float)fabs(y) ? (float)fabs(x) : (float)fabs(y);
   if (scale < 1.0f)
      scale = 1.0f;
   return !((float)fabs(x - y) <= scale * s_tolerance);
}

/* Every slot empty, then what the case reads each in the register its
 * binding is; where the push constants are mapped, or NULL */
static uint8_t *bind_resources(struct made *m, const struct shader_run_case_resource *res,
      uint32_t nresources, uint32_t has_push)
{
   D3D12_SHADER_RESOURCE_VIEW_DESC none;
   D3D12_SAMPLER_DESC sampler;
   uint8_t *push = NULL;
   uint32_t i;

   memset(&none, 0, sizeof(none));
   none.Format                  = DXGI_FORMAT_R8G8B8A8_UNORM;
   none.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
   none.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
   none.Texture2D.MipLevels     = 1;
   for (i = 0; i < N_CBV; i++)
      ID3D12Device_CreateConstantBufferView(s_device, NULL, slot_of(s_heap_res, s_inc_res, i));
   for (i = 0; i < N_SRV; i++)
      ID3D12Device_CreateShaderResourceView(s_device, NULL, &none, slot_of(s_heap_res, s_inc_res, N_CBV + i));

   /* The samplers the Vulkan run has: nearest, repeating, the first level */
   memset(&sampler, 0, sizeof(sampler));
   sampler.Filter         = D3D12_FILTER_MIN_MAG_MIP_POINT;
   sampler.AddressU       = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
   sampler.AddressV       = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
   sampler.AddressW       = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
   sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
   for (i = 0; i < N_SMP; i++)
      ID3D12Device_CreateSampler(s_device, &sampler, slot_of(s_heap_smp, s_inc_smp, i));

   for (i = 0; i < nresources; i++)
   {
      const struct shader_run_case_resource *c = &res[i];
      switch (c->kind)
      {
         case SHADER_RUN_CASE_UNIFORM_BLOCK:
            m->block_res[c->block] = make_buffer(m, SHADER_RUN_CASE_BLOCK, D3D12_HEAP_TYPE_UPLOAD, &m->blocks[c->block]);
            if (c->binding < N_CBV)
               view_constants(m->block_res[c->block], c->binding, SHADER_RUN_CASE_BLOCK);
            break;
         case SHADER_RUN_CASE_STORAGE_BLOCK:
            m->block_res[c->block] = make_buffer(m, SHADER_RUN_CASE_BLOCK, D3D12_HEAP_TYPE_UPLOAD, &m->blocks[c->block]);
            view_buffer(m->block_res[c->block], c->binding, 1, 0);
            break;
         case SHADER_RUN_CASE_TEXEL_BUFFER:
         {
            uint8_t *texels = NULL;
            ID3D12Resource *buffer = make_buffer(m, SHADER_RUN_CASE_BLOCK, D3D12_HEAP_TYPE_UPLOAD, &texels);
            size_t k;
            for (k = 0; k < SHADER_RUN_CASE_BLOCK; k++)
               texels[k] = (uint8_t)(k * 13 + c->binding);
            view_buffer(buffer, c->binding, 0, c->real);
            break;
         }
         default:
            make_texture(m, c);
            if (c->binding < N_SMP && c->depth)
            {
               sampler.Filter         = D3D12_FILTER_COMPARISON_MIN_MAG_MIP_POINT;
               sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
               ID3D12Device_CreateSampler(s_device, &sampler, slot_of(s_heap_smp, s_inc_smp, c->binding));
               sampler.Filter         = D3D12_FILTER_MIN_MAG_MIP_POINT;
               sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
            }
            break;
      }
   }
   if (has_push)
   {
      /* the push constants are the block in register 1 */
      ID3D12Resource *buffer = make_buffer(m, 256, D3D12_HEAP_TYPE_UPLOAD, &push);
      view_constants(buffer, 1, 256);
   }
   return push;
}

/* A stage's bytecode as DXIL: NULL where it is not taken */
static uint8_t *to_dxil(const uint8_t *dxbc, uint32_t len, size_t *out_len, char *why)
{
   struct rslc_opts o;
   struct rslc_ctx *c = (struct rslc_ctx*)malloc(sizeof(*c));
   struct rslc_pbuf out;
   uint8_t *copy = (uint8_t*)malloc(len), *result = NULL;
   char err[256];

   memcpy(copy, dxbc, len);
   memset(&o, 0, sizeof(o));
   o.dst     = RSLC_DST_DXIL;
   o.err     = err;
   o.err_cap = sizeof(err);
   err[0]    = '\0';
   must(rslc_ctx_init(c, &o, RSLC_STAGE_FRAGMENT), "a compiler");
   memset(&out, 0, sizeof(out));
   must(rslc_pbuf_init(c, &out, 0, 4096), "a buffer");
   if (rslc_dxil_from_dxbc(c, copy, len, &out))
   {
      result = (uint8_t*)malloc(out.len);
      memcpy(result, out.data, out.len);
      *out_len = out.len;
   }
   else
      sprintf(why, "is not made DXIL: %.200s", err);
   rslc_pbuf_free(c, &out);
   rslc_ctx_close(c);
   free(c);
   free(copy);
   return result;
}

static int run_case(const char *name, const uint8_t *file, size_t len, char *why)
{
   static struct made m;
   struct shader_run_case_resource res[SHADER_RUN_CASE_RESOURCES];
   uint32_t fs_len, vs_len, color_count, nresources, nblocks, has_push, drawn_len;
   const uint8_t *out_kind, *seeds, *fs, *vs;
   size_t seed_len, at, vs_dxil_len = 0, fs_dxil_len = 0;
   uint8_t *vs_dxil, *fs_dxil, *push, *read_map = NULL;
   ID3D12PipelineState *pso = NULL;
   ID3D12Resource *targets[TARGETS], *ds, *readback;
   D3D12_GRAPHICS_PIPELINE_STATE_DESC d;
   D3D12_CPU_DESCRIPTOR_HANDLE rtvs[TARGETS], dsv;
   D3D12_VIEWPORT viewport;
   D3D12_RECT scissor;
   D3D12_CLEAR_VALUE clear;
   ID3D12DescriptorHeap *heaps[2];
   const UINT pitch = 256, plane = 256 * SIDE;
   uint32_t i, seed;
   int result = 1;
   (void)name;

   memset(&m, 0, sizeof(m));
   if (len < 48 || memcmp(file, "RSXD3DC1", 8))
   {
      strcpy(why, "is not a case");
      return 0;
   }
   fs_len      = rd32(file + 8);
   vs_len      = rd32(file + 12);
   color_count = rd32(file + 16);
   nresources  = rd32(file + 20);
   nblocks     = rd32(file + 24);
   has_push    = rd32(file + 28);
   drawn_len   = rd32(file + 32);
   s_tolerance = (rd32(file + 36) & 1) ? 1.0f / 1024.0f : 1.0e-4f;
   s_halves   += rd32(file + 36) & 1;
   out_kind    = file + 40;
   at          = 52;
   must(nresources <= SHADER_RUN_CASE_RESOURCES, "the case's counts");
   memcpy(res, file + at, nresources * sizeof(res[0]));
   at         += nresources * sizeof(res[0]);
   seeds       = file + at;
   seed_len    = (size_t)nblocks * SHADER_RUN_CASE_BLOCK + 128 + drawn_len;
   at         += seed_len * SHADER_RUN_CASE_SEEDS;
   fs          = file + at;
   vs          = fs + fs_len;
   must(at + fs_len + vs_len == len, "the case's length");

   if (rd32(file + 36) & 2)
   {
      s_vertex_cases++;
      return 2;
   }
   if (color_count > TARGETS)
   {
      strcpy(why, "draws to more targets than Direct3D 12 has");
      return 0;
   }
   if (!(vs_dxil = to_dxil(vs, vs_len, &vs_dxil_len, why)))
      return 0;
   if (!(fs_dxil = to_dxil(fs, fs_len, &fs_dxil_len, why)))
   {
      free(vs_dxil);
      return 0;
   }

   /* Depth always written, stencil always replaced with 0x5a; the triangle
    * faces away on Vulkan, and so here */
   memset(&d, 0, sizeof(d));
   d.pRootSignature        = s_root;
   d.VS.pShaderBytecode    = vs_dxil;
   d.VS.BytecodeLength     = vs_dxil_len;
   d.PS.pShaderBytecode    = fs_dxil;
   d.PS.BytecodeLength     = fs_dxil_len;
   d.SampleMask            = ~0u;
   d.RasterizerState.FillMode              = D3D12_FILL_MODE_SOLID;
   d.RasterizerState.CullMode              = D3D12_CULL_MODE_NONE;
   d.RasterizerState.FrontCounterClockwise = TRUE;
   d.RasterizerState.DepthClipEnable       = TRUE;
   d.DepthStencilState.DepthEnable                  = TRUE;
   d.DepthStencilState.DepthWriteMask               = D3D12_DEPTH_WRITE_MASK_ALL;
   d.DepthStencilState.DepthFunc                    = D3D12_COMPARISON_FUNC_ALWAYS;
   d.DepthStencilState.StencilEnable                = TRUE;
   d.DepthStencilState.StencilReadMask              = 0xff;
   d.DepthStencilState.StencilWriteMask             = 0xff;
   d.DepthStencilState.FrontFace.StencilFunc        = D3D12_COMPARISON_FUNC_ALWAYS;
   d.DepthStencilState.FrontFace.StencilPassOp      = D3D12_STENCIL_OP_REPLACE;
   d.DepthStencilState.FrontFace.StencilFailOp      = D3D12_STENCIL_OP_REPLACE;
   d.DepthStencilState.FrontFace.StencilDepthFailOp = D3D12_STENCIL_OP_REPLACE;
   d.DepthStencilState.BackFace                     = d.DepthStencilState.FrontFace;
   d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
   d.NumRenderTargets      = color_count;
   d.DSVFormat             = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
   d.SampleDesc.Count      = 1;
   for (i = 0; i < TARGETS; i++)
      d.BlendState.RenderTarget[i].RenderTargetWriteMask = 15;
   d.BlendState.IndependentBlendEnable = TRUE;
   for (i = 0; i < color_count; i++)
      d.RTVFormats[i] = out_kind[i] == 2 ? DXGI_FORMAT_R32G32B32A32_SINT
         : out_kind[i] == 3 ? DXGI_FORMAT_R32G32B32A32_UINT : DXGI_FORMAT_R32G32B32A32_FLOAT;
   if (FAILED(ID3D12Device_CreateGraphicsPipelineState(s_device, &d, &IID_ID3D12PipelineState, (void**)&pso)))
   {
      strcpy(why, "Direct3D 12 does not take the two stages");
      free(vs_dxil);
      free(fs_dxil);
      return 0;
   }

   push = bind_resources(&m, res, nresources, has_push);

   memset(&clear, 0, sizeof(clear));
   for (i = 0; i < color_count; i++)
   {
      clear.Format = d.RTVFormats[i];
      targets[i]   = make_image(&m, D3D12_RESOURCE_DIMENSION_TEXTURE2D, d.RTVFormats[i], SIDE, SIDE, 1, 1,
            D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET, &clear);
      rtvs[i]      = slot_of(s_heap_rtv, s_inc_rtv, i);
      ID3D12Device_CreateRenderTargetView(s_device, targets[i], NULL, rtvs[i]);
   }
   clear.Format             = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
   clear.DepthStencil.Depth = 1.0f;
   ds  = make_image(&m, D3D12_RESOURCE_DIMENSION_TEXTURE2D, DXGI_FORMAT_D32_FLOAT_S8X24_UINT, SIDE, SIDE, 1, 1,
         D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear);
   dsv = slot_of(s_heap_dsv, 0, 0);
   ID3D12Device_CreateDepthStencilView(s_device, ds, NULL, dsv);
   /* what is read back: each target, then depth, then stencil, a plane each */
   readback = make_buffer(&m, (UINT64)plane * (TARGETS + 2), D3D12_HEAP_TYPE_READBACK, NULL);

   memset(&viewport, 0, sizeof(viewport));
   viewport.Width    = (FLOAT)SIDE;
   viewport.Height   = (FLOAT)SIDE;
   viewport.MaxDepth = 1.0f;
   scissor.left   = scissor.top = 0;
   scissor.right  = SIDE;
   scissor.bottom = SIDE;

   for (seed = 0; seed < SHADER_RUN_CASE_SEEDS && result; seed++)
   {
      static const FLOAT zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
      const uint8_t *blocks   = seeds + seed_len * seed;
      const uint8_t *push_now = blocks + (size_t)nblocks * SHADER_RUN_CASE_BLOCK;
      const uint8_t *expected = push_now + 128;
      D3D12_GPU_DESCRIPTOR_HANDLE table;
      D3D12_RANGE none;
      size_t expected_at = 0;
      uint32_t k;

      for (i = 0; i < nblocks; i++)
         if (m.blocks[i])
            memcpy(m.blocks[i], blocks + (size_t)i * SHADER_RUN_CASE_BLOCK, SHADER_RUN_CASE_BLOCK);
      if (push)
         memcpy(push, push_now, 128);

      heaps[0] = s_heap_res;
      heaps[1] = s_heap_smp;
      ID3D12GraphicsCommandList_SetDescriptorHeaps(s_list, 2, heaps);
      ID3D12GraphicsCommandList_SetGraphicsRootSignature(s_list, s_root);
      table = ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(s_heap_res);
      ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(s_list, 0, table);
      table.ptr += (UINT64)s_inc_res * N_CBV;
      ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(s_list, 1, table);
      ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(s_list, 2,
            ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(s_heap_smp));
      ID3D12GraphicsCommandList_SetPipelineState(s_list, pso);
      ID3D12GraphicsCommandList_IASetPrimitiveTopology(s_list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      ID3D12GraphicsCommandList_RSSetViewports(s_list, 1, &viewport);
      ID3D12GraphicsCommandList_RSSetScissorRects(s_list, 1, &scissor);
      ID3D12GraphicsCommandList_OMSetStencilRef(s_list, 0x5a);
      for (i = 0; i < color_count; i++)
         ID3D12GraphicsCommandList_ClearRenderTargetView(s_list, rtvs[i], zero, 0, NULL);
      ID3D12GraphicsCommandList_ClearDepthStencilView(s_list, dsv, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 1.0f, 0, 0, NULL);
      ID3D12GraphicsCommandList_OMSetRenderTargets(s_list, color_count, rtvs, FALSE, &dsv);
      ID3D12GraphicsCommandList_DrawInstanced(s_list, 3, 1, 0, 0);

      for (i = 0; i < color_count + 2; i++)
      {
         D3D12_TEXTURE_COPY_LOCATION dst, src;
         ID3D12Resource *from = i < color_count ? targets[i] : ds;
         if (i < color_count && !out_kind[i])
            continue;
         memset(&dst, 0, sizeof(dst));
         memset(&src, 0, sizeof(src));
         src.pResource        = from;
         src.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
         src.SubresourceIndex = i < color_count ? 0 : i - color_count;
         dst.pResource                          = readback;
         dst.Type                               = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
         dst.PlacedFootprint.Offset             = (UINT64)plane * (i < color_count ? i : TARGETS + (i - color_count));
         dst.PlacedFootprint.Footprint.Format   = i < color_count ? d.RTVFormats[i]
            : i == color_count ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R8_UINT;
         dst.PlacedFootprint.Footprint.Width    = SIDE;
         dst.PlacedFootprint.Footprint.Height   = SIDE;
         dst.PlacedFootprint.Footprint.Depth    = 1;
         dst.PlacedFootprint.Footprint.RowPitch = pitch;
         if (i < color_count)
            transition(from, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
         else if (i == color_count)
            transition(from, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_COPY_SOURCE);
         ID3D12GraphicsCommandList_CopyTextureRegion(s_list, &dst, 0, 0, 0, &src, NULL);
         if (i < color_count)
            transition(from, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
         else if (i == color_count + 1)
            transition(from, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
      }
      run_list();

      must(SUCCEEDED(ID3D12Resource_Map(readback, 0, NULL, (void**)&read_map)), "what was drawn");
      for (i = 0; i < color_count && result; i++)
      {
         uint32_t x, y;
         if (!out_kind[i])
            continue;
         for (y = 0; y < SIDE && result; y++)
            for (x = 0; x < SIDE && result; x++)
               for (k = 0; k < 4; k++)
               {
                  const uint8_t *mine   = read_map + (size_t)plane * i + (size_t)y * pitch + x * 16 + k * 4;
                  const uint8_t *theirs = expected + expected_at + ((size_t)y * SIDE + x) * 16 + k * 4;
                  if (out_kind[i] == 1 ? floats_differ(mine, theirs) : memcmp(mine, theirs, 4))
                  {
                     float a, b;
                     memcpy(&a, mine, 4);
                     memcpy(&b, theirs, 4);
                     sprintf(why, "data set %u, target %u, pixel %u,%u, component %u: %g (%08x) here, %g (%08x) on Vulkan",
                           (unsigned)seed, (unsigned)i, (unsigned)x, (unsigned)y, (unsigned)k,
                           a, (unsigned)rd32(mine), b, (unsigned)rd32(theirs));
                     result = 0;
                     break;
                  }
               }
         expected_at += (size_t)SIDE * SIDE * 16;
      }
      if (result)
      {
         uint32_t x, y;
         for (y = 0; y < SIDE && result; y++)
            for (x = 0; x < SIDE; x++)
            {
               const uint8_t *mine    = read_map + (size_t)plane * TARGETS + (size_t)y * pitch + x * 4;
               const uint8_t *mine_s  = read_map + (size_t)plane * (TARGETS + 1) + (size_t)y * pitch + x;
               const uint8_t *depth_v = expected + expected_at + ((size_t)y * SIDE + x) * 4;
               const uint8_t *stencil = expected + expected_at + (size_t)SIDE * SIDE * 4 + (size_t)y * SIDE + x;
               if (floats_differ(mine, depth_v) || *mine_s != *stencil)
               {
                  float a, b;
                  memcpy(&a, mine, 4);
                  memcpy(&b, depth_v, 4);
                  sprintf(why, "data set %u, pixel %u,%u: depth %g and stencil %02x here, %g and %02x on Vulkan",
                        (unsigned)seed, (unsigned)x, (unsigned)y, a, *mine_s, b, *stencil);
                  result = 0;
                  break;
               }
            }
      }
      none.Begin = none.End = 0;
      ID3D12Resource_Unmap(readback, 0, &none);
   }

   ID3D12PipelineState_Release(pso);
   made_free(&m);
   free(vs_dxil);
   free(fs_dxil);
   return result;
}

static void make_device(void)
{
   D3D12_COMMAND_QUEUE_DESC queue;
   D3D12_DESCRIPTOR_HEAP_DESC heap;
   D3D12_DESCRIPTOR_RANGE r[3];
   D3D12_ROOT_PARAMETER p[3];
   D3D12_ROOT_SIGNATURE_DESC rd;
   ID3DBlob *blob = NULL;
   int i;

   must(SUCCEEDED(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void**)&s_device)), "a Direct3D 12 device");
   memset(&queue, 0, sizeof(queue));
   must(SUCCEEDED(ID3D12Device_CreateCommandQueue(s_device, &queue, &IID_ID3D12CommandQueue, (void**)&s_queue)), "a queue");
   must(SUCCEEDED(ID3D12Device_CreateCommandAllocator(s_device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void**)&s_alloc)), "an allocator");
   must(SUCCEEDED(ID3D12Device_CreateCommandList(s_device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, s_alloc, NULL, &IID_ID3D12GraphicsCommandList, (void**)&s_list)), "a list");
   must(SUCCEEDED(ID3D12Device_CreateFence(s_device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void**)&s_fence)), "a fence");
   s_event = CreateEventA(NULL, FALSE, FALSE, NULL);

   memset(&heap, 0, sizeof(heap));
   heap.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
   heap.NumDescriptors = N_CBV + N_SRV;
   heap.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
   must(SUCCEEDED(ID3D12Device_CreateDescriptorHeap(s_device, &heap, &IID_ID3D12DescriptorHeap, (void**)&s_heap_res)), "a heap");
   heap.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
   heap.NumDescriptors = N_SMP;
   must(SUCCEEDED(ID3D12Device_CreateDescriptorHeap(s_device, &heap, &IID_ID3D12DescriptorHeap, (void**)&s_heap_smp)), "a heap");
   heap.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
   heap.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
   heap.NumDescriptors = TARGETS + 1;
   must(SUCCEEDED(ID3D12Device_CreateDescriptorHeap(s_device, &heap, &IID_ID3D12DescriptorHeap, (void**)&s_heap_rtv)), "a heap");
   heap.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
   heap.NumDescriptors = 1;
   must(SUCCEEDED(ID3D12Device_CreateDescriptorHeap(s_device, &heap, &IID_ID3D12DescriptorHeap, (void**)&s_heap_dsv)), "a heap");
   s_inc_res = ID3D12Device_GetDescriptorHandleIncrementSize(s_device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
   s_inc_smp = ID3D12Device_GetDescriptorHandleIncrementSize(s_device, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
   s_inc_rtv = ID3D12Device_GetDescriptorHandleIncrementSize(s_device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

   /* a register for a binding: constant buffers, then textures and buffers, then samplers */
   memset(r, 0, sizeof(r));
   memset(p, 0, sizeof(p));
   r[0].RangeType      = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
   r[0].NumDescriptors = N_CBV;
   r[1].RangeType      = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
   r[1].NumDescriptors = N_SRV;
   r[2].RangeType      = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
   r[2].NumDescriptors = N_SMP;
   for (i = 0; i < 3; i++)
   {
      p[i].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      p[i].DescriptorTable.NumDescriptorRanges = 1;
      p[i].DescriptorTable.pDescriptorRanges   = &r[i];
   }
   memset(&rd, 0, sizeof(rd));
   rd.NumParameters = 3;
   rd.pParameters   = p;
   must(SUCCEEDED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, NULL)), "a root signature");
   must(SUCCEEDED(ID3D12Device_CreateRootSignature(s_device, 0, ID3D10Blob_GetBufferPointer(blob),
               ID3D10Blob_GetBufferSize(blob), &IID_ID3D12RootSignature, (void**)&s_root)), "a root signature");
}

int main(int argc, char **argv)
{
   WIN32_FIND_DATAA found;
   HANDLE find;
   char pattern[MAX_PATH];
   unsigned same = 0, differ = 0, vertex = 0;
   int a;

   setvbuf(stdout, NULL, _IONBF, 0);
   if (argc < 2)
   {
      printf("usage: shader_runner_d3d12 <the cases' directory> [a case's name...]\n");
      return 2;
   }
   make_device();
   sprintf(pattern, "%s\\*.d3dcase", argv[1]);
   find = FindFirstFileA(pattern, &found);
   if (find == INVALID_HANDLE_VALUE)
   {
      printf("no cases in %s\n", argv[1]);
      return 2;
   }
   do
   {
      char path[MAX_PATH], why[512];
      uint8_t *file;
      long len;
      FILE *f;
      int wanted = argc == 2, got;

      for (a = 2; a < argc; a++)
         if (!strncmp(found.cFileName, argv[a], strlen(argv[a])))
            wanted = 1;
      if (!wanted)
         continue;
      sprintf(path, "%s\\%s", argv[1], found.cFileName);
      f = fopen(path, "rb");
      if (!f)
         continue;
      fseek(f, 0, SEEK_END);
      len = ftell(f);
      fseek(f, 0, SEEK_SET);
      file = (uint8_t*)malloc((size_t)len);
      must(file && fread(file, 1, (size_t)len, f) == (size_t)len, "room for a case");
      fclose(f);
      why[0] = '\0';
      got    = run_case(found.cFileName, file, (size_t)len, why);
      if (got == 2)
         vertex++;
      else if (got)
         same++;
      else
      {
         differ++;
         printf("%s: %s\n", found.cFileName, why);
      }
      free(file);
   } while (FindNextFileA(find, &found));
   FindClose(find);
   printf("Direct3D 12 as DXIL: %u the same as on Vulkan, %u not; %u vertex stages not run here (%u held to half-float steps)\n",
         same, differ, vertex, s_halves);
   return differ ? 1 : 0;
}
