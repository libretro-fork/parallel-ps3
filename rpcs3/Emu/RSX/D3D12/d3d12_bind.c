/* The Direct3D 12 renderer's root signature and descriptor tables: see
 * d3d12_bind.h. Windows only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d12.h>

#include <string.h>

#include "d3d12_bind.h"

/* The interface identifiers, defined in libretro_d3d12_device.c */
EXTERN_C const GUID IID_ID3D12RootSignature;
EXTERN_C const GUID IID_ID3D12DescriptorHeap;

typedef HRESULT (WINAPI *rsx_d3d12_serialize_t)(const D3D12_ROOT_SIGNATURE_DESC*, D3D_ROOT_SIGNATURE_VERSION, ID3DBlob**, ID3DBlob**);
/* A heap's first descriptor, as the binary interface has the two methods
 * that give a struct back */
typedef void (STDMETHODCALLTYPE *rsx_d3d12_cpu_start_t)(ID3D12DescriptorHeap*, D3D12_CPU_DESCRIPTOR_HANDLE*);
typedef void (STDMETHODCALLTYPE *rsx_d3d12_gpu_start_t)(ID3D12DescriptorHeap*, D3D12_GPU_DESCRIPTOR_HANDLE*);

static bool rsx_d3d12_ring_add(struct rsx_d3d12_bind *bind, struct rsx_d3d12_bind_ring *ring)
{
   D3D12_DESCRIPTOR_HEAP_DESC desc;
   uint32_t at = ring->ring_count;

   if (at >= RSX_D3D12_BIND_PAGES)
      return false;
   memset(&desc, 0, sizeof(desc));
   desc.Type           = (D3D12_DESCRIPTOR_HEAP_TYPE)ring->ring_kind;
   desc.NumDescriptors = ring->ring_size;
   desc.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
   if (FAILED(ID3D12Device_CreateDescriptorHeap(bind->bind_device, &desc, &IID_ID3D12DescriptorHeap,
               (void**)&ring->ring_heaps[at])))
      return false;
   ((rsx_d3d12_cpu_start_t)ring->ring_heaps[at]->lpVtbl->GetCPUDescriptorHandleForHeapStart)(ring->ring_heaps[at], &ring->ring_cpu[at]);
   ((rsx_d3d12_gpu_start_t)ring->ring_heaps[at]->lpVtbl->GetGPUDescriptorHandleForHeapStart)(ring->ring_heaps[at], &ring->ring_gpu[at]);
   ring->ring_read[at] = 0;
   ring->ring_count++;
   return true;
}

static bool rsx_d3d12_ring_make(struct rsx_d3d12_bind *bind, struct rsx_d3d12_bind_ring *ring,
      D3D12_DESCRIPTOR_HEAP_TYPE kind, uint32_t size)
{
   memset(ring, 0, sizeof(*ring));
   ring->ring_kind = (uint32_t)kind;
   ring->ring_size = size;
   ring->ring_step = ID3D12Device_GetDescriptorHandleIncrementSize(bind->bind_device, kind);
   return rsx_d3d12_ring_add(bind, ring);
}

static void rsx_d3d12_ring_free(struct rsx_d3d12_bind_ring *ring)
{
   uint32_t i;
   for (i = 0; i < ring->ring_count; i++)
      ID3D12DescriptorHeap_Release(ring->ring_heaps[i]);
   memset(ring, 0, sizeof(*ring));
}

