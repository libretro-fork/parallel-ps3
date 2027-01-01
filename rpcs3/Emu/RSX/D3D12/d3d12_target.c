/* The Direct3D 12 renderer's draw targets: see d3d12_target.h. Windows
 * only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d12.h>

#include <string.h>

#include "d3d12_target.h"
#include "../Common/image_copy.h"

/* The interface identifiers, defined in libretro_d3d12_device.c */
EXTERN_C const GUID IID_ID3D12Resource;
EXTERN_C const GUID IID_ID3D12DescriptorHeap;

/* The method as the C binary interface has it - the handle through a
 * pointer - which is not how every header declares it */
typedef void (STDMETHODCALLTYPE *rsx_d3d12_target_start_t)(ID3D12DescriptorHeap*, D3D12_CPU_DESCRIPTOR_HANDLE*);

static bool rsx_d3d12_targets_views(ID3D12Device *device, D3D12_DESCRIPTOR_HEAP_TYPE type,
      ID3D12DescriptorHeap **heap)
{
   D3D12_DESCRIPTOR_HEAP_DESC desc;
   memset(&desc, 0, sizeof(desc));
   desc.Type           = type;
   /* three times as many of the views buffers are read through: one heap
    * for both kinds and the stencil of the one */
   desc.NumDescriptors = type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV ? RSX_D3D12_TARGETS_MAX * 3 : RSX_D3D12_TARGETS_MAX;
   return SUCCEEDED(ID3D12Device_CreateDescriptorHeap(device, &desc, &IID_ID3D12DescriptorHeap, (void**)heap));
}

static D3D12_CPU_DESCRIPTOR_HANDLE rsx_d3d12_targets_view_at(ID3D12Device *device, ID3D12DescriptorHeap *heap,
      D3D12_DESCRIPTOR_HEAP_TYPE type, unsigned index)
{
   D3D12_CPU_DESCRIPTOR_HANDLE handle;
   ((rsx_d3d12_target_start_t)heap->lpVtbl->GetCPUDescriptorHandleForHeapStart)(heap, &handle);
   handle.ptr += (SIZE_T)ID3D12Device_GetDescriptorHandleIncrementSize(device, type) * index;
   return handle;
}

bool rsx_d3d12_targets_make(struct rsx_d3d12_targets *targets, ID3D12Device *device)
{
   void (*release)(void*, struct rsx_d3d12_target*) = targets->targets_release;
   void *user = targets->targets_release_user;

   memset(targets, 0, sizeof(*targets));
   targets->targets_release      = release;
   targets->targets_release_user = user;
   if (!device)
      return false;
   targets->targets_device = device;
   if (     !rsx_d3d12_targets_views(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, &targets->targets_colour_views)
         || !rsx_d3d12_targets_views(device, D3D12_DESCRIPTOR_HEAP_TYPE_DSV, &targets->targets_depth_views)
         || !rsx_d3d12_targets_views(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, &targets->targets_read_views))
   {
      rsx_d3d12_targets_free(targets, NULL);
      return false;
   }
   return true;
}

static void rsx_d3d12_target_release(struct rsx_d3d12_targets *targets, struct rsx_d3d12_commands *commands,
      struct rsx_d3d12_target *target)
{
   if (target->target_texture && targets->targets_release)
      targets->targets_release(targets->targets_release_user, target);
   if (target->target_texture)
   {
      if (commands)
         rsx_d3d12_commands_retire(commands, (IUnknown*)target->target_texture);
      else
         ID3D12Resource_Release(target->target_texture);
   }
   memset(target, 0, sizeof(*target));
}

