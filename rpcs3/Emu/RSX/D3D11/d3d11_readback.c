/* The Direct3D 11 renderer's copies of what was drawn: see
 * d3d11_readback.h. Windows only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d11_4.h>

#include <string.h>

#include "d3d11_readback.h"

static const GUID rsx_d3d11_readback_iid_device5  = { 0x8ffde202, 0xa0e7, 0x45df, { 0x9e, 0x01, 0xe8, 0x37, 0x80, 0x1b, 0x5e, 0xa0 } };
static const GUID rsx_d3d11_readback_iid_context4 = { 0x917600da, 0xf58c, 0x4c33, { 0x98, 0xd8, 0x3e, 0x15, 0xb3, 0x90, 0xfa, 0x24 } };
static const GUID rsx_d3d11_readback_iid_fence    = { 0xaffde9d1, 0x1df7, 0x4bb7, { 0x8a, 0x34, 0x0f, 0x46, 0x25, 0x1d, 0xab, 0x80 } };

static void rsx_d3d11_readback_fence_make(struct rsx_d3d11_readback *readback, ID3D11Device *device, ID3D11DeviceContext *context)
{
   ID3D11Device5 *device5 = NULL;

   readback->readback_asked = true;
   if (FAILED(ID3D11Device_QueryInterface(device, &rsx_d3d11_readback_iid_device5, (void**)&device5)))
      return;
   if (SUCCEEDED(ID3D11DeviceContext_QueryInterface(context, &rsx_d3d11_readback_iid_context4, (void**)&readback->readback_signal)))
   {
      if (FAILED(ID3D11Device5_CreateFence(device5, 0, D3D11_FENCE_FLAG_NONE, &rsx_d3d11_readback_iid_fence, (void**)&readback->readback_fence)))
      {
         ID3D11DeviceContext4_Release(readback->readback_signal);
         readback->readback_signal = NULL;
         readback->readback_fence  = NULL;
      }
   }
   else
      readback->readback_signal = NULL;
   ID3D11Device5_Release(device5);
}

bool rsx_d3d11_readback_copy(struct rsx_d3d11_readback *readback, ID3D11Device *device, ID3D11DeviceContext *context,
      unsigned slot, const struct rsx_d3d11_target *from)
{
   /* (a depth buffer has no format of its own: depth and stencil together) */
   const DXGI_FORMAT format = from->target_format == DXGI_FORMAT_UNKNOWN ? DXGI_FORMAT_R24G8_TYPELESS : from->target_format;

   if (slot >= RSX_D3D11_READBACK_SLOTS || !from->target_texture)
      return false;

   if (     !readback->readback_slots[slot].slot_texture
         || readback->readback_slots[slot].slot_width  != from->target_scaled_width
         || readback->readback_slots[slot].slot_height != from->target_scaled_height
         || readback->readback_slots[slot].slot_format != format)
   {
      D3D11_TEXTURE2D_DESC desc;
      ID3D11Texture2D *texture = NULL;

      memset(&desc, 0, sizeof(desc));
      desc.Width            = from->target_scaled_width;
      desc.Height           = from->target_scaled_height;
      desc.MipLevels        = 1;
      desc.ArraySize        = 1;
      desc.Format           = format;
      desc.SampleDesc.Count = 1;
      desc.Usage            = D3D11_USAGE_STAGING;
      desc.CPUAccessFlags   = D3D11_CPU_ACCESS_READ;
      if (FAILED(ID3D11Device_CreateTexture2D(device, &desc, NULL, &texture)))
         return false;
      if (readback->readback_slots[slot].slot_texture)
         ID3D11Texture2D_Release(readback->readback_slots[slot].slot_texture);
      readback->readback_slots[slot].slot_texture = texture;
      readback->readback_slots[slot].slot_width   = desc.Width;
      readback->readback_slots[slot].slot_height  = desc.Height;
      readback->readback_slots[slot].slot_format  = desc.Format;
   }

   ID3D11DeviceContext_CopyResource(context, (ID3D11Resource*)readback->readback_slots[slot].slot_texture,
         (ID3D11Resource*)from->target_texture);

   if (!readback->readback_asked)
      rsx_d3d11_readback_fence_make(readback, device, context);
   readback->readback_slots[slot].slot_value = 0;
   if (     readback->readback_fence
         && SUCCEEDED(ID3D11DeviceContext4_Signal(readback->readback_signal, readback->readback_fence, readback->readback_value + 1)))
      readback->readback_slots[slot].slot_value = ++readback->readback_value;
   return true;
}

const void *rsx_d3d11_readback_texels(const struct rsx_d3d11_readback *readback, ID3D11DeviceContext *context,
      unsigned slot, bool wait, uint32_t *row_pitch)
{
   D3D11_MAPPED_SUBRESOURCE mapped;

   if (     slot >= RSX_D3D11_READBACK_SLOTS || !readback->readback_slots[slot].slot_texture
         || ID3D11DeviceContext_Map(context, (ID3D11Resource*)readback->readback_slots[slot].slot_texture, 0,
               D3D11_MAP_READ, wait ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped) != S_OK)
      return NULL;
   *row_pitch = mapped.RowPitch;
   return mapped.pData;
}

void rsx_d3d11_readback_end(const struct rsx_d3d11_readback *readback, ID3D11DeviceContext *context, unsigned slot)
{
   ID3D11DeviceContext_Unmap(context, (ID3D11Resource*)readback->readback_slots[slot].slot_texture, 0);
}

ID3D11Fence *rsx_d3d11_readback_fence_of(const struct rsx_d3d11_readback *readback, unsigned slot, UINT64 *value)
{
   if (slot >= RSX_D3D11_READBACK_SLOTS || !readback->readback_slots[slot].slot_value)
      return NULL;
   *value = readback->readback_slots[slot].slot_value;
   ID3D11Fence_AddRef(readback->readback_fence);
   return readback->readback_fence;
}

void rsx_d3d11_readback_wait(void *fence, uint64_t value)
{
   ID3D11Fence *on = (ID3D11Fence*)fence;

   if (ID3D11Fence_GetCompletedValue(on) < value)
   {
      HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
      if (event)
      {
         if (SUCCEEDED(ID3D11Fence_SetEventOnCompletion(on, value, event)))
            WaitForSingleObject(event, INFINITE);
         CloseHandle(event);
      }
   }
   ID3D11Fence_Release(on);
}

void rsx_d3d11_readback_free(struct rsx_d3d11_readback *readback)
{
   unsigned i;
   for (i = 0; i < RSX_D3D11_READBACK_SLOTS; i++)
      if (readback->readback_slots[i].slot_texture)
         ID3D11Texture2D_Release(readback->readback_slots[i].slot_texture);
   if (readback->readback_fence)
      ID3D11Fence_Release(readback->readback_fence);
   if (readback->readback_signal)
      ID3D11DeviceContext4_Release(readback->readback_signal);
   memset(readback, 0, sizeof(*readback));
}

#endif /* _WIN32 */
