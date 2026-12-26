/* The Direct3D 12 renderer's copies of what was drawn: see
 * d3d12_readback.h. Windows only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d12.h>

#include <string.h>

#include "d3d12_readback.h"

/* Defined in libretro_d3d12_device.c */
EXTERN_C const GUID IID_ID3D12Resource;

static uint32_t rsx_d3d12_readback_texel(DXGI_FORMAT format)
{
   switch (format)
   {
      case DXGI_FORMAT_R8_UNORM:           return 1;
      case DXGI_FORMAT_R8G8_UNORM:         return 2;
      case DXGI_FORMAT_R32_FLOAT:
      case DXGI_FORMAT_B8G8R8A8_UNORM:     return 4;
      case DXGI_FORMAT_R16G16B16A16_FLOAT: return 8;
      case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16;
      default:                             return 0;
   }
}

bool rsx_d3d12_readback_copy(struct rsx_d3d12_readback *readback, struct rsx_d3d12_commands *commands,
      unsigned slot, struct rsx_d3d12_target *from)
{
   /* Depth is a plane of 32 bits a texel, and the stencil another, of a
    * byte each, which goes after it */
   const uint32_t texel = from->target_is_depth ? 4 : rsx_d3d12_readback_texel(from->target_format);
   const uint32_t pitch = (from->target_scaled_width * texel + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1)
      & ~(uint32_t)(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
   const uint32_t stencil_pitch = !from->target_is_depth ? 0
      : (from->target_scaled_width + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) & ~(uint32_t)(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
   const uint32_t stencil = !from->target_is_depth ? 0
      : (pitch * from->target_scaled_height + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1) & ~(uint32_t)(D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1);
   const UINT64 size    = from->target_is_depth ? stencil + (UINT64)stencil_pitch * from->target_scaled_height
      : (UINT64)pitch * from->target_scaled_height;
   D3D12_TEXTURE_COPY_LOCATION dst, src;
   D3D12_RESOURCE_STATES was;

   if (slot >= RSX_D3D12_READBACK_SLOTS || !texel || !size || !from->target_texture || !commands->commands_list)
      return false;

   if (readback->readback_slots[slot].slot_size < size)
   {
      D3D12_HEAP_PROPERTIES heap;
      D3D12_RESOURCE_DESC desc;
      ID3D12Resource *buffer = NULL;
      void *mapped = NULL;

      memset(&heap, 0, sizeof(heap));
      memset(&desc, 0, sizeof(desc));
      heap.Type             = D3D12_HEAP_TYPE_READBACK;
      desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
      desc.Width            = size;
      desc.Height           = 1;
      desc.DepthOrArraySize = 1;
      desc.MipLevels        = 1;
      desc.SampleDesc.Count = 1;
      desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
      if (FAILED(ID3D12Device_CreateCommittedResource(commands->commands_device, &heap, D3D12_HEAP_FLAG_NONE, &desc,
                  D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&buffer)))
         return false;
      if (FAILED(ID3D12Resource_Map(buffer, 0, NULL, &mapped)))
      {
         ID3D12Resource_Release(buffer);
         return false;
      }
      rsx_d3d12_commands_retire(commands, (IUnknown*)readback->readback_slots[slot].slot_buffer);
      readback->readback_slots[slot].slot_buffer = buffer;
      readback->readback_slots[slot].slot_mapped = mapped;
      readback->readback_slots[slot].slot_size   = size;
      if (!commands->commands_list)
         return false;
   }

   memset(&dst, 0, sizeof(dst));
   memset(&src, 0, sizeof(src));
   src.pResource = from->target_texture;
   src.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   dst.pResource = readback->readback_slots[slot].slot_buffer;
   dst.Type      = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
   dst.PlacedFootprint.Footprint.Format   = from->target_is_depth ? DXGI_FORMAT_R32_TYPELESS : from->target_format;
   dst.PlacedFootprint.Footprint.Width    = from->target_scaled_width;
   dst.PlacedFootprint.Footprint.Height   = from->target_scaled_height;
   dst.PlacedFootprint.Footprint.Depth    = 1;
   dst.PlacedFootprint.Footprint.RowPitch = pitch;

   /* the buffer is left as it was found */
   was = from->target_state;
   rsx_d3d12_target_state(commands, from, D3D12_RESOURCE_STATE_COPY_SOURCE);
   ID3D12GraphicsCommandList_CopyTextureRegion(commands->commands_list, &dst, 0, 0, 0, &src, NULL);
   if (from->target_is_depth)
   {
      src.SubresourceIndex                   = 1;
      dst.PlacedFootprint.Offset             = stencil;
      dst.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_R8_TYPELESS;
      dst.PlacedFootprint.Footprint.RowPitch = stencil_pitch;
      ID3D12GraphicsCommandList_CopyTextureRegion(commands->commands_list, &dst, 0, 0, 0, &src, NULL);
   }
   rsx_d3d12_target_state(commands, from, was);

   readback->readback_slots[slot].slot_row_pitch = pitch;
   readback->readback_slots[slot].slot_stencil   = stencil;
   readback->readback_slots[slot].slot_stencil_pitch = stencil_pitch;
   readback->readback_slots[slot].slot_value     = commands->commands_value + 1;
   return true;
}

const void *rsx_d3d12_readback_texels(const struct rsx_d3d12_readback *readback, const struct rsx_d3d12_commands *commands,
      unsigned slot, uint32_t *row_pitch)
{
   if (     slot >= RSX_D3D12_READBACK_SLOTS || !readback->readback_slots[slot].slot_mapped
         || !rsx_d3d12_commands_done(commands, readback->readback_slots[slot].slot_value))
      return NULL;
   *row_pitch = readback->readback_slots[slot].slot_row_pitch;
   return readback->readback_slots[slot].slot_mapped;
}

ID3D12Fence *rsx_d3d12_readback_fence(const struct rsx_d3d12_readback *readback, const struct rsx_d3d12_commands *commands,
      unsigned slot, UINT64 *value)
{
   if (slot >= RSX_D3D12_READBACK_SLOTS || readback->readback_slots[slot].slot_value > commands->commands_value)
      return NULL;
   *value = readback->readback_slots[slot].slot_value;
   ID3D12Fence_AddRef(commands->commands_fence);
   return commands->commands_fence;
}

void rsx_d3d12_readback_wait(void *fence, uint64_t value)
{
   ID3D12Fence *on = (ID3D12Fence*)fence;

   if (ID3D12Fence_GetCompletedValue(on) < value)
   {
      HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
      if (event)
      {
         if (SUCCEEDED(ID3D12Fence_SetEventOnCompletion(on, value, event)))
            WaitForSingleObject(event, INFINITE);
         CloseHandle(event);
      }
   }
   ID3D12Fence_Release(on);
}

void rsx_d3d12_readback_free(struct rsx_d3d12_readback *readback, struct rsx_d3d12_commands *commands)
{
   unsigned i;
   for (i = 0; i < RSX_D3D12_READBACK_SLOTS; i++)
   {
      ID3D12Resource *buffer = readback->readback_slots[i].slot_buffer;
      if (!buffer)
         continue;
      if (commands)
         rsx_d3d12_commands_retire(commands, (IUnknown*)buffer);
      else
         ID3D12Resource_Release(buffer);
   }
   memset(readback, 0, sizeof(*readback));
}

#endif /* _WIN32 */