void rsx_d3d12_targets_free(struct rsx_d3d12_targets *targets, struct rsx_d3d12_commands *commands)
{
   unsigned i;
   for (i = 0; i < RSX_D3D12_TARGETS_MAX; i++)
   {
      rsx_d3d12_target_release(targets, commands, &targets->targets_colour[i]);
      rsx_d3d12_target_release(targets, commands, &targets->targets_depth[i]);
   }
   if (targets->targets_colour_views)
   {
      if (commands)
         rsx_d3d12_commands_retire(commands, (IUnknown*)targets->targets_colour_views);
      else
         ID3D12DescriptorHeap_Release(targets->targets_colour_views);
   }
   if (targets->targets_depth_views)
   {
      if (commands)
         rsx_d3d12_commands_retire(commands, (IUnknown*)targets->targets_depth_views);
      else
         ID3D12DescriptorHeap_Release(targets->targets_depth_views);
   }
   /* only copied from: no list reads it */
   if (targets->targets_read_views)
      ID3D12DescriptorHeap_Release(targets->targets_read_views);
   targets->targets_colour_views = NULL;
   targets->targets_depth_views  = NULL;
   targets->targets_read_views   = NULL;
   targets->targets_now_colour   = NULL;
   targets->targets_now_colours_count = 0;
   targets->targets_now_depth    = NULL;
   targets->targets_now_width    = 0;
   targets->targets_now_height   = 0;
}

void rsx_d3d12_target_state(struct rsx_d3d12_commands *commands, struct rsx_d3d12_target *target,
      D3D12_RESOURCE_STATES state)
{
   if (!target || !target->target_texture || target->target_state == state)
      return;
   rsx_d3d12_commands_transition(commands, target->target_texture, target->target_state, state);
   target->target_state = state;
}

