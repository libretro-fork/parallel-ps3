/* What the Direct3D 12 renderer makes for the frontend's temporal upscaler
 * beside the picture (libretro/libretro_upscaler.h): the motion buffer -
 * two floats a pixel, drawn to after the game's colours by the draws that
 * say where their vertices were - and, for each of the slots the frames go
 * to the frontend in, a copy of that buffer and of the depth buffer the
 * frame's scene was drawn with, which are the frontend's to read for as
 * long as the slot's picture is.
 *
 * The motion buffer is of the size the game draws its scene at, which is
 * not always the size of the picture. Where it is, the copies are copies;
 * where it is not, they are of the picture's size and are drawn, each
 * pixel from the scene's pixel it is over, by a program of the renderer's
 * between rsx_d3d12_upscaler_scaled_begin and rsx_d3d12_upscaler_scaled_end.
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
/* and sets of copies for frames that have ended and are not shown yet, after
 * the slots: at the flip one changes places with the slot's */
#define RSX_D3D12_UPSCALER_HELD  3
#define RSX_D3D12_UPSCALER_SETS  (RSX_D3D12_UPSCALER_SLOTS + RSX_D3D12_UPSCALER_HELD)

#define RSX_D3D12_UPSCALER_MOTION_FORMAT DXGI_FORMAT_R16G16_FLOAT
/* The depth of a frame whose scene is not of the picture's size, drawn */
#define RSX_D3D12_UPSCALER_DEPTH_FORMAT  DXGI_FORMAT_R32_FLOAT
/* What a slot's copies are left in, and are the frontend's to read from */
#define RSX_D3D12_UPSCALER_STATE D3D12_RESOURCE_STATE_COMMON

struct rsx_d3d12_upscaler_slot
{
   ID3D12Resource *slot_motion;
   ID3D12Resource *slot_depth;        /* a copy of the depth buffer, as the depth buffers are made */
   ID3D12Resource *slot_depth_drawn;  /* RSX_D3D12_UPSCALER_DEPTH_FORMAT, drawn into */
   uint32_t        slot_width;
   uint32_t        slot_height;
};

struct rsx_d3d12_upscaler
{
   ID3D12Device               *upscaler_device;
   ID3D12DescriptorHeap       *upscaler_views;
   ID3D12Resource             *upscaler_motion;
   D3D12_CPU_DESCRIPTOR_HANDLE upscaler_motion_view;
   /* to read it as a texture: kept where no program reads, copied into a table */
   ID3D12DescriptorHeap       *upscaler_read_views;
   D3D12_CPU_DESCRIPTOR_HANDLE upscaler_motion_read_view;
   uint32_t                    upscaler_view_step;
   D3D12_RESOURCE_STATES       upscaler_motion_state;  /* what the open list leaves it in */
   uint32_t                    upscaler_width;
   uint32_t                    upscaler_height;
   /* drawn to since the frame began: it has been cleared, and has
    * something to hand over */
   bool                        upscaler_drawn;
   struct rsx_d3d12_upscaler_slot upscaler_slots[RSX_D3D12_UPSCALER_SETS];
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

/* The frame is done: the motion buffer and the depth buffer into the copies
 * of a set (slot: a slot's or a held one), in the open list. False when
 * the frame has nothing to hand over (no draw wrote motion, the depth
 * buffer is none or of another size, a copy could not be made): it is
 * then shown as it is. The next frame begins either way. */
bool rsx_d3d12_upscaler_frame(struct rsx_d3d12_upscaler *upscaler, struct rsx_d3d12_commands *commands,
      unsigned slot, struct rsx_d3d12_target *depth,
      ID3D12Resource **motion_out, ID3D12Resource **depth_out);

/* The same for a frame whose scene is of another size than its picture,
 * which is width by height: the slot's copies are made of the picture's
 * size and become the open list's two targets (the motion, then the depth
 * as RSX_D3D12_UPSCALER_DEPTH_FORMAT), with the viewport and scissor all
 * of them; the motion buffer and the depth buffer are put in the state a
 * fragment program reads them in. The caller then draws: a program that
 * reads the motion buffer (through *motion_read) and the depth buffer
 * (through its target_read_view). False when the frame has nothing to
 * hand over; the next frame begins either way. */
bool rsx_d3d12_upscaler_scaled_begin(struct rsx_d3d12_upscaler *upscaler, struct rsx_d3d12_commands *commands,
      unsigned slot, struct rsx_d3d12_target *depth, uint32_t width, uint32_t height,
      D3D12_CPU_DESCRIPTOR_HANDLE *motion_read);

/* After the draw: the copies in the state the frontend reads them in, the
 * depth buffer as it was (was: its target_state before _scaled_begin) */
void rsx_d3d12_upscaler_scaled_end(struct rsx_d3d12_upscaler *upscaler, struct rsx_d3d12_commands *commands,
      unsigned slot, struct rsx_d3d12_target *depth, D3D12_RESOURCE_STATES was,
      ID3D12Resource **motion_out, ID3D12Resource **depth_out);

/* The copies of a frame that has no scene: of the picture's size, nothing
 * moved, all of it as far as it can be. */
bool rsx_d3d12_upscaler_still(struct rsx_d3d12_upscaler *upscaler, struct rsx_d3d12_commands *commands,
      unsigned slot, uint32_t width, uint32_t height,
      ID3D12Resource **motion_out, ID3D12Resource **depth_out);

/* The frame that a held set (the number after RSX_D3D12_UPSCALER_SLOTS) is
 * of has its picture in a slot: the two change places, nothing is copied */
void rsx_d3d12_upscaler_shown(struct rsx_d3d12_upscaler *upscaler, unsigned slot, unsigned held);

#ifdef __cplusplus
}
#endif

#endif
