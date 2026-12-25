/* The memory of the Direct3D 12 renderer's textures: see
 * d3d12_texture_memory.h. Windows only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d12.h>

#include <stdlib.h>
#include <string.h>

#include <rthreads/rthreads.h>

#include "d3d12_texture_memory.h"

/* Defined in libretro_d3d12_device.c */
EXTERN_C const GUID IID_ID3D12Resource;
EXTERN_C const GUID IID_ID3D12Heap;

/* Not in every header: the memory need not be zero, which Windows else
 * makes it. An older Windows refuses it */
#define MEMORY_NOT_ZEROED ((D3D12_HEAP_FLAGS)0x1000)

/* The next block is asked for when less than this is free: one block */
#define MEMORY_LOW RSX_D3D12_TEXTURE_MEMORY_UNITS

/* The method as the C binary interface has it - what it returns through a
 * pointer after the object - which is not how every header declares it */
typedef D3D12_RESOURCE_ALLOCATION_INFO *(STDMETHODCALLTYPE *memory_info_t)(ID3D12Device*,
      D3D12_RESOURCE_ALLOCATION_INFO*, UINT, UINT, const D3D12_RESOURCE_DESC*);

static struct rsx_d3d12_texture_block *memory_block_make(ID3D12Device *device)
{
   struct rsx_d3d12_texture_block *block = (struct rsx_d3d12_texture_block*)malloc(sizeof(*block));
   D3D12_HEAP_DESC desc;

   if (!block)
      return NULL;

   memset(&desc, 0, sizeof(desc));
   desc.SizeInBytes     = (UINT64)RSX_D3D12_TEXTURE_MEMORY_UNITS * RSX_D3D12_TEXTURE_MEMORY_UNIT;
   desc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
   desc.Alignment       = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
   desc.Flags           = (D3D12_HEAP_FLAGS)(D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES | MEMORY_NOT_ZEROED);
   block->block_heap    = NULL;
   if (FAILED(ID3D12Device_CreateHeap(device, &desc, &IID_ID3D12Heap, (void**)&block->block_heap)) || !block->block_heap)
   {
      desc.Flags        = D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES;
      block->block_heap = NULL;
      if (FAILED(ID3D12Device_CreateHeap(device, &desc, &IID_ID3D12Heap, (void**)&block->block_heap)) || !block->block_heap)
      {
         free(block);
         return NULL;
      }
   }

   rsx_block_ranges_reset(&block->block_ranges, RSX_D3D12_TEXTURE_MEMORY_UNITS);
   block->block_reused = false;
   return block;
}

static void memory_block_add(struct rsx_d3d12_texture_memory *memory, struct rsx_d3d12_texture_block *block)
{
   memory->memory_blocks[memory->memory_count++] = block;
   memory->memory_free += RSX_D3D12_TEXTURE_MEMORY_UNITS;
}

static void memory_work(void *user)
{
   struct rsx_d3d12_texture_memory *memory = (struct rsx_d3d12_texture_memory*)user;
   struct rsx_d3d12_texture_block *block   = memory_block_make(memory->memory_device);
   /* (the memory itself: there was none to be had) */
   retro_atomic_store_release_ptr(&memory->memory_made, block ? (void*)block : (void*)memory);
}

/* The block that was asked for, when it is there: the thread is at its end */
static void memory_collect(struct rsx_d3d12_texture_memory *memory)
{
   void *made;

   if (!memory->memory_thread || !(made = retro_atomic_load_acquire_ptr(&memory->memory_made)))
      return;

   sthread_join((sthread_t*)memory->memory_thread);
   memory->memory_thread = NULL;
   retro_atomic_store_release_ptr(&memory->memory_made, NULL);
   if (made == (void*)memory)
      memory->memory_none = true;
   else
      memory_block_add(memory, (struct rsx_d3d12_texture_block*)made);
}

