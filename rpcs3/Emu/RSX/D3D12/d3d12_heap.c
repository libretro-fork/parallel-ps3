/* The Direct3D 12 renderer's heaps: see d3d12_heap.h. Windows only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d12.h>

#include <string.h>

#include "d3d12_heap.h"

/* The interface identifier, defined in libretro_d3d12_device.c */
EXTERN_C const GUID IID_ID3D12Resource;

/* Named here, as <d3d12.h> has them only from the Agility SDK 1.613 on. The
 * values are the API's. */
#define RSX_D3D12_HEAP_TYPE_GPU_UPLOAD   ((D3D12_HEAP_TYPE)5)
#define RSX_D3D12_HEAP_FEATURE_OPTIONS16 ((D3D12_FEATURE)45)

struct rsx_d3d12_heap_options16
{
   BOOL options_dynamic_depth_bias;
   BOOL options_gpu_upload_heap;
};

D3D12_HEAP_TYPE rsx_d3d12_heap_type(ID3D12Device *device, bool fast)
{
   struct rsx_d3d12_heap_options16 options;
   memset(&options, 0, sizeof(options));
   /* (a runtime from before the question refuses it) */
   if (     fast && device
         && SUCCEEDED(ID3D12Device_CheckFeatureSupport(device, RSX_D3D12_HEAP_FEATURE_OPTIONS16, &options, sizeof(options)))
         && options.options_gpu_upload_heap)
      return RSX_D3D12_HEAP_TYPE_GPU_UPLOAD;
   return D3D12_HEAP_TYPE_UPLOAD;
}

static bool rsx_d3d12_heap_add(struct rsx_d3d12_heap *heap)
{
   D3D12_HEAP_PROPERTIES props;
   D3D12_RESOURCE_DESC desc;
   D3D12_RANGE none;
   uint32_t at = heap->heap_count;
   void *mapped = NULL;
   HRESULT hr;

   if (at >= RSX_D3D12_HEAP_PAGES)
      return false;
   memset(&props, 0, sizeof(props));
   props.Type = heap->heap_type;
   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width            = heap->heap_size;
   desc.Height           = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   hr = ID3D12Device_CreateCommittedResource(heap->heap_device, &props, D3D12_HEAP_FLAG_NONE, &desc,
         D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &IID_ID3D12Resource, (void**)&heap->heap_pages[at]);
   if (FAILED(hr) && heap->heap_type != D3D12_HEAP_TYPE_UPLOAD)
   {
      props.Type = D3D12_HEAP_TYPE_UPLOAD;
      hr         = ID3D12Device_CreateCommittedResource(heap->heap_device, &props, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_GENERIC_READ, NULL, &IID_ID3D12Resource, (void**)&heap->heap_pages[at]);
   }
   if (FAILED(hr))
   {
      heap->heap_pages[at] = NULL;
      return false;
   }
   /* written only: nothing of it is read here */
   none.Begin = none.End = 0;
   if (FAILED(ID3D12Resource_Map(heap->heap_pages[at], 0, &none, &mapped)) || !mapped)
   {
      ID3D12Resource_Release(heap->heap_pages[at]);
      heap->heap_pages[at] = NULL;
      return false;
   }
   heap->heap_mapped[at]    = (uint8_t*)mapped;
   heap->heap_addresses[at] = ID3D12Resource_GetGPUVirtualAddress(heap->heap_pages[at]);
   heap->heap_read[at]      = 0;
   heap->heap_count++;
   return true;
}

bool rsx_d3d12_heap_make(struct rsx_d3d12_heap *heap, ID3D12Device *device, D3D12_HEAP_TYPE type, uint32_t size, uint32_t pages)
{
   memset(heap, 0, sizeof(*heap));
   if (!device || !size || (size & 255u))
      return false;
   heap->heap_device = device;
   heap->heap_type   = type;
   heap->heap_size   = size;
   while (heap->heap_count < pages && rsx_d3d12_heap_add(heap)) { }
   if (!heap->heap_count)
   {
      memset(heap, 0, sizeof(*heap));
      return false;
   }
   return true;
}

void rsx_d3d12_heap_free(struct rsx_d3d12_heap *heap)
{
   uint32_t i;
   for (i = 0; i < heap->heap_count; i++)
      ID3D12Resource_Release(heap->heap_pages[i]);
   memset(heap, 0, sizeof(*heap));
}

void *rsx_d3d12_heap_alloc(struct rsx_d3d12_heap *heap, const struct rsx_d3d12_commands *commands,
      uint32_t size, uint32_t align, uint32_t *offset)
{
   uint32_t at;

   if (!heap->heap_count || !size || size > heap->heap_size)
      return NULL;
   at = (heap->heap_at + (align - 1u)) & ~(align - 1u);
   if (at > heap->heap_size || size > heap->heap_size - at)
   {
      /* Full. The page is the GPU's to read until the list now open has
       * run; on in a page it is past, or a new one */
      UINT64 done = ID3D12Fence_GetCompletedValue(commands->commands_fence);
      uint32_t i, next = RSX_D3D12_HEAP_PAGES;

      heap->heap_read[heap->heap_now] = commands->commands_value + 1;
      for (i = 1; i < heap->heap_count; i++)
      {
         uint32_t page = (heap->heap_now + i) % heap->heap_count;
         if (heap->heap_read[page] <= done)
         {
            next = page;
            break;
         }
      }
      if (next == RSX_D3D12_HEAP_PAGES)
      {
         if (!rsx_d3d12_heap_add(heap))
            return NULL;
         next = heap->heap_count - 1;
      }
      heap->heap_now = next;
      heap->heap_epoch++;
      at = 0;
   }
   heap->heap_at = at + size;
   *offset       = at;
   return heap->heap_mapped[heap->heap_now] + at;
}

ID3D12Resource *rsx_d3d12_heap_page(const struct rsx_d3d12_heap *heap)
{
   return heap->heap_count ? heap->heap_pages[heap->heap_now] : NULL;
}

D3D12_GPU_VIRTUAL_ADDRESS rsx_d3d12_heap_address(const struct rsx_d3d12_heap *heap, uint32_t offset)
{
   return heap->heap_count ? heap->heap_addresses[heap->heap_now] + offset : 0;
}

#endif /* _WIN32 */