bool rsx_d3d12_bind_make(struct rsx_d3d12_bind *bind, ID3D12Device *device)
{
   D3D12_DESCRIPTOR_RANGE ranges[4];
   D3D12_ROOT_PARAMETER params[RSX_D3D12_ROOT_PARAMETERS];
   D3D12_ROOT_SIGNATURE_DESC desc;
   ID3DBlob *blob = NULL;
   HMODULE library = GetModuleHandleA("d3d12.dll");
   rsx_d3d12_serialize_t serialize = library
      ? (rsx_d3d12_serialize_t)(void*)GetProcAddress(library, "D3D12SerializeRootSignature") : NULL;
   unsigned i;

   memset(bind, 0, sizeof(*bind));
   if (!device || !serialize)
      return false;
   bind->bind_device = device;

   memset(params, 0, sizeof(params));
   memset(ranges, 0, sizeof(ranges));
   for (i = 0; i < RSX_D3D12_BIND_VS_CONSTANTS; i++)
   {
      params[RSX_D3D12_ROOT_VS_CONSTANTS + i].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_CBV;
      params[RSX_D3D12_ROOT_VS_CONSTANTS + i].Descriptor.ShaderRegister = i;
      params[RSX_D3D12_ROOT_VS_CONSTANTS + i].ShaderVisibility          = D3D12_SHADER_VISIBILITY_VERTEX;
   }
   /* the vertex stage's push block: a few words that differ with every
    * draw, which go in the list itself and on no heap */
   params[RSX_D3D12_ROOT_VS_DRAW].ParameterType            = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
   params[RSX_D3D12_ROOT_VS_DRAW].Constants.ShaderRegister = 1;
   params[RSX_D3D12_ROOT_VS_DRAW].Constants.RegisterSpace  = 0;
   params[RSX_D3D12_ROOT_VS_DRAW].Constants.Num32BitValues = RSX_D3D12_BIND_DRAW_WORDS;
   for (i = 0; i < RSX_D3D12_BIND_PS_CONSTANTS; i++)
   {
      params[RSX_D3D12_ROOT_PS_CONSTANTS + i].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_CBV;
      params[RSX_D3D12_ROOT_PS_CONSTANTS + i].Descriptor.ShaderRegister = i;
      params[RSX_D3D12_ROOT_PS_CONSTANTS + i].ShaderVisibility          = D3D12_SHADER_VISIBILITY_PIXEL;
   }
   ranges[0].RangeType      = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
   ranges[0].NumDescriptors = RSX_D3D12_BIND_VS_VIEWS;
   ranges[1].RangeType      = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
   ranges[1].NumDescriptors = RSX_D3D12_BIND_PS_VIEWS;
   ranges[2].RangeType      = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
   ranges[2].NumDescriptors = RSX_D3D12_BIND_VS_SAMPLERS;
   ranges[3].RangeType      = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
   ranges[3].NumDescriptors = RSX_D3D12_BIND_PS_SAMPLERS;
   for (i = 0; i < 4; i++)
   {
      D3D12_ROOT_PARAMETER *p = &params[RSX_D3D12_ROOT_VS_VIEWS + i];
      p->ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      p->DescriptorTable.NumDescriptorRanges = 1;
      p->DescriptorTable.pDescriptorRanges   = &ranges[i];
      p->ShaderVisibility                    = (i & 1) ? D3D12_SHADER_VISIBILITY_PIXEL : D3D12_SHADER_VISIBILITY_VERTEX;
   }
   memset(&desc, 0, sizeof(desc));
   desc.NumParameters = RSX_D3D12_ROOT_PARAMETERS;
   desc.pParameters   = params;
   if (FAILED(serialize(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, NULL)) || !blob)
   {
      memset(bind, 0, sizeof(*bind));
      return false;
   }
   if (FAILED(ID3D12Device_CreateRootSignature(device, 0, ID3D10Blob_GetBufferPointer(blob),
               ID3D10Blob_GetBufferSize(blob), &IID_ID3D12RootSignature, (void**)&bind->bind_root)))
      bind->bind_root = NULL;
   ID3D10Blob_Release(blob);

   if (     !bind->bind_root
         || !rsx_d3d12_ring_make(bind, &bind->bind_views, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, RSX_D3D12_BIND_PAGE_VIEWS)
         || !rsx_d3d12_ring_make(bind, &bind->bind_samplers, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, RSX_D3D12_BIND_PAGE_SAMPLERS))
   {
      rsx_d3d12_bind_free(bind);
      return false;
   }
   return true;
}

