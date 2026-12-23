/* The Direct3D 11 renderer's draw targets: see d3d11_target.h. Windows
 * only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d11_1.h>

#include <string.h>

#include "d3d11_target.h"
#include "../Common/image_copy.h"

static void rsx_d3d11_target_release(struct rsx_d3d11_targets *targets, struct rsx_d3d11_target *target)
{
   if (target->target_texture && targets->targets_release)
      targets->targets_release(targets->targets_release_user, target);
   if (target->target_resource_view)
      ID3D11ShaderResourceView_Release(target->target_resource_view);
   if (target->target_stencil_view)
      ID3D11ShaderResourceView_Release(target->target_stencil_view);
   if (target->target_view)
      ID3D11View_Release(target->target_view);
   if (target->target_texture)
      ID3D11Texture2D_Release(target->target_texture);
   memset(target, 0, sizeof(*target));
}

/* As a buffer is before anything is drawn to it */
static void rsx_d3d11_target_nothing(ID3D11DeviceContext *context, const struct rsx_d3d11_target *target, bool is_depth)
{
   static const float nothing[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
   if (is_depth)
      ID3D11DeviceContext_ClearDepthStencilView(context, (ID3D11DepthStencilView*)target->target_view,
            D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 255);
   else
      ID3D11DeviceContext_ClearRenderTargetView(context, (ID3D11RenderTargetView*)target->target_view, nothing);
}

static uint32_t rsx_d3d11_targets_scale_of(const struct rsx_d3d11_targets *targets, uint32_t width, uint32_t height)
{
   return targets->targets_unscaled ? 100
      : rsx_image_scale_of(width, height, targets->targets_scale, targets->targets_scale_over);
}

/* The buffer of a kind at address and of that size: found, or made in the
 * place of another (below). NULL when it cannot be made. */
static struct rsx_d3d11_target *rsx_d3d11_target_get(struct rsx_d3d11_targets *targets,
      struct rsx_d3d11_target *of_kind, bool is_depth, ID3D11Device *device, ID3D11DeviceContext *context,
      uint32_t address, uint32_t width, uint32_t height, DXGI_FORMAT format)
{
   struct rsx_d3d11_target *found = NULL;
   struct rsx_d3d11_target *oldest = &of_kind[0];
   struct rsx_d3d11_target *taken = NULL;
   bool oldest_gone = false;
   const uint32_t scale         = rsx_d3d11_targets_scale_of(targets, width, height);
   const uint32_t scaled_width  = rsx_image_scaled_side(width, scale);
   const uint32_t scaled_height = rsx_image_scaled_side(height, scale);
   D3D11_TEXTURE2D_DESC desc;
   HRESULT made;
   unsigned i;

   for (i = 0; i < RSX_D3D11_TARGETS_MAX; i++)
   {
      struct rsx_d3d11_target *target = &of_kind[i];
      const uint32_t at = target->target_address ? target->target_address : target->target_was;
      bool gone;

      if (target->target_texture && at == address)
      {
         if (target->target_width == width && target->target_height == height && target->target_scale == scale && (is_depth || target->target_format == format))
            found = target;
         else if (target->target_address)
         {
            /* The game draws something else there: this one is what no
             * lookup finds, and is kept for when it is drawn again */
            target->target_was     = address;
            target->target_address = 0;
            target->target_kept    = !target->target_stale && target->target_watched;
            target->target_stale   = true;
            taken = target;
         }
      }

      /* What gives way: an empty one first, then of those whose place was
       * taken - not just now: it may well be drawn again next - then of
       * all, the one unused longest (the clock's distance, so that it may
       * wrap) */
      gone = target->target_was != 0 && target != taken;
      if (oldest->target_texture && (!target->target_texture || gone > oldest_gone
               || (gone == oldest_gone
                  && targets->targets_clock - target->target_used > targets->targets_clock - oldest->target_used)))
      {
         oldest      = target;
         oldest_gone = gone;
      }
   }

   if (found)
   {
      if (found->target_was)
      {
         /* with what it had, but for a write of the game's to that memory */
         found->target_was     = 0;
         found->target_address = address;
         if (found->target_kept)
            found->target_stale = false;
         else
         {
            found->target_writes = 0;
            found->target_seen   = 0;
            rsx_d3d11_target_nothing(context, found, is_depth);
         }
         found->target_kept    = false;
      }
      found->target_used = targets->targets_clock;
      return found;
   }

   found = oldest;
   if (found == targets->targets_now_colour || found == targets->targets_now_depth)
   {
      /* nothing of what goes stays bound */
      ID3D11DeviceContext_OMSetRenderTargets(context, 0, NULL, NULL);
      if (found == targets->targets_now_colour)
         targets->targets_now_colour = NULL;
      else
         targets->targets_now_depth = NULL;
      targets->targets_now_colours_count = 0;
   }
   rsx_d3d11_target_release(targets, found);

   memset(&desc, 0, sizeof(desc));
   desc.Width            = scaled_width;
   desc.Height           = scaled_height;
   desc.MipLevels        = 1;
   desc.ArraySize        = 1;
   /* depth without a type of its own: drawn to as depth and stencil, read
    * as one channel of depth */
   desc.Format           = is_depth ? DXGI_FORMAT_R24G8_TYPELESS : format;
   desc.SampleDesc.Count = 1;
   desc.Usage            = D3D11_USAGE_DEFAULT;
   desc.BindFlags        = (is_depth ? D3D11_BIND_DEPTH_STENCIL : D3D11_BIND_RENDER_TARGET) | D3D11_BIND_SHADER_RESOURCE;
   if (FAILED(ID3D11Device_CreateTexture2D(device, &desc, NULL, &found->target_texture)))
      return NULL;

   if (is_depth)
   {
      D3D11_DEPTH_STENCIL_VIEW_DESC depth_desc;
      D3D11_SHADER_RESOURCE_VIEW_DESC read_desc;
      memset(&depth_desc, 0, sizeof(depth_desc));
      depth_desc.Format        = DXGI_FORMAT_D24_UNORM_S8_UINT;
      depth_desc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
      memset(&read_desc, 0, sizeof(read_desc));
      read_desc.Format              = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
      read_desc.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE2D;
      read_desc.Texture2D.MipLevels = 1;
      made = ID3D11Device_CreateDepthStencilView(device, (ID3D11Resource*)found->target_texture, &depth_desc,
            (ID3D11DepthStencilView**)&found->target_view);
      if (SUCCEEDED(made))
         made = ID3D11Device_CreateShaderResourceView(device, (ID3D11Resource*)found->target_texture, &read_desc,
               &found->target_resource_view);
      read_desc.Format              = DXGI_FORMAT_X24_TYPELESS_G8_UINT;
      if (SUCCEEDED(made))
         made = ID3D11Device_CreateShaderResourceView(device, (ID3D11Resource*)found->target_texture, &read_desc,
               &found->target_stencil_view);
   }
   else
      made = ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource*)found->target_texture, NULL,
            (ID3D11RenderTargetView**)&found->target_view);
   if (SUCCEEDED(made) && !is_depth)
      made = ID3D11Device_CreateShaderResourceView(device, (ID3D11Resource*)found->target_texture, NULL,
            &found->target_resource_view);
   if (FAILED(made))
   {
      rsx_d3d11_target_release(targets, found);
      return NULL;
   }

   rsx_d3d11_target_nothing(context, found, is_depth);

   found->target_address = address;
   found->target_format  = is_depth ? DXGI_FORMAT_UNKNOWN : format;
   found->target_width   = width;
   found->target_height  = height;
   found->target_scale   = scale;
   found->target_scaled_width  = scaled_width;
   found->target_scaled_height = scaled_height;
   found->target_used    = targets->targets_clock;
   targets->targets_made++;
   return found;
}

