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
   /* the motion buffer's, then two for each set's drawn copies */
   desc.NumDescriptors = 1 + RSX_D3D12_UPSCALER_SETS * 2;
   if (FAILED(ID3D12Device_CreateDescriptorHeap(device, &desc, &IID_ID3D12DescriptorHeap,
               (void**)&upscaler->upscaler_views)) || !upscaler->upscaler_views)
      return false;
   ((rsx_d3d12_upscaler_start_t)upscaler->upscaler_views->lpVtbl->GetCPUDescriptorHandleForHeapStart)(
         upscaler->upscaler_views, &upscaler->upscaler_motion_view);
   upscaler->upscaler_view_step = ID3D12Device_GetDescriptorHandleIncrementSize(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

   desc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
   desc.NumDescriptors = 1;
   if (FAILED(ID3D12Device_CreateDescriptorHeap(device, &desc, &IID_ID3D12DescriptorHeap,
               (void**)&upscaler->upscaler_read_views)) || !upscaler->upscaler_read_views)
   {
      ID3D12DescriptorHeap_Release(upscaler->upscaler_views);
      memset(upscaler, 0, sizeof(*upscaler));
      return false;
   }
   ((rsx_d3d12_upscaler_start_t)upscaler->upscaler_read_views->lpVtbl->GetCPUDescriptorHandleForHeapStart)(
         upscaler->upscaler_read_views, &upscaler->upscaler_motion_read_view);
   upscaler->upscaler_device = device;
   return true;
}