void rsx_d3d12_bind_free(struct rsx_d3d12_bind *bind)
{
   rsx_d3d12_ring_free(&bind->bind_views);
   rsx_d3d12_ring_free(&bind->bind_samplers);
   if (bind->bind_root)
      ID3D12RootSignature_Release(bind->bind_root);
   memset(bind, 0, sizeof(*bind));
}

static void rsx_d3d12_bind_heaps(struct rsx_d3d12_bind *bind, ID3D12GraphicsCommandList *list)
{
   ID3D12DescriptorHeap *heaps[2];
   heaps[0] = bind->bind_views.ring_heaps[bind->bind_views.ring_now];
   heaps[1] = bind->bind_samplers.ring_heaps[bind->bind_samplers.ring_now];
   ID3D12GraphicsCommandList_SetDescriptorHeaps(list, 2, heaps);
}

void rsx_d3d12_bind_begin(struct rsx_d3d12_bind *bind, ID3D12GraphicsCommandList *list)
{
   if (!list || !bind->bind_root)
      return;
   ID3D12GraphicsCommandList_SetGraphicsRootSignature(list, bind->bind_root);
   rsx_d3d12_bind_heaps(bind, list);
}

static bool rsx_d3d12_ring_take(struct rsx_d3d12_bind *bind, struct rsx_d3d12_bind_ring *ring,
      const struct rsx_d3d12_commands *commands, uint32_t count,
      D3D12_CPU_DESCRIPTOR_HANDLE *cpu, D3D12_GPU_DESCRIPTOR_HANDLE *gpu)
{
   if (!ring->ring_count || !count || count > ring->ring_size)
      return false;
   if (count > ring->ring_size - ring->ring_at)
   {
      /* Full. The page is the GPU's to read until the list now open has
       * run; on in a page it is past, or a new one */
      UINT64 done = ID3D12Fence_GetCompletedValue(commands->commands_fence);
      uint32_t i, next = RSX_D3D12_BIND_PAGES;

      ring->ring_read[ring->ring_now] = commands->commands_value + 1;
      for (i = 1; i < ring->ring_count; i++)
      {
         uint32_t page = (ring->ring_now + i) % ring->ring_count;
         if (ring->ring_read[page] <= done)
         {
            next = page;
            break;
         }
      }
      if (next == RSX_D3D12_BIND_PAGES)
      {
         if (!rsx_d3d12_ring_add(bind, ring))
            return false;
         next = ring->ring_count - 1;
      }
      ring->ring_now = next;
      ring->ring_at  = 0;
      bind->bind_epoch++;
      if (commands->commands_list)
         rsx_d3d12_bind_heaps(bind, commands->commands_list);
   }
   cpu->ptr = ring->ring_cpu[ring->ring_now].ptr + (SIZE_T)ring->ring_step * ring->ring_at;
   gpu->ptr = ring->ring_gpu[ring->ring_now].ptr + (UINT64)ring->ring_step * ring->ring_at;
   ring->ring_at += count;
   return true;
}

bool rsx_d3d12_bind_views(struct rsx_d3d12_bind *bind, const struct rsx_d3d12_commands *commands,
      uint32_t count, D3D12_CPU_DESCRIPTOR_HANDLE *cpu, D3D12_GPU_DESCRIPTOR_HANDLE *gpu)
{
   return rsx_d3d12_ring_take(bind, &bind->bind_views, commands, count, cpu, gpu);
}

bool rsx_d3d12_bind_samplers(struct rsx_d3d12_bind *bind, const struct rsx_d3d12_commands *commands,
      uint32_t count, D3D12_CPU_DESCRIPTOR_HANDLE *cpu, D3D12_GPU_DESCRIPTOR_HANDLE *gpu)
{
   return rsx_d3d12_ring_take(bind, &bind->bind_samplers, commands, count, cpu, gpu);
}

#endif /* _WIN32 */