bool rsx_d3d11_targets_set_many(struct rsx_d3d11_targets *targets, ID3D11Device *device,
      ID3D11DeviceContext *context, const uint32_t *colour_addresses, unsigned colours, DXGI_FORMAT colour_format, uint32_t depth_address,
      uint32_t width, uint32_t height)
{
   struct rsx_d3d11_target *found[RSX_D3D11_TARGETS_DRAWN];
   struct rsx_d3d11_target *depth = targets->targets_now_depth;
   unsigned i, k, count = 0;
   const uint32_t scale = rsx_d3d11_targets_scale_of(targets, width, height);
   bool same;

   /* as many as there are before one that is none, or that is there twice */
   if (colours > RSX_D3D11_TARGETS_DRAWN)
      colours = RSX_D3D11_TARGETS_DRAWN;
   for (i = 0; i < colours && colour_addresses[i]; i++)
   {
      for (k = 0; k < i; k++)
         if (colour_addresses[k] == colour_addresses[i])
            break;
      if (k < i)
         break;
      count++;
   }

   if (!width || !height || width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION
         || height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || (!count && !depth_address))
      return false;

   /* Most draws go where the last went */
   same = targets->targets_now_width == width && targets->targets_now_height == height
      && targets->targets_now_scale == scale && targets->targets_now_colours_count == count
      && (depth ? depth->target_address : 0) == depth_address;
   for (i = 0; same && i < count; i++)
      same = targets->targets_now_colours[i]->target_address == colour_addresses[i]
         && targets->targets_now_colours[i]->target_format == colour_format;
   if (same)
      return true;

   targets->targets_clock++;
   targets->targets_now_colour         = NULL;
   targets->targets_now_colours_count  = 0;
   targets->targets_now_depth          = NULL;
   targets->targets_now_width          = 0;
   targets->targets_now_height         = 0;
   memset(targets->targets_now_colours, 0, sizeof(targets->targets_now_colours));

   depth = NULL;
   for (i = 0; i < count; i++)
      if (!(found[i] = rsx_d3d11_target_get(targets, targets->targets_colour, false,
                  device, context, colour_addresses[i], width, height, colour_format)))
         return false;
   if (depth_address && !(depth = rsx_d3d11_target_get(targets, targets->targets_depth, true,
               device, context, depth_address, width, height, DXGI_FORMAT_UNKNOWN)))
      return false;

   for (i = 0; i < count; i++)
      targets->targets_now_colours[i] = found[i];
   targets->targets_now_colours_count = count;
   targets->targets_now_colour        = count ? found[0] : NULL;
   targets->targets_now_depth         = depth;
   targets->targets_now_width         = width;
   targets->targets_now_height        = height;
   targets->targets_now_scale         = scale;
   targets->targets_now_scaled_width  = rsx_image_scaled_side(width, scale);
   targets->targets_now_scaled_height = rsx_image_scaled_side(height, scale);
   return true;
}

