/* The Direct3D 11 renderer's copies of what was drawn, for the CPU to read
 * (Common/drawn_memory.h): a slot for each picture a game reads, with a
 * texture of its own that is kept. Whether the GPU has made a copy is asked
 * without waiting, or waited for, as the caller says.
 *
 * The renderer's thread alone. Windows only. C89. */

#ifndef RSX_D3D11_READBACK_H
#define RSX_D3D11_READBACK_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d11.h>

#include <boolean.h>
#include <stdint.h>

#include "d3d11_target.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RSX_D3D11_READBACK_SLOTS 16

struct rsx_d3d11_readback
{
   struct
   {
      ID3D11Texture2D *slot_texture;
      uint32_t         slot_width;
      uint32_t         slot_height;
      DXGI_FORMAT      slot_format;
      UINT64           slot_value;    /* the fence's once the copy is there */
   } readback_slots[RSX_D3D11_READBACK_SLOTS];
   /* For another thread to wait for a copy (Windows 10 has them; else NULL) */
   struct ID3D11Fence          *readback_fence;
   struct ID3D11DeviceContext4 *readback_signal;
   UINT64                       readback_value;
   bool                         readback_asked;  /* for the fence: once */
};

/* The whole of a buffer, colour or depth and stencil, into slot, over what was there. False when
 * it cannot be. */
bool rsx_d3d11_readback_copy(struct rsx_d3d11_readback *readback, ID3D11Device *device, ID3D11DeviceContext *context,
      unsigned slot, const struct rsx_d3d11_target *from);

/* The copy, to be given back with rsx_d3d11_readback_end. NULL when the GPU
 * has not made it and wait is false, or when it cannot be had. */
const void *rsx_d3d11_readback_texels(const struct rsx_d3d11_readback *readback, ID3D11DeviceContext *context,
      unsigned slot, bool wait, uint32_t *row_pitch);
void rsx_d3d11_readback_end(const struct rsx_d3d11_readback *readback, ID3D11DeviceContext *context, unsigned slot);

/* For another thread, that waits for it itself once the context was
 * flushed: a fence with a reference for rsx_d3d11_readback_wait. NULL when
 * there are none */
struct ID3D11Fence *rsx_d3d11_readback_fence_of(const struct rsx_d3d11_readback *readback, unsigned slot, UINT64 *value);

/* Any thread. Blocks until fence is at value, and lets go of it */
void rsx_d3d11_readback_wait(void *fence, uint64_t value);

void rsx_d3d11_readback_free(struct rsx_d3d11_readback *readback);

#ifdef __cplusplus
}
#endif

#endif
