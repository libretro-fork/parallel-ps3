/* What the Direct3D 12 renderer makes for the frontend's temporal
 * upscaler: see d3d12_upscaler.h. Windows only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d12.h>

#include <string.h>

#include "d3d12_upscaler.h"

/* The interface identifiers, defined in libretro_d3d12_device.c */
EXTERN_C const GUID IID_ID3D12Resource;
EXTERN_C const GUID IID_ID3D12DescriptorHeap;

/* The method as the C binary interface has it - the handle through a
 * pointer - which is not how every header declares it */
typedef void (STDMETHODCALLTYPE *rsx_d3d12_upscaler_start_t)(ID3D12DescriptorHeap*, D3D12_CPU_DESCRIPTOR_HANDLE*);

static void rsx_d3d12_upscaler_release(struct rsx_d3d12_commands *commands, IUnknown **object)
{
   if (!*object)
      return;
   if (commands)
      rsx_d3d12_commands_retire(commands, *object);
   else
      IUnknown_Release(*object);
   *object = NULL;
}

static ID3D12Resource *rsx_d3d12_upscaler_texture(ID3D12Device *device, uint32_t width, uint32_t height,
      DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE *cleared)
{
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   ID3D12Resource *texture = NULL;

   memset(&heap, 0, sizeof(heap));
   heap.Type = D3D12_HEAP_TYPE_DEFAULT;
   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
   desc.Width            = width;
   desc.Height           = height;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.Format           = format;
   desc.SampleDesc.Count = 1;
   desc.Flags            = flags;
   if (FAILED(ID3D12Device_CreateCommittedResource(device, &heap, D3D12_HEAP_FLAG_NONE, &desc,
               state, cleared, &IID_ID3D12Resource, (void**)&texture)))
      return NULL;
   return texture;
}

bool rsx_d3d12_upscaler_make(struct rsx_d3d12_upscaler *upscaler, ID3D12Device *device)
{
   D3D12_DESCRIPTOR_HEAP_DESC desc;

   memset(upscaler, 0, sizeof(*upscaler));
   if (!device)
      return false;
   memset(&desc, 0, sizeof(desc));
   desc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
   desc.NumDescriptors = 1;
   if (FAILED(ID3D12Device_CreateDescriptorHeap(device, &desc, &IID_ID3D12DescriptorHeap,
               (void**)&upscaler->upscaler_views)) || !upscaler->upscaler_views)
      return false;
   ((rsx_d3d12_upscaler_start_t)upscaler->upscaler_views->lpVtbl->GetCPUDescriptorHandleForHeapStart)(
         upscaler->upscaler_views, &upscaler->upscaler_motion_view);
   upscaler->upscaler_device = device;
   return true;
}

void rsx_d3d12_upscaler_free(struct rsx_d3d12_upscaler *upscaler, struct rsx_d3d12_commands *commands)
{
   unsigned i;
   for (i = 0; i < RSX_D3D12_UPSCALER_SLOTS; i++)
   {
      rsx_d3d12_upscaler_release(commands, (IUnknown**)&upscaler->upscaler_slots[i].slot_motion);
      rsx_d3d12_upscaler_release(commands, (IUnknown**)&upscaler->upscaler_slots[i].slot_depth);
   }
   rsx_d3d12_upscaler_release(commands, (IUnknown**)&upscaler->upscaler_motion);
   rsx_d3d12_upscaler_release(commands, (IUnknown**)&upscaler->upscaler_views);
   memset(upscaler, 0, sizeof(*upscaler));
}

bool rsx_d3d12_upscaler_size(struct rsx_d3d12_upscaler *upscaler, struct rsx_d3d12_commands *commands,
      uint32_t width, uint32_t height)
{
   D3D12_CLEAR_VALUE cleared;

   if (!upscaler->upscaler_device || !width || !height
         || width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION)
      return false;
   if (upscaler->upscaler_motion && upscaler->upscaler_width == width && upscaler->upscaler_height == height)
      return true;

   rsx_d3d12_upscaler_release(commands, (IUnknown**)&upscaler->upscaler_motion);
   upscaler->upscaler_width  = 0;
   upscaler->upscaler_height = 0;
   upscaler->upscaler_drawn  = false;

   memset(&cleared, 0, sizeof(cleared));
   cleared.Format = RSX_D3D12_UPSCALER_MOTION_FORMAT;
   upscaler->upscaler_motion_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
   upscaler->upscaler_motion = rsx_d3d12_upscaler_texture(upscaler->upscaler_device, width, height,
         RSX_D3D12_UPSCALER_MOTION_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
         upscaler->upscaler_motion_state, &cleared);
   if (!upscaler->upscaler_motion)
      return false;
   ID3D12Device_CreateRenderTargetView(upscaler->upscaler_device, upscaler->upscaler_motion, NULL,
         upscaler->upscaler_motion_view);
   upscaler->upscaler_width  = width;
   upscaler->upscaler_height = height;
   return true;
}