bool rsx_d3d11_targets_set(struct rsx_d3d11_targets *targets, ID3D11Device *device,
      ID3D11DeviceContext *context, uint32_t colour_address, uint32_t depth_address,
      uint32_t width, uint32_t height)
{
   return rsx_d3d11_targets_set_many(targets, device, context, &colour_address, colour_address ? 1 : 0,
         DXGI_FORMAT_B8G8R8A8_UNORM, depth_address, width, height);
}

struct rsx_d3d11_target *rsx_d3d11_targets_depth_at(struct rsx_d3d11_targets *targets, uint32_t address)
{
   unsigned i;
   if (!address)
      return NULL;
   for (i = 0; i < RSX_D3D11_TARGETS_MAX; i++)
   {
      struct rsx_d3d11_target *target = &targets->targets_depth[i];
      if (target->target_texture && target->target_address == address)
         return target;
   }
   return NULL;
}

struct rsx_d3d11_target *rsx_d3d11_targets_colour_at(struct rsx_d3d11_targets *targets, uint32_t address)
{
   unsigned i;
   if (!address)
      return NULL;
   for (i = 0; i < RSX_D3D11_TARGETS_MAX; i++)
   {
      struct rsx_d3d11_target *target = &targets->targets_colour[i];
      if (target->target_texture && target->target_address == address)
         return target;
   }
   return NULL;
}

