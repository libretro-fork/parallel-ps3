/* The Direct3D 12 renderer's command lists.
 *
 * One list is open at a time, for the renderer's thread to record into.
 * Running it gives its commands to the queue and opens the next at once, on
 * an allocator the GPU is past: the allocators are a ring, each with the
 * fence value its last list ended at, and the fence is only looked at
 * (GetCompletedValue) - the thread does not wait for the GPU. When every
 * allocator is still in use another is made, up to
 * RSX_D3D12_COMMANDS_ALLOCATORS; past that, which is the GPU more than that
 * many lists behind, the thread waits on the fence's event for the oldest.
 *
 * The renderer's thread alone. Windows only. C89. */

#ifndef RSX_D3D12_COMMANDS_H
#define RSX_D3D12_COMMANDS_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d12.h>

#include <boolean.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RSX_D3D12_COMMANDS_ALLOCATORS 32

struct rsx_d3d12_commands
{
   ID3D12CommandQueue        *commands_queue;
   ID3D12Device              *commands_device;
   ID3D12GraphicsCommandList *commands_list;       /* open, on commands_allocators[commands_now]; or the recorder's */
   ID3D12GraphicsCommandList *commands_list_real;
   struct rsx_d3d12_recorder *commands_recorder;  /* NULL: the calls are made where they are */
   ID3D12Fence               *commands_fence;
   HANDLE                     commands_event;
   ID3D12CommandAllocator    *commands_allocators[RSX_D3D12_COMMANDS_ALLOCATORS];
   UINT64                     commands_ended[RSX_D3D12_COMMANDS_ALLOCATORS];  /* the fence's value once its last list has run */
   uint32_t                   commands_count;      /* allocators made */
   uint32_t                   commands_now;
   UINT64                     commands_value;      /* the last value signalled */
   uint32_t                   commands_waits;      /* times the thread had to wait for the GPU */
   /* What was let go of while a list could still draw with it, oldest
    * first, each with the fence's value once no list does */
   IUnknown                 **commands_retired;
   UINT64                    *commands_retired_at;
   uint32_t                   commands_retired_first;
   uint32_t                   commands_retired_count;
   uint32_t                   commands_retired_room;
};

/* An open list on the queue. False, with nothing kept, when it cannot be had. */
bool rsx_d3d12_commands_make(struct rsx_d3d12_commands *c, ID3D12Device *device, ID3D12CommandQueue *queue);

/* The lists' calls made on a thread of its own from now on
 * (d3d12_recorder.h). False when it cannot be had: they are made by the
 * caller's as before. */
bool rsx_d3d12_commands_record_apart(struct rsx_d3d12_commands *c);

/* Until every call so far is made: before anything else is done to the
 * queue that is to come after the lists run, and before what was recorded
 * is let go of. At once without a thread for them. */
void rsx_d3d12_commands_drain(struct rsx_d3d12_commands *c);

/* The queue idle or about to be released: everything let go of */
void rsx_d3d12_commands_free(struct rsx_d3d12_commands *c);

/* The open list's commands to the queue, and the next list open. The value
 * the fence has once the GPU has run them; 0 when the next list could not
 * be opened (commands_list is then NULL and nothing more can be recorded). */
UINT64 rsx_d3d12_commands_run(struct rsx_d3d12_commands *c);

/* Lets go of the caller's reference to object - a resource, a heap, a
 * pipeline - once the GPU has run the list now open, which may draw with
 * it, and every list before: never while one can. Nothing waits. */
void rsx_d3d12_commands_retire(struct rsx_d3d12_commands *c, IUnknown *object);

/* Whether the GPU has run the commands rsx_d3d12_commands_run gave value for */
bool rsx_d3d12_commands_done(const struct rsx_d3d12_commands *c, UINT64 value);

/* Waits, on the fence's event, until it has: for a read of what the GPU
 * wrote, and for shutting down */
void rsx_d3d12_commands_wait(struct rsx_d3d12_commands *c, UINT64 value);

/* A resource from one state into another, on the open list */
void rsx_d3d12_commands_transition(struct rsx_d3d12_commands *c, ID3D12Resource *resource,
      D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to);

#ifdef __cplusplus
}
#endif

#endif
