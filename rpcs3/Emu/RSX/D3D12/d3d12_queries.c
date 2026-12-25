/* The Direct3D 12 renderer's visibility queries: see d3d12_queries.h.
 * Windows only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d12.h>

#include <string.h>

#include "d3d12_queries.h"

/* Defined in libretro_d3d12_device.c */
EXTERN_C const GUID IID_ID3D12Resource;
EXTERN_C const GUID IID_ID3D12QueryHeap;

static ID3D12Resource *rsx_d3d12_queries_memory(ID3D12Device *device, D3D12_HEAP_TYPE type, UINT64 size,
      D3D12_RESOURCE_STATES state)
{
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   ID3D12Resource *buffer = NULL;

   memset(&heap, 0, sizeof(heap));
   memset(&desc, 0, sizeof(desc));
   heap.Type             = type;
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width            = size;
   desc.Height           = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   if (FAILED(ID3D12Device_CreateCommittedResource(device, &heap, D3D12_HEAP_FLAG_NONE, &desc,
               state, NULL, &IID_ID3D12Resource, (void**)&buffer)))
      return NULL;
   return buffer;
}

bool rsx_d3d12_queries_make(struct rsx_d3d12_queries *q, ID3D12Device *device)
{
   D3D12_QUERY_HEAP_DESC desc;
   void *mapped = NULL;

   memset(q, 0, sizeof(*q));
   rsx_query_slots_reset(&q->queries_slots, RSX_QUERY_SLOTS);

   memset(&desc, 0, sizeof(desc));
   desc.Type  = D3D12_QUERY_HEAP_TYPE_OCCLUSION;
   desc.Count = RSX_QUERY_SLOTS;

   q->queries_buffer    = rsx_d3d12_queries_memory(device, D3D12_HEAP_TYPE_READBACK,
         RSX_QUERY_SLOTS * sizeof(UINT64), D3D12_RESOURCE_STATE_COPY_DEST);
   q->queries_parts     = rsx_d3d12_queries_memory(device, D3D12_HEAP_TYPE_DEFAULT,
         RSX_QUERY_SLOTS * sizeof(UINT64), D3D12_RESOURCE_STATE_COMMON);
   q->queries_condition = rsx_d3d12_queries_memory(device, D3D12_HEAP_TYPE_DEFAULT,
         sizeof(UINT64), D3D12_RESOURCE_STATE_COMMON);
   q->queries_constants = rsx_d3d12_queries_memory(device, D3D12_HEAP_TYPE_UPLOAD,
         2 * sizeof(UINT64), D3D12_RESOURCE_STATE_GENERIC_READ);

   if (     !q->queries_buffer || !q->queries_parts || !q->queries_condition || !q->queries_constants
         || FAILED(ID3D12Device_CreateQueryHeap(device, &desc, &IID_ID3D12QueryHeap, (void**)&q->queries_heap))
         || FAILED(ID3D12Resource_Map(q->queries_constants, 0, NULL, &mapped)))
   {
      rsx_d3d12_queries_free(q);
      return false;
   }

   ((UINT64*)mapped)[0] = 0;
   ((UINT64*)mapped)[1] = 1;
   ID3D12Resource_Unmap(q->queries_constants, 0, NULL);

   mapped = NULL;
   if (FAILED(ID3D12Resource_Map(q->queries_buffer, 0, NULL, &mapped)))
   {
      rsx_d3d12_queries_free(q);
      return false;
   }
   q->queries_counts = (const UINT64*)mapped;
   return true;
}

void rsx_d3d12_queries_free(struct rsx_d3d12_queries *q)
{
   if (q->queries_heap)
      ID3D12QueryHeap_Release(q->queries_heap);
   if (q->queries_buffer)
      ID3D12Resource_Release(q->queries_buffer);
   if (q->queries_parts)
      ID3D12Resource_Release(q->queries_parts);
   if (q->queries_condition)
      ID3D12Resource_Release(q->queries_condition);
   if (q->queries_constants)
      ID3D12Resource_Release(q->queries_constants);
   memset(q, 0, sizeof(*q));
   rsx_query_slots_reset(&q->queries_slots, RSX_QUERY_SLOTS);
}

