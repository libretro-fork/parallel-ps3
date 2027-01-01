/* The recording of the Direct3D 12 renderer's command lists on a thread of
 * its own.
 *
 * The renderer's thread works out each draw; what the driver does with the
 * calls that put it into a command list is much of that thread's time, and
 * giving a list to the queue more so. With this the renderer records into
 * a list that is none: each call is written into a ring (call_ring.h) with
 * what it points to copied, and the ring's thread makes it on the real one,
 * in the same order, while the renderer goes on. The list's end, its run
 * and the fence's signal go the same way.
 *
 * Direct3D reads the view of a target where it is when a list is told of it,
 * and the renderer may by then have another there: the recorder has the
 * views it was given copied, to where they stay until they are read.
 *
 * What the renderer does to the queue itself, and the handing over of a
 * texture to the frontend, whose own lists are to come after the
 * renderer's on the same queue, are after rsx_d3d12_recorder_drain.
 *
 * The renderer's thread alone. Windows only. C89. */

#ifndef RSX_D3D12_RECORDER_H
#define RSX_D3D12_RECORDER_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d12.h>

#include <boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

struct rsx_d3d12_recorder;

/* For a list that is open: its calls are made by a new thread from now on.
 * NULL when that cannot be had; the list is then the caller's as before. */
struct rsx_d3d12_recorder *rsx_d3d12_recorder_make(ID3D12Device *device, ID3D12GraphicsCommandList *list, ID3D12Fence *fence);

/* The list to record into in place of the real one. Only the calls the
 * renderer makes of a list are there (d3d12_recorder.c) */
ID3D12GraphicsCommandList *rsx_d3d12_recorder_list(struct rsx_d3d12_recorder *r);

/* The list to the queue, which then signals value to the fence */
void rsx_d3d12_recorder_run(struct rsx_d3d12_recorder *r, ID3D12CommandQueue *queue, UINT64 value);

/* The list open again on this allocator, which the GPU is past */
void rsx_d3d12_recorder_open(struct rsx_d3d12_recorder *r, ID3D12CommandAllocator *allocator);

/* Whether the list could not be opened: nothing is recorded any more */
bool rsx_d3d12_recorder_lost(struct rsx_d3d12_recorder *r);

/* Until every call so far is made */
void rsx_d3d12_recorder_drain(struct rsx_d3d12_recorder *r);

/* After every call so far. The list is the caller's again. */
void rsx_d3d12_recorder_free(struct rsx_d3d12_recorder *r);

#ifdef __cplusplus
}
#endif

#endif