/* As a buffer is before anything is drawn to it */
static void rsx_d3d12_target_nothing(struct rsx_d3d12_commands *commands, struct rsx_d3d12_target *target, bool is_depth)
{
   static const float nothing[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
   if (!commands->commands_list)
      return;
   rsx_d3d12_target_state(commands, target, is_depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET);
   if (is_depth)
      ID3D12GraphicsCommandList_ClearDepthStencilView(commands->commands_list, target->target_view,
            D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 1.0f, 255, 0, NULL);
   else
      ID3D12GraphicsCommandList_ClearRenderTargetView(commands->commands_list, target->target_view, nothing, 0, NULL);
}

static uint32_t rsx_d3d12_targets_scale_of(const struct rsx_d3d12_targets *targets, uint32_t width, uint32_t height)
{
   return targets->targets_unscaled ? 100
      : rsx_image_scale_of(width, height, targets->targets_scale, targets->targets_scale_over);
}

/* The buffer of a kind at address and of that size: found, or made in the
 * place of another (below). NULL when it cannot be made. */
static struct rsx_d3d12_target *rsx_d3d12_target_get(struct rsx_d3d12_targets *targets,
      struct rsx_d3d12_target *of_kind, bool is_depth, struct rsx_d3d12_commands *commands,
      uint32_t address, uint32_t width, uint32_t height, DXGI_FORMAT format)
{
   struct rsx_d3d12_target *found  = NULL;
   struct rsx_d3d12_target *oldest = &of_kind[0];
   struct rsx_d3d12_target *taken = NULL;
   bool oldest_gone = false;
   const uint32_t scale         = rsx_d3d12_targets_scale_of(targets, width, height);
   const uint32_t scaled_width  = rsx_image_scaled_side(width, scale);
   const uint32_t scaled_height = rsx_image_scaled_side(height, scale);
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   D3D12_CLEAR_VALUE cleared;
   unsigned i;

   for (i = 0; i < RSX_D3D12_TARGETS_MAX; i++)
   {
      struct rsx_d3d12_target *target = &of_kind[i];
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
            rsx_d3d12_target_nothing(commands, found, is_depth);
         }
         found->target_kept    = false;
      }
      found->target_used = targets->targets_clock;
      return found;
   }

   found = oldest;
   if (found == targets->targets_now_colour)
   {
      targets->targets_now_colour = NULL;
      targets->targets_now_colours_count = 0;
   }
   if (found == targets->targets_now_depth)
      targets->targets_now_depth = NULL;
   rsx_d3d12_target_release(targets, commands, found);

   memset(&heap, 0, sizeof(heap));
   heap.Type = D3D12_HEAP_TYPE_DEFAULT;
   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
   desc.Width            = scaled_width;
   desc.Height           = scaled_height;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.Format           = is_depth ? DXGI_FORMAT_R24G8_TYPELESS : format;
   desc.SampleDesc.Count = 1;
   desc.Flags            = is_depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
   memset(&cleared, 0, sizeof(cleared));
   cleared.Format = is_depth ? RSX_D3D12_TARGET_DEPTH_FORMAT : format;
   if (is_depth)
      cleared.DepthStencil.Depth = 1.0f;
   found->target_state = is_depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET;
   if (FAILED(ID3D12Device_CreateCommittedResource(targets->targets_device, &heap, D3D12_HEAP_FLAG_NONE, &desc,
               found->target_state, &cleared, &IID_ID3D12Resource, (void**)&found->target_texture))
         || !found->target_texture)
   {
      memset(found, 0, sizeof(*found));
      return NULL;
   }

   i = (unsigned)(found - of_kind);
   if (is_depth)
   {
      D3D12_DEPTH_STENCIL_VIEW_DESC view;
      memset(&view, 0, sizeof(view));
      view.Format        = RSX_D3D12_TARGET_DEPTH_FORMAT;
      view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
      found->target_view = rsx_d3d12_targets_view_at(targets->targets_device, targets->targets_depth_views,
            D3D12_DESCRIPTOR_HEAP_TYPE_DSV, i);
      ID3D12Device_CreateDepthStencilView(targets->targets_device, found->target_texture, &view, found->target_view);
   }
   else
   {
      found->target_view = rsx_d3d12_targets_view_at(targets->targets_device, targets->targets_colour_views,
            D3D12_DESCRIPTOR_HEAP_TYPE_RTV, i);
      ID3D12Device_CreateRenderTargetView(targets->targets_device, found->target_texture, NULL, found->target_view);
   }

   {
      D3D12_SHADER_RESOURCE_VIEW_DESC read;
      memset(&read, 0, sizeof(read));
      read.Format                  = is_depth ? RSX_D3D12_TARGET_DEPTH_READ : format;
      read.ViewDimension           = D3D12_SRV_DIMENSION_TEXTURE2D;
      read.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      read.Texture2D.MipLevels     = 1;
      found->target_read_view = rsx_d3d12_targets_view_at(targets->targets_device, targets->targets_read_views,
            D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, i + (is_depth ? RSX_D3D12_TARGETS_MAX : 0));
      ID3D12Device_CreateShaderResourceView(targets->targets_device, found->target_texture, &read, found->target_read_view);

      if (is_depth)
      {
         read.Format               = DXGI_FORMAT_X24_TYPELESS_G8_UINT;
         read.Texture2D.PlaneSlice = 1;
         found->target_stencil_view = rsx_d3d12_targets_view_at(targets->targets_device, targets->targets_read_views,
               D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, i + RSX_D3D12_TARGETS_MAX * 2);
         ID3D12Device_CreateShaderResourceView(targets->targets_device, found->target_texture, &read, found->target_stencil_view);
      }
   }

   rsx_d3d12_target_nothing(commands, found, is_depth);

   found->target_is_depth = is_depth;
   found->target_address  = address;
   found->target_format   = is_depth ? DXGI_FORMAT_UNKNOWN : format;
   found->target_width    = width;
   found->target_height   = height;
   found->target_scale    = scale;
   found->target_scaled_width  = scaled_width;
   found->target_scaled_height = scaled_height;
   found->target_used     = targets->targets_clock;
   found->target_made     = ++targets->targets_made;
   return found;
}

