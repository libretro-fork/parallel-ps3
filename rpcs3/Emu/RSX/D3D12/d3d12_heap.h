/* The Direct3D 12 renderer's heaps: what every draw brings with it - its
 * vertex data, its constants, its parameters, its indices - written one
 * after another into large buffers the GPU reads in place.
 *
 * A heap is pages of memory this thread writes and the GPU reads, each mapped
 * for as long as it lives: upload memory, or video memory where the whole of
 * that can be mapped (rsx_d3d12_heap_type). A
 * page is written from its start to its end without waiting for the GPU;
 * when it is full the heap goes on in another page, one the GPU is past -
 * each page has the fence value of the last list that read it
 * (d3d12_commands.h), and the fence is only looked at - or a new one, up
 * to RSX_D3D12_HEAP_PAGES. Going on in another page loses what the heap
 * held, as far as later draws go: its epoch says so, and what a later draw
 * still needs is written again.
 *
 * A block is where the GPU is told it is: a constant buffer by its address,
 * vertex data and indices by address too, a buffer read through a view by
 * the page and the offset.
 *
 * The renderer's thread alone. Windows only. C89. */

#ifndef RSX_D3D12_HEAP_H
#define RSX_D3D12_HEAP_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d12.h>

#include <stddef.h>
#include <stdint.h>

#include <boolean.h>

#include "d3d12_commands.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RSX_D3D12_HEAP_PAGES 32

/* A constant buffer's start and size are multiples of this */
#define RSX_D3D12_HEAP_CONSTANTS_ALIGN 256u

struct rsx_d3d12_heap
{
   ID3D12Device             *heap_device;
   ID3D12Resource           *heap_pages[RSX_D3D12_HEAP_PAGES];
   D3D12_HEAP_TYPE           heap_type;
   uint8_t                  *heap_mapped[RSX_D3D12_HEAP_PAGES];
   D3D12_GPU_VIRTUAL_ADDRESS heap_addresses[RSX_D3D12_HEAP_PAGES];
   UINT64                    heap_read[RSX_D3D12_HEAP_PAGES];   /* the fence's value once the last list that reads the page has run */
   uint32_t                  heap_count;    /* pages made */
   uint32_t                  heap_now;      /* the page being written */
   uint32_t                  heap_size;     /* a page's */
   uint32_t                  heap_at;       /* where the next block goes */
   /* How often the heap went on in another page: a block of an earlier
    * epoch is not in the page being written */
   uint32_t                  heap_epoch;
};

/* The memory of a heap that every draw reads: video memory where the device
 * offers it mapped (resizable BAR, a GPU upload heap), so that the GPU does
 * not go over the bus for it; upload memory elsewhere, and with fast false */
D3D12_HEAP_TYPE rsx_d3d12_heap_type(ID3D12Device *device, bool fast);

/* A heap of pages of size bytes (a multiple of 256), so many made now - as
 * many as the frames the GPU is behind by fill, for none to be made in the
 * middle of the game. A page that video memory has no room for is upload
 * memory. False when not one can be made. */
bool rsx_d3d12_heap_make(struct rsx_d3d12_heap *heap, ID3D12Device *device, D3D12_HEAP_TYPE type, uint32_t size, uint32_t pages);

/* The queue past every list that read it */
void rsx_d3d12_heap_free(struct rsx_d3d12_heap *heap);

/* Room for a block of size bytes, its start a multiple of align (a power of
 * two): where to write it, and *offset where it is in the page. The list
 * commands has open is the one that will read it. NULL when the block is
 * larger than a page, or every page is still the GPU's to read and no more
 * can be made. */
void *rsx_d3d12_heap_alloc(struct rsx_d3d12_heap *heap, const struct rsx_d3d12_commands *commands,
      uint32_t size, uint32_t align, uint32_t *offset);

/* The page being written, and where a block at offset of it is for the GPU */
ID3D12Resource           *rsx_d3d12_heap_page(const struct rsx_d3d12_heap *heap);
D3D12_GPU_VIRTUAL_ADDRESS rsx_d3d12_heap_address(const struct rsx_d3d12_heap *heap, uint32_t offset);

#ifdef __cplusplus
}
#endif

#endif
