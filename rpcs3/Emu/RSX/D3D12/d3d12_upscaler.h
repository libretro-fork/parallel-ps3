/* What the Direct3D 12 renderer makes for the frontend's temporal upscaler
 * beside the picture (libretro/libretro_upscaler.h): the motion buffer -
 * two floats a pixel, drawn to after the game's colours by the draws that
 * say where their vertices were - and, for each of the slots the frames go
 * to the frontend in, a copy of that buffer and of the depth buffer the
 * frame's scene was drawn with, which are the frontend's to read for as
 * long as the slot's picture is.
 *
 * One thread. Nothing waits: a buffer that goes is freed once the GPU is
 * past the lists that use it (rsx_d3d12_commands_retire).
 *
 * Windows only. C89. */

#ifndef RSX_D3D12_UPSCALER_H
#define RSX_D3D12_UPSCALER_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d12.h>

#include <stddef.h>
#include <stdint.h>
#include <boolean.h>

#include "d3d12_commands.h"
#include "d3d12_target.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RSX_D3D12_UPSCALER_SLOTS 16

#define RSX_D3D12_UPSCALER_MOTION_FORMAT DXGI_FORMAT_R16G16_FLOAT
/* What a slot's copies are left in, and are the frontend's to read from */
#define RSX_D3D12_UPSCALER_STATE D3D12_RESOURCE_STATE_COMMON

struct rsx_d3d12_upscaler_slot
{
   ID3D12Resource *slot_motion;
   ID3D12Resource *slot_depth;
   uint32_t        slot_width;
   uint32_t        slot_height;
};

struct rsx_d3d12_upscaler
{
   ID3D12Device               *upscaler_device;
   ID3D12DescriptorHeap       *upscaler_views;
   ID3D12Resource             *upscaler_motion;
   D3D12_CPU_DESCRIPTOR_HANDLE upscaler_motion_view;
   D3D12_RESOURCE_STATES       upscaler_motion_state;  /* what the open list leaves it in */
   uint32_t                    upscaler_width;
   uint32_t                    upscaler_height;
   /* drawn to since the frame began: it has been cleared, and has
    * something to hand over */
   bool                        upscaler_drawn;
   struct rsx_d3d12_upscaler_slot upscaler_slots[RSX_D3D12_UPSCALER_SLOTS];
};

bool rsx_d3d12_upscaler_make(struct rsx_d3d12_upscaler *upscaler, ID3D12Device *device);

/* Everything given up: at once with no commands (the queue idle) */
void rsx_d3d12_upscaler_free(struct rsx_d3d12_upscaler *upscaler, struct rsx_d3d12_commands *commands);

/* The motion buffer at a size, for the frames from here on: made when it
 * is not there or is of another. False when it cannot be made. */
bool rsx_d3d12_upscaler_size(struct rsx_d3d12_upscaler *upscaler, struct rsx_d3d12_commands *commands,
      uint32_t width, uint32_t height);

/* Before a draw that writes motion: the buffer a target of the open list,
 * cleared (nothing has moved) before the first such draw of a frame. Its
 * view is then bound after the game's colours. */
void rsx_d3d12_upscaler_draw(struct rsx_d3d12_upscaler *upscaler, struct rsx_d3d12_commands *commands);

/* The frame is done and its picture is in a slot: the motion buffer and
 * the depth buffer into the slot's copies, in the open list. False when
 * the frame has nothing to hand over (no draw wrote motion, the depth
 * buffer is none or of another size, a copy could not be made): it is
 * then shown as it is. The next frame begins either way. */
bool rsx_d3d12_upscaler_frame(struct rsx_d3d12_upscaler *upscaler, struct rsx_d3d12_commands *commands,
      unsigned slot, struct rsx_d3d12_target *depth,
      ID3D12Resource **motion_out, ID3D12Resource **depth_out);

#ifdef __cplusplus
}
#endif

#endif