static void memory_ask(struct rsx_d3d12_texture_memory *memory)
{
   if (     memory->memory_thread || memory->memory_none
         || memory->memory_count == RSX_D3D12_TEXTURE_MEMORY_BLOCKS)
      return;
   memory->memory_thread = sthread_create(memory_work, memory);
   if (!memory->memory_thread)
      memory->memory_none = true;
}

static void memory_free_again(struct rsx_d3d12_texture_memory *memory, const struct rsx_d3d12_texture_place *place)
{
   struct rsx_d3d12_texture_block *block = memory->memory_blocks[place->memory_block];
   const uint32_t before                 = block->block_ranges.ranges_free;
   rsx_block_ranges_give(&block->block_ranges, place->memory_at, place->memory_size);
   memory->memory_free += block->block_ranges.ranges_free - before;
   block->block_reused  = true;
}

/* The places the GPU is past */
static void memory_given_poll(struct rsx_d3d12_texture_memory *memory, struct rsx_d3d12_commands *commands)
{
   while (memory->memory_given_count
         && rsx_d3d12_commands_done(commands, memory->memory_given_at[memory->memory_given_first]))
   {
      memory_free_again(memory, &memory->memory_given[memory->memory_given_first]);
      memory->memory_given_first = (memory->memory_given_first + 1) % RSX_D3D12_TEXTURE_MEMORY_GIVEN;
      memory->memory_given_count--;
   }
}

bool rsx_d3d12_texture_memory_make(struct rsx_d3d12_texture_memory *memory, ID3D12Device *device)
{
   struct rsx_d3d12_texture_block *block;

   memset(memory, 0, sizeof(*memory));
   retro_atomic_ptr_init(&memory->memory_made, NULL);
   memory->memory_device = device;
   while (memory->memory_count < 2 && (block = memory_block_make(device)))
      memory_block_add(memory, block);
   memory->memory_none = !memory->memory_count;
   return memory->memory_count != 0;
}

void rsx_d3d12_texture_memory_free(struct rsx_d3d12_texture_memory *memory, struct rsx_d3d12_commands *commands)
{
   uint32_t i;

   if (memory->memory_thread)
   {
      void *made;
      sthread_join((sthread_t*)memory->memory_thread);
      made = retro_atomic_load_acquire_ptr(&memory->memory_made);
      if (made && made != (void*)memory)
         memory_block_add(memory, (struct rsx_d3d12_texture_block*)made);
   }

   for (i = 0; i < memory->memory_count; i++)
   {
      if (commands)
         rsx_d3d12_commands_retire(commands, (IUnknown*)memory->memory_blocks[i]->block_heap);
      else
         ID3D12Heap_Release(memory->memory_blocks[i]->block_heap);
      free(memory->memory_blocks[i]);
   }

   memset(memory, 0, sizeof(*memory));
}

ID3D12Resource *rsx_d3d12_texture_memory_texture(struct rsx_d3d12_texture_memory *memory,
      struct rsx_d3d12_commands *commands, const D3D12_RESOURCE_DESC *desc, struct rsx_d3d12_texture_place *place)
{
   D3D12_RESOURCE_DESC wanted = *desc;
   D3D12_RESOURCE_ALLOCATION_INFO info;
   ID3D12Resource *resource = NULL;
   uint32_t size, align, i, at = RSX_BLOCK_RANGES_NONE;

   place->memory_size = 0;
   memory_collect(memory);
   if (!memory->memory_count || !commands->commands_list)
      return NULL;
   memory_given_poll(memory, commands);

