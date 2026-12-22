/* The Direct3D 11 renderer's heaps: see d3d11_heap.h. Windows only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d11_1.h>

#include <string.h>

#include "d3d11_heap.h"

void rsx_d3d11_heap_caps_of(struct rsx_d3d11_heap_caps *caps, ID3D11Device *device, ID3D11DeviceContext1 *context1)
{
   D3D11_FEATURE_DATA_D3D11_OPTIONS options;

   memset(caps, 0, sizeof(*caps));
   memset(&options, 0, sizeof(options));
   if (!context1 || FAILED(ID3D11Device_CheckFeatureSupport(device, D3D11_FEATURE_D3D11_OPTIONS,
               &options, sizeof(options))))
      return;

   caps->caps_context1 = context1;
   /* a window is no use where every block starts the buffer over */
   caps->caps_append_constants = options.ConstantBufferOffsetting && options.MapNoOverwriteOnDynamicConstantBuffer;
   caps->caps_append_views     = options.MapNoOverwriteOnDynamicBufferSRV != 0;
}

bool rsx_d3d11_heap_make(struct rsx_d3d11_heap *heap, ID3D11Device *device,
      const struct rsx_d3d11_heap_caps *caps, enum rsx_d3d11_heap_kind kind, uint32_t size)
{
   D3D11_BUFFER_DESC desc;

   memset(heap, 0, sizeof(*heap));
   if (!size || (size & (RSX_D3D11_HEAP_WINDOW_ALIGN - 1)))
      return false;

   memset(&desc, 0, sizeof(desc));
   desc.ByteWidth      = size;
   desc.Usage          = D3D11_USAGE_DYNAMIC;
   desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
   desc.BindFlags      = kind == RSX_D3D11_HEAP_CONSTANTS ? D3D11_BIND_CONSTANT_BUFFER
      : kind == RSX_D3D11_HEAP_INDICES ? D3D11_BIND_INDEX_BUFFER : D3D11_BIND_SHADER_RESOURCE;
   desc.MiscFlags      = kind == RSX_D3D11_HEAP_RAW ? D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS : 0;
   if (FAILED(ID3D11Device_CreateBuffer(device, &desc, NULL, &heap->heap_buffer)))
      return false;

   if (kind == RSX_D3D11_HEAP_TEXELS || kind == RSX_D3D11_HEAP_RAW)
   {
      D3D11_SHADER_RESOURCE_VIEW_DESC view;
      memset(&view, 0, sizeof(view));
      view.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
      if (kind == RSX_D3D11_HEAP_RAW)
      {
         view.Format               = DXGI_FORMAT_R32_TYPELESS;
         view.BufferEx.NumElements = size / 4;
         view.BufferEx.Flags       = D3D11_BUFFEREX_SRV_FLAG_RAW;
      }
      else
      {
         view.Format               = DXGI_FORMAT_R8_UINT;
         view.BufferEx.NumElements = size;
      }
      if (FAILED(ID3D11Device_CreateShaderResourceView(device, (ID3D11Resource*)heap->heap_buffer,
                  &view, &heap->heap_view)))
      {
         ID3D11Buffer_Release(heap->heap_buffer);
         heap->heap_buffer = NULL;
         return false;
      }
   }

   heap->heap_size    = size;
   heap->heap_kind    = (uint8_t)kind;
   heap->heap_appends = kind == RSX_D3D11_HEAP_CONSTANTS ? caps->caps_append_constants
      : kind == RSX_D3D11_HEAP_INDICES ? true : caps->caps_append_views;
   heap->heap_fresh   = true;
   return true;
}

void rsx_d3d11_heap_free(struct rsx_d3d11_heap *heap)
{
   if (heap->heap_view)
      ID3D11ShaderResourceView_Release(heap->heap_view);
   if (heap->heap_buffer)
      ID3D11Buffer_Release(heap->heap_buffer);
   memset(heap, 0, sizeof(*heap));
}

void *rsx_d3d11_heap_alloc(struct rsx_d3d11_heap *heap, ID3D11DeviceContext *context,
      uint32_t size, uint32_t align, uint32_t *offset)
{
   uint32_t at = (heap->heap_at + align - 1) & ~(align - 1);

   if (!heap->heap_buffer || !size || size > heap->heap_size)
      return NULL;

   if (at > heap->heap_size || size > heap->heap_size - at)
   {
      /* Full: started over, on memory the driver has free */
      if (heap->heap_mapped)
      {
         ID3D11DeviceContext_Unmap(context, (ID3D11Resource*)heap->heap_buffer, 0);
         heap->heap_mapped = NULL;
      }
      heap->heap_fresh = true;
      heap->heap_epoch++;
      at = 0;
   }

   if (!heap->heap_mapped)
   {
      D3D11_MAPPED_SUBRESOURCE map;
      if (FAILED(ID3D11DeviceContext_Map(context, (ID3D11Resource*)heap->heap_buffer, 0,
                  heap->heap_fresh ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE, 0, &map)))
         return NULL;
      heap->heap_mapped = (uint8_t*)map.pData;
      heap->heap_fresh  = false;
   }

   heap->heap_at = at + size;
   *offset       = at;
   return heap->heap_mapped + at;
}

void rsx_d3d11_heap_flush(struct rsx_d3d11_heap *heap, ID3D11DeviceContext *context)
{
   if (!heap->heap_mapped)
      return;
   ID3D11DeviceContext_Unmap(context, (ID3D11Resource*)heap->heap_buffer, 0);
   heap->heap_mapped = NULL;
   /* Where it cannot be written on once the GPU may be reading it, the next
    * block starts it over: one draw's blocks are all it ever holds */
   if (!heap->heap_appends)
      heap->heap_at = heap->heap_size + 1;
}

uint32_t rsx_d3d11_heap_window_start(const struct rsx_d3d11_heap *heap, uint32_t offset)
{
   return heap->heap_appends ? offset & ~(RSX_D3D11_HEAP_WINDOW_ALIGN - 1) : 0;
}

void rsx_d3d11_heap_bind_window(const struct rsx_d3d11_heap *heap, const struct rsx_d3d11_heap_caps *caps,
      ID3D11DeviceContext *context, unsigned stage, unsigned slot, uint32_t offset, uint32_t size)
{
   ID3D11Buffer *buffer = heap->heap_buffer;

   if (heap->heap_appends && caps->caps_context1)
   {
      UINT first = offset / 16;
      UINT count = (size + RSX_D3D11_HEAP_WINDOW_ALIGN - 1) / RSX_D3D11_HEAP_WINDOW_ALIGN * 16;
      UINT room  = (heap->heap_size - offset) / 16;
      if (count > room)
         count = room & ~15u;
      if (count > RSX_D3D11_HEAP_WINDOW_MAX / 16)
         count = RSX_D3D11_HEAP_WINDOW_MAX / 16;
      if (stage)
         ID3D11DeviceContext1_PSSetConstantBuffers1(caps->caps_context1, slot, 1, &buffer, &first, &count);
      else
         ID3D11DeviceContext1_VSSetConstantBuffers1(caps->caps_context1, slot, 1, &buffer, &first, &count);
      return;
   }

   /* No windows: the heap is one block, from its start */
   if (stage)
      ID3D11DeviceContext_PSSetConstantBuffers(context, slot, 1, &buffer);
   else
      ID3D11DeviceContext_VSSetConstantBuffers(context, slot, 1, &buffer);
}

#endif /* _WIN32 */