static struct rsx_d3d11_target *rsx_d3d11_target_make(struct rsx_d3d11_targets *targets, bool is_depth, ID3D11Device *device,
      ID3D11DeviceContext *context, uint32_t address, uint32_t width, uint32_t height,
      DXGI_FORMAT format, struct rsx_d3d11_target *keep)
{
   if (!address || !width || !height || width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION
         || height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || (keep && keep->target_address == address))
      return NULL;

   /* the next draw sets what it draws to again: one of those may be what
    * goes */
   ID3D11DeviceContext_OMSetRenderTargets(context, 0, NULL, NULL);
   targets->targets_now_colour         = NULL;
   targets->targets_now_colours_count  = 0;
   targets->targets_now_depth          = NULL;
   targets->targets_now_width          = 0;
   targets->targets_now_height         = 0;
   memset(targets->targets_now_colours, 0, sizeof(targets->targets_now_colours));

   targets->targets_clock++;
   if (keep)
      keep->target_used = targets->targets_clock;
   return rsx_d3d11_target_get(targets, is_depth ? targets->targets_depth : targets->targets_colour, is_depth, device, context, address, width, height, format);
}

struct rsx_d3d11_target *rsx_d3d11_targets_colour_make(struct rsx_d3d11_targets *targets, ID3D11Device *device,
      ID3D11DeviceContext *context, uint32_t address, uint32_t width, uint32_t height,
      DXGI_FORMAT format, struct rsx_d3d11_target *keep)
{
   return rsx_d3d11_target_make(targets, false, device, context, address, width, height, format, keep);
}

struct rsx_d3d11_target *rsx_d3d11_targets_depth_make(struct rsx_d3d11_targets *targets, ID3D11Device *device,
      ID3D11DeviceContext *context, uint32_t address, uint32_t width, uint32_t height,
      struct rsx_d3d11_target *keep)
{
   return rsx_d3d11_target_make(targets, true, device, context, address, width, height, DXGI_FORMAT_UNKNOWN, keep);
}

void rsx_d3d11_targets_copy(ID3D11DeviceContext *context, const struct rsx_d3d11_target *from,
      uint32_t from_x, uint32_t from_y, const struct rsx_d3d11_target *to, uint32_t to_x, uint32_t to_y,
      uint32_t width, uint32_t height)
{
   D3D11_BOX box;
   if (from->target_format == DXGI_FORMAT_UNKNOWN)
   {
      /* Direct3D copies no part of a depth buffer */
      ID3D11DeviceContext_CopyResource(context, (ID3D11Resource*)to->target_texture, (ID3D11Resource*)from->target_texture);
      return;
   }
   box.left   = from_x;
   box.top    = from_y;
   box.front  = 0;
   box.right  = from_x + width;
   box.bottom = from_y + height;
   box.back   = 1;
   ID3D11DeviceContext_CopySubresourceRegion(context, (ID3D11Resource*)to->target_texture, 0, to_x, to_y, 0,
         (ID3D11Resource*)from->target_texture, 0, &box);
}

