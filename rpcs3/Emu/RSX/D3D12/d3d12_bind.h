/* What the Direct3D 12 renderer's programs read, where they read it: the
 * root signature every pipeline of the renderer's has, and the descriptors
 * a draw's tables are made of.
 *
 * A program is the DXIL of the Direct3D bytecode the Direct3D 11 renderer
 * runs (rslc_dxil.c), so it reads the same registers, and the root signature
 * gives each a place:
 *
 *  - a vertex stage's constant buffers b0 to b9 and a fragment stage's b0 to
 *    b2, each by its address (no descriptor: a draw's block is where the
 *    heap put it) - but the vertex stage's b1, the few words that differ
 *    with every draw, which are given in the list itself;
 *  - a vertex stage's textures and buffers t0 to t9 and a fragment stage's
 *    t0 to t32, a table each, and their samplers s0 to s9 and s0 to s15, a
 *    table each.
 *
 * A table is descriptors in a row in a heap the GPU reads them from. Those
 * heaps are pages, written from start to end without waiting for the GPU and
 * left for one it is past when full (d3d12_heap.h has the same for memory):
 * a draw whose textures are those of the draw before sets no table again.
 *
 * The renderer's thread alone. Windows only. C89. */

#ifndef RSX_D3D12_BIND_H
#define RSX_D3D12_BIND_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d12.h>

#include <stdint.h>

#include <boolean.h>

#include "d3d12_commands.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The root signature's parameters */
#define RSX_D3D12_ROOT_VS_CONSTANTS 0    /* + the register: b0 to b9 */
#define RSX_D3D12_ROOT_VS_DRAW      1    /* b1 of the vertex stage: not a buffer but RSX_D3D12_BIND_DRAW_WORDS words */
#define RSX_D3D12_BIND_DRAW_WORDS   4
#define RSX_D3D12_ROOT_PS_CONSTANTS 10   /* + the register: b0 to b2 */
#define RSX_D3D12_ROOT_VS_VIEWS     13
#define RSX_D3D12_ROOT_PS_VIEWS     14
#define RSX_D3D12_ROOT_VS_SAMPLERS  15
#define RSX_D3D12_ROOT_PS_SAMPLERS  16
#define RSX_D3D12_ROOT_PARAMETERS   17

/* How long each table is */
#define RSX_D3D12_BIND_VS_CONSTANTS 10
#define RSX_D3D12_BIND_PS_CONSTANTS 3
#define RSX_D3D12_BIND_VS_VIEWS     10
#define RSX_D3D12_BIND_PS_VIEWS     33
#define RSX_D3D12_BIND_VS_SAMPLERS  10
#define RSX_D3D12_BIND_PS_SAMPLERS  16

#define RSX_D3D12_BIND_PAGES        16
#define RSX_D3D12_BIND_PAGE_VIEWS    8192u
#define RSX_D3D12_BIND_PAGE_SAMPLERS 2048u   /* as many as a sampler heap can hold */

struct rsx_d3d12_bind_ring
{
   ID3D12DescriptorHeap       *ring_heaps[RSX_D3D12_BIND_PAGES];
   D3D12_CPU_DESCRIPTOR_HANDLE ring_cpu[RSX_D3D12_BIND_PAGES];
   D3D12_GPU_DESCRIPTOR_HANDLE ring_gpu[RSX_D3D12_BIND_PAGES];
   UINT64                      ring_read[RSX_D3D12_BIND_PAGES];  /* the fence's value once the last list that reads the page has run */
   uint32_t                    ring_count;
   uint32_t                    ring_now;
   uint32_t                    ring_at;
   uint32_t                    ring_size;        /* descriptors a page */
   uint32_t                    ring_step;        /* from one descriptor to the next */
   uint32_t                    ring_kind;        /* D3D12_DESCRIPTOR_HEAP_TYPE */
};

struct rsx_d3d12_bind
{
   ID3D12Device          *bind_device;
   ID3D12RootSignature   *bind_root;
   struct rsx_d3d12_bind_ring bind_views;
   struct rsx_d3d12_bind_ring bind_samplers;
   /* Changes when the tables went on in another page: the heaps were set
    * again on the open list, and every table a draw needs is to be made
    * and set again */
   uint32_t               bind_epoch;
};

bool rsx_d3d12_bind_make(struct rsx_d3d12_bind *bind, ID3D12Device *device);
void rsx_d3d12_bind_free(struct rsx_d3d12_bind *bind);

/* On a list that was just opened, before anything is drawn with it: the
 * root signature and the heaps the tables are in */
void rsx_d3d12_bind_begin(struct rsx_d3d12_bind *bind, ID3D12GraphicsCommandList *list);

/* count descriptors in a row, for a table the list commands has open will
 * read: where to make them (*cpu, each ring_step after the last) and what
 * the table is set to (*gpu). False when none can be had. */
bool rsx_d3d12_bind_views(struct rsx_d3d12_bind *bind, const struct rsx_d3d12_commands *commands,
      uint32_t count, D3D12_CPU_DESCRIPTOR_HANDLE *cpu, D3D12_GPU_DESCRIPTOR_HANDLE *gpu);
bool rsx_d3d12_bind_samplers(struct rsx_d3d12_bind *bind, const struct rsx_d3d12_commands *commands,
      uint32_t count, D3D12_CPU_DESCRIPTOR_HANDLE *cpu, D3D12_GPU_DESCRIPTOR_HANDLE *gpu);

#ifdef __cplusplus
}
#endif

#endif
