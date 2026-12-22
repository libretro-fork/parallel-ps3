/* The Direct3D 11 renderer's draw target: see d3d11_target.h. Windows only.
 * C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d11_1.h>

#include <string.h>

#include "d3d11_target.h"

void rsx_d3d11_target_free(struct rsx_d3d11_target *target)
{
   if (target->target_depth_view)
      ID3D11DepthStencilView_Release(target->target_depth_view);
   if (target->target_depth)
      ID3D11Texture2D_Release(target->target_depth);
   if (target->target_colour_view)
      ID3D11RenderTargetView_Release(target->target_colour_view);
   if (target->target_colour)
      ID3D11Texture2D_Release(target->target_colour);
   memset(target, 0, sizeof(*target));
}

bool rsx_d3d11_target_size(struct rsx_d3d11_target *target, ID3D11Device *device,
      ID3D11DeviceContext *context, uint32_t width, uint32_t height)
{
   static const float black[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
   D3D11_TEXTURE2D_DESC desc;

   if (target->target_colour && target->target_width == width && target->target_height == height)
      return true;

   /* No such size: the one there is stays as it is, and is not drawn to */
   if (!width || !height || width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION
         || height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)
      return false;

   /* Nothing of the old one stays bound */
   ID3D11DeviceContext_OMSetRenderTargets(context, 0, NULL, NULL);
   rsx_d3d11_target_free(target);

   memset(&desc, 0, sizeof(desc));
   desc.Width            = width;
   desc.Height           = height;
   desc.MipLevels        = 1;
   desc.ArraySize        = 1;
   desc.Format           = DXGI_FORMAT_B8G8R8A8_UNORM;
   desc.SampleDesc.Count = 1;
   desc.Usage            = D3D11_USAGE_DEFAULT;
   desc.BindFlags        = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
   if (FAILED(ID3D11Device_CreateTexture2D(device, &desc, NULL, &target->target_colour))
         || FAILED(ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource*)target->target_colour,
               NULL, &target->target_colour_view)))
   {
      rsx_d3d11_target_free(target);
      return false;
   }

   desc.Format    = DXGI_FORMAT_D24_UNORM_S8_UINT;
   desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
   if (FAILED(ID3D11Device_CreateTexture2D(device, &desc, NULL, &target->target_depth))
         || FAILED(ID3D11Device_CreateDepthStencilView(device, (ID3D11Resource*)target->target_depth,
               NULL, &target->target_depth_view)))
   {
      rsx_d3d11_target_free(target);
      return false;
   }

   target->target_width  = width;
   target->target_height = height;
   ID3D11DeviceContext_ClearRenderTargetView(context, target->target_colour_view, black);
   ID3D11DeviceContext_ClearDepthStencilView(context, target->target_depth_view,
         D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
   return true;
}

void rsx_d3d11_target_clear(const struct rsx_d3d11_target *target, ID3D11DeviceContext *context,
      ID3D11DeviceContext1 *context1, int32_t x, int32_t y, int32_t width, int32_t height,
      const float *colour, bool clear_depth, float depth, bool clear_stencil, uint8_t stencil)
{
   D3D11_RECT rect;
   bool       whole;

   if (!target->target_colour)
      return;

   rect.left   = x < 0 ? 0 : x;
   rect.top    = y < 0 ? 0 : y;
   rect.right  = x + width;
   rect.bottom = y + height;
   if (rect.right > (LONG)target->target_width)
      rect.right = (LONG)target->target_width;
   if (rect.bottom > (LONG)target->target_height)
      rect.bottom = (LONG)target->target_height;
   if (rect.right <= rect.left || rect.bottom <= rect.top)
      return;

   whole = rect.left == 0 && rect.top == 0 && rect.right == (LONG)target->target_width
      && rect.bottom == (LONG)target->target_height;

   if (colour)
   {
      if (whole)
         ID3D11DeviceContext_ClearRenderTargetView(context, target->target_colour_view, colour);
      else if (context1)
         ID3D11DeviceContext1_ClearView(context1, (ID3D11View*)target->target_colour_view, colour, &rect, 1);
   }

   if (clear_depth || clear_stencil)
   {
      if (whole)
         ID3D11DeviceContext_ClearDepthStencilView(context, target->target_depth_view,
               (clear_depth ? D3D11_CLEAR_DEPTH : 0) | (clear_stencil ? D3D11_CLEAR_STENCIL : 0),
               depth, stencil);
      else if (context1 && clear_depth)
      {
         /* ClearView of a depth and stencil view clears its depth alone,
          * to the first of the four values */
         float value[4];
         value[0] = depth;
         value[1] = value[2] = value[3] = 0.0f;
         ID3D11DeviceContext1_ClearView(context1, (ID3D11View*)target->target_depth_view, value, &rect, 1);
      }
   }
}

void rsx_d3d11_target_copy_out(const struct rsx_d3d11_target *target, ID3D11DeviceContext *context,
      ID3D11Texture2D *to, uint32_t to_width, uint32_t to_height)
{
   D3D11_BOX box;

   if (!target->target_colour || !to)
      return;

   box.left   = 0;
   box.top    = 0;
   box.front  = 0;
   box.back   = 1;
   box.right  = to_width  < target->target_width  ? to_width  : target->target_width;
   box.bottom = to_height < target->target_height ? to_height : target->target_height;
   ID3D11DeviceContext_CopySubresourceRegion(context, (ID3D11Resource*)to, 0, 0, 0, 0,
         (ID3D11Resource*)target->target_colour, 0, &box);
}

#endif