void rsx_d3d11_targets_bind(const struct rsx_d3d11_targets *targets, ID3D11DeviceContext *context)
{
   ID3D11RenderTargetView *colours[RSX_D3D11_TARGETS_DRAWN];
   ID3D11DepthStencilView *depth = targets->targets_now_depth
      ? (ID3D11DepthStencilView*)targets->targets_now_depth->target_view : NULL;
   D3D11_VIEWPORT viewport;
   unsigned i;

   for (i = 0; i < targets->targets_now_colours_count; i++)
      colours[i] = (ID3D11RenderTargetView*)targets->targets_now_colours[i]->target_view;
   ID3D11DeviceContext_OMSetRenderTargets(context, targets->targets_now_colours_count,
         targets->targets_now_colours_count ? colours : NULL, depth);

   viewport.TopLeftX = 0.0f;
   viewport.TopLeftY = 0.0f;
   viewport.Width    = (FLOAT)targets->targets_now_scaled_width;
   viewport.Height   = (FLOAT)targets->targets_now_scaled_height;
   viewport.MinDepth = 0.0f;
   viewport.MaxDepth = 1.0f;
   ID3D11DeviceContext_RSSetViewports(context, 1, &viewport);
}

void rsx_d3d11_targets_free(struct rsx_d3d11_targets *targets, ID3D11DeviceContext *context)
{
   unsigned i;
   if (context)
      ID3D11DeviceContext_OMSetRenderTargets(context, 0, NULL, NULL);
   for (i = 0; i < RSX_D3D11_TARGETS_MAX; i++)
   {
      rsx_d3d11_target_release(targets, &targets->targets_colour[i]);
      rsx_d3d11_target_release(targets, &targets->targets_depth[i]);
   }
   targets->targets_now_colour = NULL;
   targets->targets_now_colours_count = 0;
   targets->targets_now_depth  = NULL;
   targets->targets_now_width  = 0;
   targets->targets_now_height = 0;
}

unsigned rsx_d3d11_targets_clear(const struct rsx_d3d11_targets *targets, ID3D11DeviceContext *context,
      ID3D11DeviceContext1 *context1, int32_t x, int32_t y, int32_t width, int32_t height,
      const float *colour, bool clear_depth, float depth, bool clear_stencil, uint8_t stencil)
{
   D3D11_RECT rect;
   bool       whole;
   unsigned   left = 0;
   unsigned   i;

   rect.left   = x < 0 ? 0 : x;
   rect.top    = y < 0 ? 0 : y;
   rect.right  = x + width;
   rect.bottom = y + height;
   if (rect.right > (LONG)targets->targets_now_width)
      rect.right = (LONG)targets->targets_now_width;
   if (rect.bottom > (LONG)targets->targets_now_height)
      rect.bottom = (LONG)targets->targets_now_height;
   if (rect.right <= rect.left || rect.bottom <= rect.top)
      return 0;

   whole = rect.left == 0 && rect.top == 0 && rect.right == (LONG)targets->targets_now_width
      && rect.bottom == (LONG)targets->targets_now_height;

   rect.left   = (LONG)rsx_image_scaled((uint32_t)rect.left, targets->targets_now_scale);
   rect.top    = (LONG)rsx_image_scaled((uint32_t)rect.top, targets->targets_now_scale);
   rect.right  = (LONG)rsx_image_scaled((uint32_t)rect.right, targets->targets_now_scale);
   rect.bottom = (LONG)rsx_image_scaled((uint32_t)rect.bottom, targets->targets_now_scale);
   if (rect.right <= rect.left)
      rect.right = rect.left + 1;
   if (rect.bottom <= rect.top)
      rect.bottom = rect.top + 1;

   for (i = 0; colour && i < targets->targets_now_colours_count; i++)
   {
      if (whole)
         ID3D11DeviceContext_ClearRenderTargetView(context,
               (ID3D11RenderTargetView*)targets->targets_now_colours[i]->target_view, colour);
      else if (context1)
         ID3D11DeviceContext1_ClearView(context1, targets->targets_now_colours[i]->target_view, colour, &rect, 1);
      else
         left |= RSX_D3D11_CLEAR_LEFT_COLOUR;
   }

   if ((clear_depth || clear_stencil) && targets->targets_now_depth)
   {
      if (whole)
         ID3D11DeviceContext_ClearDepthStencilView(context,
               (ID3D11DepthStencilView*)targets->targets_now_depth->target_view,
               (clear_depth ? D3D11_CLEAR_DEPTH : 0) | (clear_stencil ? D3D11_CLEAR_STENCIL : 0),
               depth, stencil);
      else
         left |= RSX_D3D11_CLEAR_LEFT_DEPTH;
   }
   return left;
}