void rsx_d3d12_queries_begin(struct rsx_d3d12_queries *q, uint32_t query)
{
   if (q->queries_heap)
      rsx_query_slots_begin(&q->queries_slots, query);
}

void rsx_d3d12_queries_count(struct rsx_d3d12_queries *q, struct rsx_d3d12_commands *commands)
{
   uint32_t slot;

   if (q->queries_slots.slots_now == RSX_QUERY_NONE || !commands->commands_list)
      return;

   slot = rsx_query_slots_open(&q->queries_slots);
   if (slot != RSX_QUERY_NONE)
      ID3D12GraphicsCommandList_BeginQuery(commands->commands_list, q->queries_heap, D3D12_QUERY_TYPE_OCCLUSION, slot);
}

void rsx_d3d12_queries_pause(struct rsx_d3d12_queries *q, struct rsx_d3d12_commands *commands)
{
   const uint32_t slot = rsx_query_slots_close(&q->queries_slots);

   if (slot == RSX_QUERY_NONE || !commands->commands_list)
      return;

   ID3D12GraphicsCommandList_EndQuery(commands->commands_list, q->queries_heap, D3D12_QUERY_TYPE_OCCLUSION, slot);
   q->queries_values[slot] = commands->commands_value + 1;

   /* (a slot can have been given up and taken again in one list: more than
    * there are of them are then ended in it, and it is there already) */
   if (q->queries_ended_count == RSX_QUERY_SLOTS)
      rsx_d3d12_queries_list_ends(q, commands);
   q->queries_ended[q->queries_ended_count++] = (uint16_t)slot;
}

void rsx_d3d12_queries_end(struct rsx_d3d12_queries *q, struct rsx_d3d12_commands *commands)
{
   rsx_d3d12_queries_pause(q, commands);
   q->queries_slots.slots_now = RSX_QUERY_NONE;
}

/* Each run of slots at once */
static void rsx_d3d12_queries_resolve(struct rsx_d3d12_queries *q, struct rsx_d3d12_commands *commands,
      const uint16_t *slots, uint32_t count, ID3D12Resource *to)
{
   uint32_t i, first = 0;

   for (i = 1; i <= count; i++)
   {
      if (i < count && slots[i] == slots[i - 1] + 1)
         continue;
      ID3D12GraphicsCommandList_ResolveQueryData(commands->commands_list, q->queries_heap, D3D12_QUERY_TYPE_OCCLUSION,
            slots[first], i - first, to, slots[first] * (UINT64)sizeof(UINT64));
      first = i;
   }
}

void rsx_d3d12_queries_list_ends(struct rsx_d3d12_queries *q, struct rsx_d3d12_commands *commands)
{
   if (!commands->commands_list)
      return;

   if (q->queries_slots.slots_open != RSX_QUERY_NONE)
      rsx_d3d12_queries_pause(q, commands);

   if (q->queries_ended_count)
      rsx_d3d12_queries_resolve(q, commands, q->queries_ended, q->queries_ended_count, q->queries_buffer);
   q->queries_ended_count = 0;
}

UINT64 rsx_d3d12_queries_value(const struct rsx_d3d12_queries *q, uint32_t query)
{
   const uint32_t last = q->queries_slots.slots_last[query];
   return last == RSX_QUERY_NONE ? 0 : q->queries_values[last];
}

uint32_t rsx_d3d12_queries_result(const struct rsx_d3d12_queries *q, uint32_t query)
{
   uint32_t slot = q->queries_slots.slots_first[query];
   UINT64 sum    = q->queries_slots.slots_short[query] ? 1 : 0;

   if (!q->queries_counts)
      return 1;

   for (; slot != RSX_QUERY_NONE; slot = q->queries_slots.slots_next[slot])
      sum += q->queries_counts[slot];
   return sum > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)sum;
}

/* A buffer from what it is in, in the open list, to where it is written or
 * skipped by. (Buffers are in no state as a list begins.) */
