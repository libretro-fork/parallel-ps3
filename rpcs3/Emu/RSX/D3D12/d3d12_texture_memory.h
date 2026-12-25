/* Where the Direct3D 12 renderer's textures lie: in blocks of video memory
 * had in advance. A texture of its own takes memory from Windows each time
 * one is made, in the middle of a frame, and that takes long; in a block it
 * is a place that is free.
 *
 * Two blocks are had at the start. When little is left another is asked
 * for by a thread of its own, which the renderer does not wait for: it is
 * there some frames later. Until then, and where there is no place for it, a
 * texture is made as before.
 *
 * A place is free again once the GPU is past the lists that read what was
 * in it. The renderer's thread alone but for that one thread. Windows only.
 * C89. */

#ifndef RSX_D3D12_TEXTURE_MEMORY_H
#define RSX_D3D12_TEXTURE_MEMORY_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d12.h>

#include <boolean.h>
#include <stdint.h>
#include <retro_atomic.h>

#include "../Common/block_ranges.h"
#include "d3d12_commands.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RSX_D3D12_TEXTURE_MEMORY_UNIT   4096u
#define RSX_D3D12_TEXTURE_MEMORY_UNITS  16384u   /* a block: 64 MB */
#define RSX_D3D12_TEXTURE_MEMORY_BLOCKS 64u      /* at the most: 4 GB */
#define RSX_D3D12_TEXTURE_MEMORY_GIVEN  4096u    /* places on their way back */

/* memory_size 0: none, the texture has its own */
struct rsx_d3d12_texture_place
{
   uint16_t memory_block;
   uint16_t memory_at;
   uint16_t memory_size;
};

struct rsx_d3d12_texture_block
{
   ID3D12Heap             *block_heap;
   struct rsx_block_ranges block_ranges;
   bool                    block_reused;   /* some of it had a texture before */
};

struct rsx_d3d12_texture_memory
{
   ID3D12Device                   *memory_device;
   struct rsx_d3d12_texture_block *memory_blocks[RSX_D3D12_TEXTURE_MEMORY_BLOCKS];
   uint32_t                        memory_count;
   uint32_t                        memory_free;      /* units free in all of them */
   /* A ring of the places given back, the oldest first, each with the
    * fence's value once it is free */
   struct rsx_d3d12_texture_place  memory_given[RSX_D3D12_TEXTURE_MEMORY_GIVEN];
   UINT64                          memory_given_at[RSX_D3D12_TEXTURE_MEMORY_GIVEN];
   uint32_t                        memory_given_first;
   uint32_t                        memory_given_count;
   /* The thread that has another block made, and that block or, when there
    * is none to be had, memory_none */
   void                           *memory_thread;
   retro_atomic_ptr_t              memory_made;
   bool                            memory_none;
};

/* False: there are no blocks, and every texture has its own memory */
bool rsx_d3d12_texture_memory_make(struct rsx_d3d12_texture_memory *memory, ID3D12Device *device);

/* No texture is left in it. With no commands the queue is idle and all goes
 * at once, else once the GPU is past the open list */
void rsx_d3d12_texture_memory_free(struct rsx_d3d12_texture_memory *memory, struct rsx_d3d12_commands *commands);

/* A texture in a block, as a copy's destination; NULL when there is no
 * place for it now. In the open list it is told that what was there before
 * is no more. (Not one that is drawn to.) */
ID3D12Resource *rsx_d3d12_texture_memory_texture(struct rsx_d3d12_texture_memory *memory,
      struct rsx_d3d12_commands *commands, const D3D12_RESOURCE_DESC *desc, struct rsx_d3d12_texture_place *place);

/* What is in a place goes with the lists up to the open one: it is free
 * after them (with no commands: now) */
void rsx_d3d12_texture_memory_give(struct rsx_d3d12_texture_memory *memory, struct rsx_d3d12_commands *commands,
      const struct rsx_d3d12_texture_place *place);

#ifdef __cplusplus
}
#endif

#endif
