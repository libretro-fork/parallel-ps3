/* The Direct3D 12 renderer's copies of what was drawn, for the CPU to read
 * (Common/drawn_memory.h): a slot for each picture a game reads, with
 * memory of its own that is kept and mapped for as long as the renderer
 * lives. A copy is recorded in the open list like anything else; whether
 * the GPU has made it is told by the lists' fence, which is only looked at.
 *
 * The renderer's thread alone. Windows only. C89. */

#ifndef RSX_D3D12_READBACK_H
#define RSX_D3D12_READBACK_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d12.h>

#include <boolean.h>
#include <stdint.h>

#include "d3d12_commands.h"
#include "d3d12_target.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RSX_D3D12_READBACK_SLOTS 16

struct rsx_d3d12_readback
{
   struct
   {
      ID3D12Resource *slot_buffer;
      void           *slot_mapped;
      UINT64          slot_size;
      uint32_t        slot_row_pitch;
      uint32_t        slot_stencil;     /* where a depth buffer's stencil starts, 0: it has none */
      uint32_t        slot_stencil_pitch;
      UINT64          slot_value;       /* the fence's once the copy is there */
   } readback_slots[RSX_D3D12_READBACK_SLOTS];
};

/* The whole of a buffer, colour or depth and stencil, into slot, over what was there. False when
 * it cannot be. */
bool rsx_d3d12_readback_copy(struct rsx_d3d12_readback *readback, struct rsx_d3d12_commands *commands,
      unsigned slot, struct rsx_d3d12_target *from);

/* The copy, once the GPU has made it; else NULL */
const void *rsx_d3d12_readback_texels(const struct rsx_d3d12_readback *readback, const struct rsx_d3d12_commands *commands,
      unsigned slot, uint32_t *row_pitch);

/* For another thread, that waits for it itself: the lists' fence, with a
 * reference for rsx_d3d12_readback_wait. NULL when the copy is in the open
 * list still */
ID3D12Fence *rsx_d3d12_readback_fence(const struct rsx_d3d12_readback *readback, const struct rsx_d3d12_commands *commands,
      unsigned slot, UINT64 *value);

/* Any thread. Blocks until fence is at value, and lets go of it */
void rsx_d3d12_readback_wait(void *fence, uint64_t value);

/* The queue idle, or with commands past the open list */
void rsx_d3d12_readback_free(struct rsx_d3d12_readback *readback, struct rsx_d3d12_commands *commands);

#ifdef __cplusplus
}
#endif

#endif