void rsx_d3d12_upscaler_draw(struct rsx_d3d12_upscaler *upscaler, struct rsx_d3d12_commands *commands)
{
   static const float nothing[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

   if (!upscaler->upscaler_motion || !commands->commands_list)
      return;
   if (upscaler->upscaler_motion_state != D3D12_RESOURCE_STATE_RENDER_TARGET)
   {
      rsx_d3d12_commands_transition(commands, upscaler->upscaler_motion, upscaler->upscaler_motion_state,
            D3D12_RESOURCE_STATE_RENDER_TARGET);
      upscaler->upscaler_motion_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
   }
   if (!upscaler->upscaler_drawn)
   {
      ID3D12GraphicsCommandList_ClearRenderTargetView(commands->commands_list, upscaler->upscaler_motion_view,
            nothing, 0, NULL);
      upscaler->upscaler_drawn = true;
   }
}

/* All of from into to, which is of its size and format and is left in the
 * state the frontend reads it in */
static void rsx_d3d12_upscaler_copy(struct rsx_d3d12_commands *commands, ID3D12Resource *to, ID3D12Resource *from)
{
   rsx_d3d12_commands_transition(commands, to, RSX_D3D12_UPSCALER_STATE, D3D12_RESOURCE_STATE_COPY_DEST);
   ID3D12GraphicsCommandList_CopyResource(commands->commands_list, to, from);
   rsx_d3d12_commands_transition(commands, to, D3D12_RESOURCE_STATE_COPY_DEST, RSX_D3D12_UPSCALER_STATE);
}

bool rsx_d3d12_upscaler_frame(struct rsx_d3d12_upscaler *upscaler, struct rsx_d3d12_commands *commands,
      unsigned slot, struct rsx_d3d12_target *depth,
      ID3D12Resource **motion_out, ID3D12Resource **depth_out)
{
   struct rsx_d3d12_upscaler_slot *to;
   D3D12_RESOURCE_STATES was;
   bool drawn = upscaler->upscaler_drawn;

   /* the next frame's first draw clears it */
   upscaler->upscaler_drawn = false;

   if (     !drawn || !upscaler->upscaler_motion || !commands->commands_list || slot >= RSX_D3D12_UPSCALER_SLOTS
         || !depth || !depth->target_texture
         || depth->target_width != upscaler->upscaler_width || depth->target_height != upscaler->upscaler_height)
      return false;

   to = &upscaler->upscaler_slots[slot];
   if (to->slot_width != upscaler->upscaler_width || to->slot_height != upscaler->upscaler_height)
   {
      rsx_d3d12_upscaler_release(commands, (IUnknown**)&to->slot_motion);
      rsx_d3d12_upscaler_release(commands, (IUnknown**)&to->slot_depth);
      to->slot_width  = 0;
      to->slot_height = 0;
   }
   if (!to->slot_motion)
      to->slot_motion = rsx_d3d12_upscaler_texture(upscaler->upscaler_device, upscaler->upscaler_width,
            upscaler->upscaler_height, RSX_D3D12_UPSCALER_MOTION_FORMAT, D3D12_RESOURCE_FLAG_NONE,
            RSX_D3D12_UPSCALER_STATE, NULL);
   /* as the depth buffers are made: copied whole, depth and stencil */
   if (!to->slot_depth)
      to->slot_depth = rsx_d3d12_upscaler_texture(upscaler->upscaler_device, upscaler->upscaler_width,
            upscaler->upscaler_height, DXGI_FORMAT_R24G8_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
            RSX_D3D12_UPSCALER_STATE, NULL);
   if (!to->slot_motion || !to->slot_depth)
      return false;
   to->slot_width  = upscaler->upscaler_width;
   to->slot_height = upscaler->upscaler_height;

   rsx_d3d12_commands_transition(commands, upscaler->upscaler_motion, upscaler->upscaler_motion_state,
         D3D12_RESOURCE_STATE_COPY_SOURCE);
   upscaler->upscaler_motion_state = D3D12_RESOURCE_STATE_COPY_SOURCE;
   rsx_d3d12_upscaler_copy(commands, to->slot_motion, upscaler->upscaler_motion);

   /* the depth buffer is left as it was found */
   was = depth->target_state;
   rsx_d3d12_target_state(commands, depth, D3D12_RESOURCE_STATE_COPY_SOURCE);
   rsx_d3d12_upscaler_copy(commands, to->slot_depth, depth->target_texture);
   rsx_d3d12_target_state(commands, depth, was);

   *motion_out = to->slot_motion;
   *depth_out  = to->slot_depth;
   return true;
}

#endif /* _WIN32 */