   /* One that is small may begin at 4 KB, not at 64 KB: told by asking */
   memset(&info, 0, sizeof(info));
   info.SizeInBytes = ~(UINT64)0;
   if (desc->Width <= 256 && desc->Height <= 256 && desc->DepthOrArraySize <= 16)
   {
      wanted.Alignment = D3D12_SMALL_RESOURCE_PLACEMENT_ALIGNMENT;
      ((memory_info_t)memory->memory_device->lpVtbl->GetResourceAllocationInfo)(memory->memory_device, &info, 0, 1, &wanted);
   }
   if (info.SizeInBytes == ~(UINT64)0 || info.Alignment != D3D12_SMALL_RESOURCE_PLACEMENT_ALIGNMENT)
   {
      wanted.Alignment = 0;
      ((memory_info_t)memory->memory_device->lpVtbl->GetResourceAllocationInfo)(memory->memory_device, &info, 0, 1, &wanted);
   }
   if (     !info.SizeInBytes || !info.Alignment || info.Alignment > D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT
         || info.SizeInBytes > (UINT64)RSX_D3D12_TEXTURE_MEMORY_UNITS * RSX_D3D12_TEXTURE_MEMORY_UNIT)
      return NULL;

   size  = (uint32_t)((info.SizeInBytes + RSX_D3D12_TEXTURE_MEMORY_UNIT - 1) / RSX_D3D12_TEXTURE_MEMORY_UNIT);
   align = info.Alignment > RSX_D3D12_TEXTURE_MEMORY_UNIT ? (uint32_t)(info.Alignment / RSX_D3D12_TEXTURE_MEMORY_UNIT) : 1;

   /* (in the blocks there were first, first) */
   for (i = 0; i < memory->memory_count; i++)
      if ((at = rsx_block_ranges_take(&memory->memory_blocks[i]->block_ranges, size, align)) != RSX_BLOCK_RANGES_NONE)
         break;

   if (at == RSX_BLOCK_RANGES_NONE)
   {
      memory_ask(memory);
      return NULL;
   }

   memory->memory_free -= size;
   if (memory->memory_free < MEMORY_LOW)
      memory_ask(memory);

   if (FAILED(ID3D12Device_CreatePlacedResource(memory->memory_device, memory->memory_blocks[i]->block_heap,
               (UINT64)at * RSX_D3D12_TEXTURE_MEMORY_UNIT, &wanted, D3D12_RESOURCE_STATE_COPY_DEST, NULL,
               &IID_ID3D12Resource, (void**)&resource)) || !resource)
   {
      rsx_block_ranges_give(&memory->memory_blocks[i]->block_ranges, at, size);
      memory->memory_free += size;
      return NULL;
   }

   place->memory_block = (uint16_t)i;
   place->memory_at    = (uint16_t)at;
   place->memory_size  = (uint16_t)size;

   if (memory->memory_blocks[i]->block_reused)
   {
      D3D12_RESOURCE_BARRIER barrier;
      memset(&barrier, 0, sizeof(barrier));
      barrier.Type                    = D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
      barrier.Aliasing.pResourceAfter = resource;
      ID3D12GraphicsCommandList_ResourceBarrier(commands->commands_list, 1, &barrier);
   }

   return resource;
}

void rsx_d3d12_texture_memory_give(struct rsx_d3d12_texture_memory *memory, struct rsx_d3d12_commands *commands,
      const struct rsx_d3d12_texture_place *place)
{
   uint32_t at;

   if (!place->memory_size)
      return;

   if (!commands)
   {
      memory_free_again(memory, place);
      return;
   }

   if (memory->memory_given_count == RSX_D3D12_TEXTURE_MEMORY_GIVEN)
   {
      memory_given_poll(memory, commands);
      if (memory->memory_given_count == RSX_D3D12_TEXTURE_MEMORY_GIVEN)
      {
         /* twice as many as there are textures, all of lists the GPU has
          * not come to: it is waited for */
         if (memory->memory_given_at[memory->memory_given_first] > commands->commands_value)
            rsx_d3d12_commands_run(commands);
         rsx_d3d12_commands_wait(commands, memory->memory_given_at[memory->memory_given_first]);
         memory_given_poll(memory, commands);
      }
   }

   at = (memory->memory_given_first + memory->memory_given_count) % RSX_D3D12_TEXTURE_MEMORY_GIVEN;
   memory->memory_given[at]    = *place;
   memory->memory_given_at[at] = commands->commands_value + 1;
   memory->memory_given_count++;
}

#endif /* _WIN32 */
