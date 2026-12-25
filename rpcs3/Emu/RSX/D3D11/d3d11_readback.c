/* The Direct3D 11 renderer's copies of what was drawn: see
 * d3d11_readback.h. Windows only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d11.h>

#include <string.h>

#include "d3d11_readback.h"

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

void rsx_d3d11_readback_free(struct rsx_d3d11_readback *readback)
{
   unsigned i;
   for (i = 0; i < RSX_D3D11_READBACK_SLOTS; i++)
      if (readback->readback_slots[i].slot_texture)
         ID3D11Texture2D_Release(readback->readback_slots[i].slot_texture);
   memset(readback, 0, sizeof(*readback));
}

#endif /* _WIN32 */