static void rsx_d3d12_queries_state(struct rsx_d3d12_commands *commands, ID3D12Resource *buffer, UINT64 *list, bool write)
{
   const UINT64 now = commands->commands_value + 1;
   if (write)
      rsx_d3d12_commands_transition(commands, buffer, *list == now ? D3D12_RESOURCE_STATE_PREDICATION : D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_STATE_COPY_DEST);
   else if (*list != now)
      rsx_d3d12_commands_transition(commands, buffer, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PREDICATION);
   *list = write ? 0 : now;
}

bool rsx_d3d12_queries_depend(struct rsx_d3d12_queries *q, struct rsx_d3d12_commands *commands,
      const uint16_t *queries, uint32_t count)
{
   ID3D12GraphicsCommandList *list = commands->commands_list;
   uint32_t i, slot, slots = 0;
   uint16_t only = 0;

   if (!q->queries_heap || !list)
      return false;

   for (i = 0; i < count; i++)
   {
      if (q->queries_slots.slots_short[queries[i]])
         return false;
      for (slot = q->queries_slots.slots_first[queries[i]]; slot != RSX_QUERY_NONE; slot = q->queries_slots.slots_next[slot])
      {
         only = (uint16_t)slot;
         slots++;
      }
   }

   if (!slots)
      return false;

   rsx_d3d12_queries_pause(q, commands);
   rsx_d3d12_queries_state(commands, q->queries_condition, &q->queries_condition_list, true);

   if (slots == 1)
      ID3D12GraphicsCommandList_ResolveQueryData(list, q->queries_heap, D3D12_QUERY_TYPE_OCCLUSION, only, 1, q->queries_condition, 0);
   else
   {
      /* A 1 is copied over the 0 by each that saw something: that copy is
       * itself skipped where nothing was */
      ID3D12GraphicsCommandList_CopyBufferRegion(list, q->queries_condition, 0, q->queries_constants, 0, sizeof(UINT64));
      rsx_d3d12_commands_transition(commands, q->queries_condition, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
      rsx_d3d12_commands_transition(commands, q->queries_condition, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COPY_DEST);

      rsx_d3d12_queries_state(commands, q->queries_parts, &q->queries_parts_list, true);
      for (i = 0; i < count; i++)
         for (slot = q->queries_slots.slots_first[queries[i]]; slot != RSX_QUERY_NONE; slot = q->queries_slots.slots_next[slot])
            ID3D12GraphicsCommandList_ResolveQueryData(list, q->queries_heap, D3D12_QUERY_TYPE_OCCLUSION, slot, 1,
                  q->queries_parts, slot * (UINT64)sizeof(UINT64));
      rsx_d3d12_commands_transition(commands, q->queries_parts, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PREDICATION);
      q->queries_parts_list = commands->commands_value + 1;

      for (i = 0; i < count; i++)
         for (slot = q->queries_slots.slots_first[queries[i]]; slot != RSX_QUERY_NONE; slot = q->queries_slots.slots_next[slot])
         {
            ID3D12GraphicsCommandList_SetPredication(list, q->queries_parts, slot * (UINT64)sizeof(UINT64), D3D12_PREDICATION_OP_EQUAL_ZERO);
            ID3D12GraphicsCommandList_CopyBufferRegion(list, q->queries_condition, 0, q->queries_constants, sizeof(UINT64), sizeof(UINT64));
         }
      ID3D12GraphicsCommandList_SetPredication(list, NULL, 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
   }

   rsx_d3d12_commands_transition(commands, q->queries_condition, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PREDICATION);
   q->queries_condition_list = commands->commands_value + 1;
   return true;
}

void rsx_d3d12_queries_skip(struct rsx_d3d12_queries *q, struct rsx_d3d12_commands *commands, bool on)
{
   if (!commands->commands_list)
      return;
   if (on)
      rsx_d3d12_queries_state(commands, q->queries_condition, &q->queries_condition_list, false);
   ID3D12GraphicsCommandList_SetPredication(commands->commands_list, on ? q->queries_condition : NULL, 0,
            D3D12_PREDICATION_OP_EQUAL_ZERO);
}

#endif /* _WIN32 */