void rsx_d3d12_upscaler_free(struct rsx_d3d12_upscaler *upscaler, struct rsx_d3d12_commands *commands)
{
   unsigned i;
   for (i = 0; i < RSX_D3D12_UPSCALER_SETS; i++)
   {
      rsx_d3d12_upscaler_release(commands, (IUnknown**)&upscaler->upscaler_slots[i].slot_motion);
      rsx_d3d12_upscaler_release(commands, (IUnknown**)&upscaler->upscaler_slots[i].slot_depth);
      rsx_d3d12_upscaler_release(commands, (IUnknown**)&upscaler->upscaler_slots[i].slot_depth_drawn);
   }
   /* only copied from: no list reads it */
   if (upscaler->upscaler_read_views)
      ID3D12DescriptorHeap_Release(upscaler->upscaler_read_views);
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
   ID3D12Device_CreateShaderResourceView(upscaler->upscaler_device, upscaler->upscaler_motion, NULL,
         upscaler->upscaler_motion_read_view);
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

/* A slot with its motion copy of a size: what it had of another size is
 * given up. NULL when the copy cannot be made. */
static struct rsx_d3d12_upscaler_slot *rsx_d3d12_upscaler_slot(struct rsx_d3d12_upscaler *upscaler,
      struct rsx_d3d12_commands *commands, unsigned slot, uint32_t width, uint32_t height)
{
   struct rsx_d3d12_upscaler_slot *to = &upscaler->upscaler_slots[slot];
   if (to->slot_width != width || to->slot_height != height)
   {
      rsx_d3d12_upscaler_release(commands, (IUnknown**)&to->slot_motion);
      rsx_d3d12_upscaler_release(commands, (IUnknown**)&to->slot_depth);
      rsx_d3d12_upscaler_release(commands, (IUnknown**)&to->slot_depth_drawn);
      to->slot_width  = 0;
      to->slot_height = 0;
   }
   /* copied into, or drawn into */
   if (!to->slot_motion)
      to->slot_motion = rsx_d3d12_upscaler_texture(upscaler->upscaler_device, width, height,
            RSX_D3D12_UPSCALER_MOTION_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
            RSX_D3D12_UPSCALER_STATE, NULL);
   if (!to->slot_motion)
      return NULL;
   to->slot_width  = width;
   to->slot_height = height;
   return to;
}

/* A slot of a size whose copies are drawn into: both of them made, their
 * views, and in the state for it. NULL when they cannot be made. */
static struct rsx_d3d12_upscaler_slot *rsx_d3d12_upscaler_slot_drawn(struct rsx_d3d12_upscaler *upscaler,
      struct rsx_d3d12_commands *commands, unsigned slot, uint32_t width, uint32_t height,
      D3D12_CPU_DESCRIPTOR_HANDLE *views)
{
   struct rsx_d3d12_upscaler_slot *to = rsx_d3d12_upscaler_slot(upscaler, commands, slot, width, height);
   if (to && !to->slot_depth_drawn)
      to->slot_depth_drawn = rsx_d3d12_upscaler_texture(upscaler->upscaler_device, width, height,
            RSX_D3D12_UPSCALER_DEPTH_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
            RSX_D3D12_UPSCALER_STATE, NULL);
   if (!to || !to->slot_depth_drawn)
      return NULL;

   views[0].ptr = upscaler->upscaler_motion_view.ptr + (SIZE_T)upscaler->upscaler_view_step * (1 + slot * 2);
   views[1].ptr = views[0].ptr + upscaler->upscaler_view_step;
   ID3D12Device_CreateRenderTargetView(upscaler->upscaler_device, to->slot_motion, NULL, views[0]);
   ID3D12Device_CreateRenderTargetView(upscaler->upscaler_device, to->slot_depth_drawn, NULL, views[1]);
   rsx_d3d12_commands_transition(commands, to->slot_motion, RSX_D3D12_UPSCALER_STATE, D3D12_RESOURCE_STATE_RENDER_TARGET);
   rsx_d3d12_commands_transition(commands, to->slot_depth_drawn, RSX_D3D12_UPSCALER_STATE, D3D12_RESOURCE_STATE_RENDER_TARGET);
   return to;
}

bool rsx_d3d12_upscaler_scaled_begin(struct rsx_d3d12_upscaler *upscaler, struct rsx_d3d12_commands *commands,
      unsigned slot, struct rsx_d3d12_target *depth, uint32_t width, uint32_t height,
      D3D12_CPU_DESCRIPTOR_HANDLE *motion_read)
{
   D3D12_CPU_DESCRIPTOR_HANDLE views[2];
   D3D12_VIEWPORT viewport;
   D3D12_RECT scissor;
   bool drawn = upscaler->upscaler_drawn;

   upscaler->upscaler_drawn = false;

   if (     !drawn || !upscaler->upscaler_motion || !commands->commands_list || slot >= RSX_D3D12_UPSCALER_SETS
         || !width || !height
         || !depth || !depth->target_texture
         || depth->target_scaled_width != upscaler->upscaler_width || depth->target_scaled_height != upscaler->upscaler_height)
      return false;

   if (!rsx_d3d12_upscaler_slot_drawn(upscaler, commands, slot, width, height, views))
      return false;

   rsx_d3d12_commands_transition(commands, upscaler->upscaler_motion, upscaler->upscaler_motion_state,
         D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
   upscaler->upscaler_motion_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
   rsx_d3d12_target_state(commands, depth, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

   ID3D12GraphicsCommandList_OMSetRenderTargets(commands->commands_list, 2, views, FALSE, NULL);
   viewport.TopLeftX = 0.0f;
   viewport.TopLeftY = 0.0f;
   viewport.Width    = (FLOAT)width;
   viewport.Height   = (FLOAT)height;
   viewport.MinDepth = 0.0f;
   viewport.MaxDepth = 1.0f;
   ID3D12GraphicsCommandList_RSSetViewports(commands->commands_list, 1, &viewport);
   scissor.left   = 0;
   scissor.top    = 0;
   scissor.right  = (LONG)width;
   scissor.bottom = (LONG)height;
   ID3D12GraphicsCommandList_RSSetScissorRects(commands->commands_list, 1, &scissor);

   *motion_read = upscaler->upscaler_motion_read_view;
   return true;
}

void rsx_d3d12_upscaler_scaled_end(struct rsx_d3d12_upscaler *upscaler, struct rsx_d3d12_commands *commands,
      unsigned slot, struct rsx_d3d12_target *depth, D3D12_RESOURCE_STATES was,
      ID3D12Resource **motion_out, ID3D12Resource **depth_out)
{
   struct rsx_d3d12_upscaler_slot *to = &upscaler->upscaler_slots[slot];

   rsx_d3d12_commands_transition(commands, to->slot_motion, D3D12_RESOURCE_STATE_RENDER_TARGET, RSX_D3D12_UPSCALER_STATE);
   rsx_d3d12_commands_transition(commands, to->slot_depth_drawn, D3D12_RESOURCE_STATE_RENDER_TARGET, RSX_D3D12_UPSCALER_STATE);
   rsx_d3d12_target_state(commands, depth, was);
   *motion_out = to->slot_motion;
   *depth_out  = to->slot_depth_drawn;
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

   if (     !drawn || !upscaler->upscaler_motion || !commands->commands_list || slot >= RSX_D3D12_UPSCALER_SETS
         || !depth || !depth->target_texture
         || depth->target_scaled_width != upscaler->upscaler_width || depth->target_scaled_height != upscaler->upscaler_height)
      return false;

   to = rsx_d3d12_upscaler_slot(upscaler, commands, slot, upscaler->upscaler_width, upscaler->upscaler_height);
   /* as the depth buffers are made: copied whole, depth and stencil */
   if (to && !to->slot_depth)
      to->slot_depth = rsx_d3d12_upscaler_texture(upscaler->upscaler_device, upscaler->upscaler_width,
            upscaler->upscaler_height, DXGI_FORMAT_R24G8_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
            RSX_D3D12_UPSCALER_STATE, NULL);
   if (!to || !to->slot_depth)
      return false;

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

bool rsx_d3d12_upscaler_still(struct rsx_d3d12_upscaler *upscaler, struct rsx_d3d12_commands *commands,
      unsigned slot, uint32_t width, uint32_t height,
      ID3D12Resource **motion_out, ID3D12Resource **depth_out)
{
   static const float nothing[4]  = { 0.0f, 0.0f, 0.0f, 0.0f };
   static const float far_away[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
   struct rsx_d3d12_upscaler_slot *to;
   D3D12_CPU_DESCRIPTOR_HANDLE views[2];

   if (!upscaler->upscaler_device || !commands->commands_list || slot >= RSX_D3D12_UPSCALER_SETS || !width || !height)
      return false;
   if (!(to = rsx_d3d12_upscaler_slot_drawn(upscaler, commands, slot, width, height, views)))
      return false;
   ID3D12GraphicsCommandList_ClearRenderTargetView(commands->commands_list, views[0], nothing, 0, NULL);
   ID3D12GraphicsCommandList_ClearRenderTargetView(commands->commands_list, views[1], far_away, 0, NULL);
   rsx_d3d12_commands_transition(commands, to->slot_motion, D3D12_RESOURCE_STATE_RENDER_TARGET, RSX_D3D12_UPSCALER_STATE);
   rsx_d3d12_commands_transition(commands, to->slot_depth_drawn, D3D12_RESOURCE_STATE_RENDER_TARGET, RSX_D3D12_UPSCALER_STATE);
   *motion_out = to->slot_motion;
   *depth_out  = to->slot_depth_drawn;
   return true;
}

void rsx_d3d12_upscaler_shown(struct rsx_d3d12_upscaler *upscaler, unsigned slot, unsigned held)
{
   if (slot < RSX_D3D12_UPSCALER_SLOTS && held < RSX_D3D12_UPSCALER_HELD)
   {
      const struct rsx_d3d12_upscaler_slot was = upscaler->upscaler_slots[slot];
      upscaler->upscaler_slots[slot] = upscaler->upscaler_slots[RSX_D3D12_UPSCALER_SLOTS + held];
      upscaler->upscaler_slots[RSX_D3D12_UPSCALER_SLOTS + held] = was;
   }
}

#endif /* _WIN32 */
