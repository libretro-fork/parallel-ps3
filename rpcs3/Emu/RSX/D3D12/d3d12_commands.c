/* The Direct3D 12 renderer's command lists: see d3d12_commands.h. Windows
 * only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d12.h>

#include <stdlib.h>
#include <string.h>

#include "d3d12_commands.h"
#include "d3d12_recorder.h"

/* The interface identifiers, defined in libretro_d3d12_device.c */
EXTERN_C const GUID IID_ID3D12CommandAllocator;
EXTERN_C const GUID IID_ID3D12GraphicsCommandList;
EXTERN_C const GUID IID_ID3D12Fence;

static bool rsx_d3d12_commands_add(struct rsx_d3d12_commands *c)
{
   if (c->commands_count >= RSX_D3D12_COMMANDS_ALLOCATORS)
      return false;
   if (FAILED(ID3D12Device_CreateCommandAllocator(c->commands_device, D3D12_COMMAND_LIST_TYPE_DIRECT,
               &IID_ID3D12CommandAllocator, (void**)&c->commands_allocators[c->commands_count])))
      return false;
   c->commands_ended[c->commands_count] = 0;
   c->commands_count++;
   return true;
}

bool rsx_d3d12_commands_make(struct rsx_d3d12_commands *c, ID3D12Device *device, ID3D12CommandQueue *queue)
{
   memset(c, 0, sizeof(*c));
   if (!device || !queue)
      return false;
   c->commands_device = device;
   c->commands_queue  = queue;
   c->commands_event  = CreateEventA(NULL, FALSE, FALSE, NULL);
   if (     !c->commands_event
         || FAILED(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void**)&c->commands_fence))
         || !rsx_d3d12_commands_add(c)
         || FAILED(ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT,
               c->commands_allocators[0], NULL, &IID_ID3D12GraphicsCommandList, (void**)&c->commands_list_real)))
   {
      rsx_d3d12_commands_free(c);
      return false;
   }
   c->commands_list = c->commands_list_real;
   return true;
}

bool rsx_d3d12_commands_record_apart(struct rsx_d3d12_commands *c)
{
   if (!c->commands_list || c->commands_recorder)
      return false;
   c->commands_recorder = rsx_d3d12_recorder_make(c->commands_device, c->commands_list_real, c->commands_fence);
   if (!c->commands_recorder)
      return false;
   c->commands_list = rsx_d3d12_recorder_list(c->commands_recorder);
   return true;
}

void rsx_d3d12_commands_drain(struct rsx_d3d12_commands *c)
{
   if (c->commands_recorder)
      rsx_d3d12_recorder_drain(c->commands_recorder);
}

/* What the GPU is past, let go of */
static void rsx_d3d12_commands_retired_poll(struct rsx_d3d12_commands *c, UINT64 done)
{
   while (c->commands_retired_count && c->commands_retired_at[c->commands_retired_first] <= done)
   {
      IUnknown *object = c->commands_retired[c->commands_retired_first];
      IUnknown_Release(object);
      c->commands_retired_first = (c->commands_retired_first + 1) % c->commands_retired_room;
      c->commands_retired_count--;
   }
}

void rsx_d3d12_commands_retire(struct rsx_d3d12_commands *c, IUnknown *object)
{
   uint32_t at;

   if (!object)
      return;
   if (c->commands_retired_count == c->commands_retired_room)
   {
      /* more at once than there was ever room for: the ring is made
       * longer, its oldest first again */
      uint32_t room      = c->commands_retired_room ? c->commands_retired_room * 2 : 64;
      IUnknown **objects = (IUnknown**)malloc(room * sizeof(*objects));
      UINT64 *values     = (UINT64*)malloc(room * sizeof(*values));
      uint32_t i;
      if (!objects || !values)
      {
         /* no memory for the note: the queue is waited for, which is the
          * one other way never to free what a list draws with */
         free(objects);
         free(values);
         if (c->commands_list)
            rsx_d3d12_commands_wait(c, rsx_d3d12_commands_run(c));
         IUnknown_Release(object);
         return;
      }
      for (i = 0; i < c->commands_retired_count; i++)
      {
         uint32_t from = (c->commands_retired_first + i) % c->commands_retired_room;
         objects[i] = c->commands_retired[from];
         values[i]  = c->commands_retired_at[from];
      }
      free(c->commands_retired);
      free(c->commands_retired_at);
      c->commands_retired       = objects;
      c->commands_retired_at    = values;
      c->commands_retired_first = 0;
      c->commands_retired_room  = room;
   }
   at = (c->commands_retired_first + c->commands_retired_count) % c->commands_retired_room;
   c->commands_retired[at]    = object;
   c->commands_retired_at[at] = c->commands_value + 1;
   c->commands_retired_count++;
}