bool rsx_d3d11_targets_copy_out(const struct rsx_d3d11_targets *targets, ID3D11DeviceContext *context,
      uint32_t address, ID3D11Texture2D *to, uint32_t to_width, uint32_t to_height)
{
   unsigned i;

   if (!to || !address)
      return false;

   for (i = 0; i < RSX_D3D11_TARGETS_MAX; i++)
   {
      const struct rsx_d3d11_target *target = &targets->targets_colour[i];
      if (target->target_texture && target->target_address == address && target->target_format == DXGI_FORMAT_B8G8R8A8_UNORM)
      {
         D3D11_BOX box;
         box.left   = 0;
         box.top    = 0;
         box.front  = 0;
         box.back   = 1;
         box.right  = to_width  < target->target_scaled_width  ? to_width  : target->target_scaled_width;
         box.bottom = to_height < target->target_scaled_height ? to_height : target->target_scaled_height;
         ID3D11DeviceContext_CopySubresourceRegion(context, (ID3D11Resource*)to, 0, 0, 0, 0,
               (ID3D11Resource*)target->target_texture, 0, &box);
         return true;
      }
   }
   return false;
}

void *rsx_d3d11_frame_begin(struct rsx_d3d11_frame_upload *upload, ID3D11Device *device,
      ID3D11DeviceContext *context, uint32_t width, uint32_t height, uint32_t *row_pitch)
{
   D3D11_MAPPED_SUBRESOURCE mapped;

   if (!device || !context || !width || !height)
      return NULL;

   if (!upload->upload_texture || upload->upload_width != width || upload->upload_height != height)
   {
      D3D11_TEXTURE2D_DESC desc;

      rsx_d3d11_frame_free(upload);
      memset(&desc, 0, sizeof(desc));
      desc.Width            = width;
      desc.Height           = height;
      desc.MipLevels        = 1;
      desc.ArraySize        = 1;
      desc.Format           = DXGI_FORMAT_B8G8R8A8_UNORM;
      desc.SampleDesc.Count = 1;
      desc.Usage            = D3D11_USAGE_DYNAMIC;
      desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
      desc.CPUAccessFlags   = D3D11_CPU_ACCESS_WRITE;
      if (FAILED(ID3D11Device_CreateTexture2D(device, &desc, NULL, &upload->upload_texture)))
      {
         upload->upload_texture = NULL;
         return NULL;
      }
      upload->upload_width  = width;
      upload->upload_height = height;
   }

   /* the frame before may still be copied from: the driver gives other
    * memory for this one */
   memset(&mapped, 0, sizeof(mapped));
   if (FAILED(ID3D11DeviceContext_Map(context, (ID3D11Resource*)upload->upload_texture, 0,
               D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
      return NULL;
   *row_pitch = mapped.RowPitch;
   return mapped.pData;
}

void rsx_d3d11_frame_end(struct rsx_d3d11_frame_upload *upload, ID3D11DeviceContext *context, ID3D11Texture2D *to)
{
   ID3D11DeviceContext_Unmap(context, (ID3D11Resource*)upload->upload_texture, 0);
   if (to)
      ID3D11DeviceContext_CopySubresourceRegion(context, (ID3D11Resource*)to, 0, 0, 0, 0,
            (ID3D11Resource*)upload->upload_texture, 0, NULL);
}

void rsx_d3d11_frame_free(struct rsx_d3d11_frame_upload *upload)
{
   if (upload->upload_texture)
      ID3D11Texture2D_Release(upload->upload_texture);
   memset(upload, 0, sizeof(*upload));
}

#endif
