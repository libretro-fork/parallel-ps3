/* The Direct3D 11 renderer's heaps: what every draw brings with it - its
 * vertex data, its constants, its parameters - written one after another
 * into a few large buffers the GPU reads in place.
 *
 * A heap is a dynamic buffer written from its start to its end without
 * waiting for the GPU (D3D11_MAP_WRITE_NO_OVERWRITE: what earlier draws read
 * is never written again), and started over when it is full
 * (D3D11_MAP_WRITE_DISCARD: the driver gives the buffer new memory, and the
 * draws already issued keep the old). Starting over loses what the heap
 * held: its epoch says so, and what a later draw still needs of it is
 * written again.
 *
 * A constants heap is bound a window at a time (Direct3D 11.1's
 * *SetConstantBuffers1), so one buffer holds every draw's block and a draw
 * binds no buffer of its own. A texel or raw heap is read through one view
 * of the whole of it, at the offsets the draw is told.
 *
 * Where Direct3D cannot write such buffers without a wait, or bind a
 * window (Windows 7's 11.0), a heap is started over at every draw and holds
 * that draw's blocks alone, and a constants heap is bound whole
 * (rsx_d3d11_heap_window_start is then 0): slower, and the same to its
 * user.
 *
 * An index heap can always be written on: every Direct3D 11 allows that of
 * an index buffer.
 *
 * The renderer's thread alone. Windows only. C89. */

#ifndef RSX_D3D11_HEAP_H
#define RSX_D3D11_HEAP_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d11_1.h>

#include <stddef.h>
#include <stdint.h>

#include <boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

enum rsx_d3d11_heap_kind
{
   RSX_D3D11_HEAP_CONSTANTS = 0, /* constant buffers, bound by window */
   RSX_D3D11_HEAP_TEXELS,        /* a buffer of bytes read as unsigned texels (usamplerBuffer) */
   RSX_D3D11_HEAP_RAW,           /* a buffer of words read by offset (a readonly storage block) */
   RSX_D3D11_HEAP_INDICES        /* an index buffer, bound whole and drawn from an offset */
};

/* A window of a constants heap is in units of 16 constants */
#define RSX_D3D11_HEAP_WINDOW_ALIGN 256u
/* and no longer than a constant buffer can be */
#define RSX_D3D11_HEAP_WINDOW_MAX   65536u

struct rsx_d3d11_heap
{
   ID3D11Buffer             *heap_buffer;
   ID3D11ShaderResourceView *heap_view;     /* texel and raw heaps */
   uint8_t                  *heap_mapped;   /* while a block is being written */
   uint32_t                  heap_size;
   uint32_t                  heap_at;       /* where the next block goes */
   /* How often the heap was started over: a block of an earlier epoch is
    * gone */
   uint32_t                  heap_epoch;
   uint8_t                   heap_kind;
   /* Written on from where it stands, and (constants) bound by window; else
    * started over at every block */
   bool                      heap_appends;
   bool                      heap_fresh;    /* nothing written since it was made or started over */
};

/* What the device can do for heaps; asked once */
struct rsx_d3d11_heap_caps
{
   ID3D11DeviceContext1 *caps_context1;      /* NULL without Direct3D 11.1 */
   bool                  caps_append_constants;
   bool                  caps_append_views;
};

void rsx_d3d11_heap_caps_of(struct rsx_d3d11_heap_caps *caps, ID3D11Device *device, ID3D11DeviceContext1 *context1);

/* A heap of size bytes (a multiple of 256). False when it cannot be made. */
bool rsx_d3d11_heap_make(struct rsx_d3d11_heap *heap, ID3D11Device *device,
      const struct rsx_d3d11_heap_caps *caps, enum rsx_d3d11_heap_kind kind, uint32_t size);
void rsx_d3d11_heap_free(struct rsx_d3d11_heap *heap);

/* Room for a block of size bytes, its start a multiple of align (a power of
 * two; RSX_D3D11_HEAP_WINDOW_ALIGN for a block that will be bound as a
 * window's start): where to write it, and *offset where it is in the heap.
 * The heap is started over first when the block does not fit. NULL when the
 * block is larger than the heap, or the buffer cannot be mapped. */
void *rsx_d3d11_heap_alloc(struct rsx_d3d11_heap *heap, ID3D11DeviceContext *context,
      uint32_t size, uint32_t align, uint32_t *offset);

/* Before a draw that reads the heap: what was written is the GPU's to read.
 * Nothing to do when nothing was written since the last. */
void rsx_d3d11_heap_flush(struct rsx_d3d11_heap *heap, ID3D11DeviceContext *context);

/* Where the window that holds the block at offset starts: what
 * rsx_d3d11_heap_bind_window is to be given, and what the block's place in
 * the register's buffer is counted from */
uint32_t rsx_d3d11_heap_window_start(const struct rsx_d3d11_heap *heap, uint32_t offset);

/* Binds, for a vertex (stage 0) or pixel (stage 1) stage, the window of a
 * constants heap that starts at offset (a multiple of
 * RSX_D3D11_HEAP_WINDOW_ALIGN) and holds size bytes, to register slot. What
 * the stage reads at byte b of the register's buffer is the heap's byte
 * offset + b. */
void rsx_d3d11_heap_bind_window(const struct rsx_d3d11_heap *heap, const struct rsx_d3d11_heap_caps *caps,
      ID3D11DeviceContext *context, unsigned stage, unsigned slot, uint32_t offset, uint32_t size);

#ifdef __cplusplus
}
#endif

#endif