void rsx_d3d12_commands_free(struct rsx_d3d12_commands *c)
{
   uint32_t i;
   rsx_d3d12_recorder_free(c->commands_recorder);
   /* the queue is idle: all of it */
   rsx_d3d12_commands_retired_poll(c, ~(UINT64)0);
   free(c->commands_retired);
   free(c->commands_retired_at);
   if (c->commands_list_real)
      ID3D12GraphicsCommandList_Release(c->commands_list_real);
   for (i = 0; i < c->commands_count; i++)
      ID3D12CommandAllocator_Release(c->commands_allocators[i]);
   if (c->commands_fence)
      ID3D12Fence_Release(c->commands_fence);
   if (c->commands_event)
      CloseHandle(c->commands_event);
   memset(c, 0, sizeof(*c));
}

bool rsx_d3d12_commands_done(const struct rsx_d3d12_commands *c, UINT64 value)
{
   return ID3D12Fence_GetCompletedValue(c->commands_fence) >= value;
}

void rsx_d3d12_commands_wait(struct rsx_d3d12_commands *c, UINT64 value)
{
   if (rsx_d3d12_commands_done(c, value))
      return;
   if (SUCCEEDED(ID3D12Fence_SetEventOnCompletion(c->commands_fence, value, c->commands_event)))
      WaitForSingleObject(c->commands_event, INFINITE);
}

UINT64 rsx_d3d12_commands_run(struct rsx_d3d12_commands *c)
{
   ID3D12CommandList *lists[1];
   UINT64 done, value;
   uint32_t i, next, oldest;

   if (!c->commands_list)
      return 0;
   if (c->commands_recorder)
   {
      value = ++c->commands_value;
      rsx_d3d12_recorder_run(c->commands_recorder, c->commands_queue, value);
   }
   else if (FAILED(ID3D12GraphicsCommandList_Close(c->commands_list)))
   {
      /* a list Direct3D refuses is not run; the next starts clean */
      value = c->commands_value;
   }
   else
   {
      lists[0] = (ID3D12CommandList*)c->commands_list;
      ID3D12CommandQueue_ExecuteCommandLists(c->commands_queue, 1, lists);
      value = ++c->commands_value;
      ID3D12CommandQueue_Signal(c->commands_queue, c->commands_fence, value);
   }
   c->commands_ended[c->commands_now] = value;

   /* An allocator the GPU is past: the next in the ring that is, else a new
    * one, else - the ring full and none free - the oldest, waited for */
   done   = ID3D12Fence_GetCompletedValue(c->commands_fence);
   rsx_d3d12_commands_retired_poll(c, done);
   next   = RSX_D3D12_COMMANDS_ALLOCATORS;
   oldest = 0;
   for (i = 1; i <= c->commands_count; i++)
   {
      uint32_t at = (c->commands_now + i) % c->commands_count;
      if (c->commands_ended[at] <= done)
      {
         next = at;
         break;
      }
      if (c->commands_ended[at] < c->commands_ended[oldest])
         oldest = at;
   }
   if (next == RSX_D3D12_COMMANDS_ALLOCATORS)
   {
      if (rsx_d3d12_commands_add(c))
         next = c->commands_count - 1;
      else
      {
         c->commands_waits++;
         rsx_d3d12_commands_wait(c, c->commands_ended[oldest]);
         next = oldest;
      }
   }

   c->commands_now = next;
   if (c->commands_recorder)
   {
      if (rsx_d3d12_recorder_lost(c->commands_recorder))
      {
         c->commands_list = NULL;
         return 0;
      }
      rsx_d3d12_recorder_open(c->commands_recorder, c->commands_allocators[next]);
      return value;
   }
   if (     FAILED(ID3D12CommandAllocator_Reset(c->commands_allocators[next]))
         || FAILED(ID3D12GraphicsCommandList_Reset(c->commands_list, c->commands_allocators[next], NULL)))
   {
      c->commands_list = NULL;
      return 0;
   }
   return value;
}

void rsx_d3d12_commands_transition(struct rsx_d3d12_commands *c, ID3D12Resource *resource,
      D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
   D3D12_RESOURCE_BARRIER barrier;
   if (!c->commands_list || !resource || from == to)
      return;
   memset(&barrier, 0, sizeof(barrier));
   barrier.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
   barrier.Transition.pResource   = resource;
   barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
   barrier.Transition.StateBefore = from;
   barrier.Transition.StateAfter  = to;
   ID3D12GraphicsCommandList_ResourceBarrier(c->commands_list, 1, &barrier);
}

#endif /* _WIN32 */