bool rsx_d3d12_targets_set_many(struct rsx_d3d12_targets *targets, struct rsx_d3d12_commands *commands,
      const uint32_t *colour_addresses, unsigned colours, DXGI_FORMAT colour_format, uint32_t depth_address,
      uint32_t width, uint32_t height)
{
   struct rsx_d3d12_target *found[RSX_D3D12_TARGETS_DRAWN];
   struct rsx_d3d12_target *depth = targets->targets_now_depth;
   unsigned i, k, count = 0;
   const uint32_t scale = rsx_d3d12_targets_scale_of(targets, width, height);
   bool same;

   /* as many as there are before one that is none, or that is there twice */
   if (colours > RSX_D3D12_TARGETS_DRAWN)
      colours = RSX_D3D12_TARGETS_DRAWN;
   for (i = 0; i < colours && colour_addresses[i]; i++)
   {
      for (k = 0; k < i; k++)
         if (colour_addresses[k] == colour_addresses[i])
            break;
      if (k < i)
         break;
      count++;
   }

   if (!targets->targets_device || !width || !height || width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION
         || height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || (!count && !depth_address))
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
      if (!(found[i] = rsx_d3d12_target_get(targets, targets->targets_colour, false,
                  commands, colour_addresses[i], width, height, colour_format)))
         return false;
   if (depth_address && !(depth = rsx_d3d12_target_get(targets, targets->targets_depth, true,
               commands, depth_address, width, height, DXGI_FORMAT_UNKNOWN)))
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

bool rsx_d3d12_targets_set(struct rsx_d3d12_targets *targets, struct rsx_d3d12_commands *commands,
      uint32_t colour_address, uint32_t depth_address,
      uint32_t width, uint32_t height)
{
   return rsx_d3d12_targets_set_many(targets, commands, &colour_address, colour_address ? 1 : 0,
         RSX_D3D12_TARGET_COLOUR_FORMAT, depth_address, width, height);
}

struct rsx_d3d12_target *rsx_d3d12_targets_depth_at(struct rsx_d3d12_targets *targets, uint32_t address)
{
   unsigned i;
   if (!address)
      return NULL;
   for (i = 0; i < RSX_D3D12_TARGETS_MAX; i++)
   {
      struct rsx_d3d12_target *target = &targets->targets_depth[i];
      if (target->target_texture && target->target_address == address)
         return target;
   }
   return NULL;
}

struct rsx_d3d12_target *rsx_d3d12_targets_colour_at(struct rsx_d3d12_targets *targets, uint32_t address)
{
   unsigned i;
   if (!address)
      return NULL;
   for (i = 0; i < RSX_D3D12_TARGETS_MAX; i++)
   {
      struct rsx_d3d12_target *target = &targets->targets_colour[i];
      if (target->target_texture && target->target_address == address)
         return target;
   }
   return NULL;
}

bool rsx_d3d12_targets_size_at(struct rsx_d3d12_targets *targets, uint32_t address,
      uint32_t *width, uint32_t *height)
{
   const struct rsx_d3d12_target *target = rsx_d3d12_targets_colour_at(targets, address);
   if (!target)
      return false;
   *width  = target->target_width;
   *height = target->target_height;
   return true;
}

void rsx_d3d12_targets_bind(struct rsx_d3d12_targets *targets, struct rsx_d3d12_commands *commands)
{
   ID3D12GraphicsCommandList *list = commands->commands_list;
   D3D12_CPU_DESCRIPTOR_HANDLE colours[RSX_D3D12_TARGETS_DRAWN];
   struct rsx_d3d12_target *depth  = targets->targets_now_depth;
   D3D12_VIEWPORT viewport;
   unsigned i;

   if (!list)
      return;
   for (i = 0; i < targets->targets_now_colours_count; i++)
   {
      rsx_d3d12_target_state(commands, targets->targets_now_colours[i], D3D12_RESOURCE_STATE_RENDER_TARGET);
      colours[i] = targets->targets_now_colours[i]->target_view;
   }
   rsx_d3d12_target_state(commands, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE);
   if (targets->targets_extra_view.ptr && i < RSX_D3D12_TARGETS_DRAWN)
      colours[i++] = targets->targets_extra_view;
   ID3D12GraphicsCommandList_OMSetRenderTargets(list, i, i ? colours : NULL, FALSE,
         depth ? &depth->target_view : NULL);

   viewport.TopLeftX = targets->targets_shift_x;
   viewport.TopLeftY = targets->targets_shift_y;
   viewport.Width    = (FLOAT)targets->targets_now_scaled_width;
   viewport.Height   = (FLOAT)targets->targets_now_scaled_height;
   viewport.MinDepth = 0.0f;
   viewport.MaxDepth = 1.0f;
   ID3D12GraphicsCommandList_RSSetViewports(list, 1, &viewport);
}

void rsx_d3d12_targets_clear(struct rsx_d3d12_targets *targets, struct rsx_d3d12_commands *commands,
      int32_t x, int32_t y, int32_t width, int32_t height,
      const float *colour, bool clear_depth, float depth, bool clear_stencil, uint8_t stencil)
{
   ID3D12GraphicsCommandList *list = commands->commands_list;
   const D3D12_RECT *part = NULL;
   D3D12_RECT rect;
   UINT parts = 0;
   unsigned i;

   if (!list)
      return;
   rect.left   = x < 0 ? 0 : x;
   rect.top    = y < 0 ? 0 : y;
   rect.right  = x + width;
   rect.bottom = y + height;
   if (rect.right > (LONG)targets->targets_now_width)
      rect.right = (LONG)targets->targets_now_width;
   if (rect.bottom > (LONG)targets->targets_now_height)
      rect.bottom = (LONG)targets->targets_now_height;
   if (rect.right <= rect.left || rect.bottom <= rect.top)
      return;

   rect.left   = (LONG)rsx_image_scaled((uint32_t)rect.left, targets->targets_now_scale);
   rect.top    = (LONG)rsx_image_scaled((uint32_t)rect.top, targets->targets_now_scale);
   rect.right  = (LONG)rsx_image_scaled((uint32_t)rect.right, targets->targets_now_scale);
   rect.bottom = (LONG)rsx_image_scaled((uint32_t)rect.bottom, targets->targets_now_scale);
   if (rect.right <= rect.left)
      rect.right = rect.left + 1;
   if (rect.bottom <= rect.top)
      rect.bottom = rect.top + 1;

   /* all of the buffers is no rectangle: only then can the GPU note that
    * they are clear instead of writing them, and have its depth test start
    * over */
   if (     rect.left || rect.top
         || (uint32_t)rect.right < targets->targets_now_scaled_width
         || (uint32_t)rect.bottom < targets->targets_now_scaled_height)
   {
      part  = &rect;
      parts = 1;
   }

   for (i = 0; colour && i < targets->targets_now_colours_count; i++)
   {
      rsx_d3d12_target_state(commands, targets->targets_now_colours[i], D3D12_RESOURCE_STATE_RENDER_TARGET);
      ID3D12GraphicsCommandList_ClearRenderTargetView(list, targets->targets_now_colours[i]->target_view, colour, parts, part);
   }

   if ((clear_depth || clear_stencil) && targets->targets_now_depth)
   {
      rsx_d3d12_target_state(commands, targets->targets_now_depth, D3D12_RESOURCE_STATE_DEPTH_WRITE);
      ID3D12GraphicsCommandList_ClearDepthStencilView(list, targets->targets_now_depth->target_view,
            (D3D12_CLEAR_FLAGS)((clear_depth ? D3D12_CLEAR_FLAG_DEPTH : 0) | (clear_stencil ? D3D12_CLEAR_FLAG_STENCIL : 0)),
            depth, stencil, parts, part);
   }
}

static struct rsx_d3d12_target *rsx_d3d12_target_make(struct rsx_d3d12_targets *targets, bool is_depth,
      struct rsx_d3d12_commands *commands, uint32_t address, uint32_t width, uint32_t height,
      DXGI_FORMAT format, struct rsx_d3d12_target *keep)
{
   if (!targets->targets_device || !commands->commands_list || !address || !width || !height
         || width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION
         || (keep && keep->target_address == address))
      return NULL;

   /* the next draw sets what it draws to again: one of those may be what
    * goes */
   targets->targets_now_colour         = NULL;
   targets->targets_now_colours_count  = 0;
   targets->targets_now_depth          = NULL;
   targets->targets_now_width          = 0;
   targets->targets_now_height         = 0;
   memset(targets->targets_now_colours, 0, sizeof(targets->targets_now_colours));

   targets->targets_clock++;
   if (keep)
      keep->target_used = targets->targets_clock;
   return rsx_d3d12_target_get(targets, is_depth ? targets->targets_depth : targets->targets_colour, is_depth, commands, address, width, height, format);
}

struct rsx_d3d12_target *rsx_d3d12_targets_colour_make(struct rsx_d3d12_targets *targets,
      struct rsx_d3d12_commands *commands, uint32_t address, uint32_t width, uint32_t height,
      DXGI_FORMAT format, struct rsx_d3d12_target *keep)
{
   return rsx_d3d12_target_make(targets, false, commands, address, width, height, format, keep);
}

struct rsx_d3d12_target *rsx_d3d12_targets_depth_make(struct rsx_d3d12_targets *targets,
      struct rsx_d3d12_commands *commands, uint32_t address, uint32_t width, uint32_t height,
      struct rsx_d3d12_target *keep)
{
   return rsx_d3d12_target_make(targets, true, commands, address, width, height, DXGI_FORMAT_UNKNOWN, keep);
}

void rsx_d3d12_targets_copy(struct rsx_d3d12_commands *commands, struct rsx_d3d12_target *from,
      uint32_t from_x, uint32_t from_y, struct rsx_d3d12_target *to, uint32_t to_x, uint32_t to_y,
      uint32_t width, uint32_t height)
{
   const D3D12_RESOURCE_STATES from_was = from->target_state;
   const D3D12_RESOURCE_STATES to_was   = to->target_state;
   D3D12_TEXTURE_COPY_LOCATION dst, src;
   D3D12_BOX box;

   if (!commands->commands_list)
      return;
   memset(&dst, 0, sizeof(dst));
   memset(&src, 0, sizeof(src));
   src.pResource = from->target_texture;
   src.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   dst.pResource = to->target_texture;
   dst.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   box.left   = from_x;
   box.top    = from_y;
   box.front  = 0;
   box.right  = from_x + width;
   box.bottom = from_y + height;
   box.back   = 1;

   rsx_d3d12_target_state(commands, from, D3D12_RESOURCE_STATE_COPY_SOURCE);
   rsx_d3d12_target_state(commands, to, D3D12_RESOURCE_STATE_COPY_DEST);
   if (from->target_is_depth)
      /* Direct3D copies no part of a depth buffer */
      ID3D12GraphicsCommandList_CopyResource(commands->commands_list, to->target_texture, from->target_texture);
   else
      ID3D12GraphicsCommandList_CopyTextureRegion(commands->commands_list, &dst, to_x, to_y, 0, &src, &box);
   rsx_d3d12_target_state(commands, from, from_was);
   rsx_d3d12_target_state(commands, to, to_was);
}

int rsx_d3d12_targets_copy_out(struct rsx_d3d12_targets *targets, struct rsx_d3d12_commands *commands,
      uint32_t address, ID3D12Resource *to, D3D12_RESOURCE_STATES to_state,
      uint32_t to_width, uint32_t to_height)
{
   struct rsx_d3d12_target *target = rsx_d3d12_targets_colour_at(targets, address);
   D3D12_TEXTURE_COPY_LOCATION dst, src;
   D3D12_RESOURCE_STATES was;
   D3D12_BOX box;

   if (!to || !target || target->target_format != RSX_D3D12_TARGET_COLOUR_FORMAT || !commands->commands_list)
      return 0;

   box.left   = 0;
   box.top    = 0;
   box.front  = 0;
   box.back   = 1;
   box.right  = to_width  < target->target_scaled_width  ? to_width  : target->target_scaled_width;
   box.bottom = to_height < target->target_scaled_height ? to_height : target->target_scaled_height;

   memset(&dst, 0, sizeof(dst));
   memset(&src, 0, sizeof(src));
   src.pResource = target->target_texture;
   src.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   dst.pResource = to;
   dst.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;

   /* the buffer is left as it was found: most often the one drawn to */
   was = target->target_state;
   rsx_d3d12_target_state(commands, target, D3D12_RESOURCE_STATE_COPY_SOURCE);
   rsx_d3d12_commands_transition(commands, to, to_state, D3D12_RESOURCE_STATE_COPY_DEST);
   ID3D12GraphicsCommandList_CopyTextureRegion(commands->commands_list, &dst, 0, 0, 0, &src, &box);
   rsx_d3d12_commands_transition(commands, to, D3D12_RESOURCE_STATE_COPY_DEST, to_state);
   rsx_d3d12_target_state(commands, target, was);
   return (box.right == to_width && box.bottom == to_height) ? 2 : 1;
}

#endif /* _WIN32 */
