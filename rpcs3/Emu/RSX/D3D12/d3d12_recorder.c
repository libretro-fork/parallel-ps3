/* The recording of the Direct3D 12 renderer's command lists on a thread of
 * its own: see d3d12_recorder.h. Windows only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d12.h>

#include <stdlib.h>
#include <string.h>

#include <retro_atomic.h>

#include "../Common/call_ring.h"
#include "d3d12_recorder.h"

EXTERN_C const GUID IID_ID3D12DescriptorHeap;

/* A frame of some thousand draws is a fraction of it */
#define RECORDER_RING 0x400000u

/* The views of targets a list is told of, copied: in two halves, one of
 * which is gone back to once all that was told of it is made. A frame is
 * a part of one. */
#define RECORDER_VIEWS 2048u

struct recorder_views
{
   ID3D12DescriptorHeap       *views_heap;
   D3D12_CPU_DESCRIPTOR_HANDLE views_start;
   D3D12_DESCRIPTOR_HEAP_TYPE  views_type;
   UINT                        views_size;
   uint32_t                    views_half;     /* the one in use */
   uint32_t                    views_used;     /* of it */
   size_t                      views_left[2];  /* the ring's position when a half was gone from */
};

/* (mingw's declaration returns the handle where Direct3D takes a pointer) */
typedef void (STDMETHODCALLTYPE *recorder_heap_start_t)(ID3D12DescriptorHeap*, D3D12_CPU_DESCRIPTOR_HANDLE*);

/* The list that is none: the renderer's pointer is to this */
struct rsx_d3d12_recorder
{
   ID3D12GraphicsCommandListVtbl *lpVtbl; /* first: what makes it a list */
   ID3D12GraphicsCommandListVtbl  recorder_calls;
   ID3D12GraphicsCommandList     *recorder_list;   /* the ring's thread's */
   ID3D12Fence                   *recorder_fence;
   bool                           recorder_open;   /* the ring's thread's */
   retro_atomic_int_t             recorder_is_lost;
   struct rsx_call_ring           recorder_ring;
   ID3D12Device                  *recorder_device;
   struct recorder_views          recorder_colours;
   struct recorder_views          recorder_depths;
};

enum recorder_op
{
   RECORDER_RUN = 1,
   RECORDER_OPEN,
   RECORDER_OMSetRenderTargets,
   RECORDER_DrawInstanced,
   RECORDER_DrawIndexedInstanced,
   RECORDER_IASetPrimitiveTopology,
   RECORDER_OMSetStencilRef,
   RECORDER_SetPipelineState,
   RECORDER_SetGraphicsRootSignature,
   RECORDER_SetGraphicsRootDescriptorTable,
   RECORDER_SetGraphicsRootConstantBufferView,
   RECORDER_CopyBufferRegion,
   RECORDER_CopyResource,
   RECORDER_BeginQuery,
   RECORDER_EndQuery,
   RECORDER_ResolveQueryData,
   RECORDER_SetPredication,
   RECORDER_IASetIndexBuffer,
   RECORDER_OMSetBlendFactor,
   RECORDER_CopyTextureRegion,
   RECORDER_ResourceBarrier,
   RECORDER_RSSetViewports,
   RECORDER_RSSetScissorRects,
   RECORDER_SetDescriptorHeaps,
   RECORDER_SetGraphicsRoot32BitConstants,
   RECORDER_ClearRenderTargetView,
   RECORDER_ClearDepthStencilView
};

struct recorder_run  { ID3D12CommandQueue *queue; UINT64 value; };
struct recorder_open { ID3D12CommandAllocator *allocator; };
struct recorder_OMSetRenderTargets { D3D12_CPU_DESCRIPTOR_HANDLE views[D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT]; D3D12_CPU_DESCRIPTOR_HANDLE depth; UINT count; BOOL range; int given; };
struct recorder_DrawInstanced { UINT v[4]; };
struct recorder_DrawIndexedInstanced { UINT v[3]; INT base; UINT first; };
struct recorder_IASetPrimitiveTopology { D3D12_PRIMITIVE_TOPOLOGY topology; };
struct recorder_OMSetStencilRef { UINT value; };
struct recorder_SetPipelineState { ID3D12PipelineState *pipeline; };
struct recorder_SetGraphicsRootSignature { ID3D12RootSignature *root; };
struct recorder_SetGraphicsRootDescriptorTable { UINT parameter; D3D12_GPU_DESCRIPTOR_HANDLE table; };
struct recorder_SetGraphicsRootConstantBufferView { UINT parameter; D3D12_GPU_VIRTUAL_ADDRESS address; };
struct recorder_CopyBufferRegion { ID3D12Resource *to; UINT64 to_offset; ID3D12Resource *from; UINT64 from_offset; UINT64 bytes; };
struct recorder_CopyResource { ID3D12Resource *to; ID3D12Resource *from; };
struct recorder_BeginQuery { ID3D12QueryHeap *heap; D3D12_QUERY_TYPE type; UINT index; };
struct recorder_EndQuery { ID3D12QueryHeap *heap; D3D12_QUERY_TYPE type; UINT index; };
struct recorder_ResolveQueryData { ID3D12QueryHeap *heap; D3D12_QUERY_TYPE type; UINT first; UINT count; ID3D12Resource *to; UINT64 offset; };
struct recorder_SetPredication { ID3D12Resource *buffer; UINT64 offset; D3D12_PREDICATION_OP operation; };
struct recorder_IASetIndexBuffer { D3D12_INDEX_BUFFER_VIEW view; int given; };
struct recorder_OMSetBlendFactor { FLOAT factor[4]; int given; };
struct recorder_CopyTextureRegion { D3D12_TEXTURE_COPY_LOCATION to; D3D12_TEXTURE_COPY_LOCATION from; D3D12_BOX box; UINT at[3]; int given; };
struct recorder_ResourceBarrier { UINT count; };
struct recorder_RSSetViewports { UINT count; };
struct recorder_RSSetScissorRects { UINT count; };
struct recorder_SetDescriptorHeaps { UINT count; };
struct recorder_SetGraphicsRoot32BitConstants { UINT parameter; UINT count; UINT offset; };
struct recorder_ClearRenderTargetView { D3D12_CPU_DESCRIPTOR_HANDLE view; FLOAT colour[4]; UINT count; };
struct recorder_ClearDepthStencilView { D3D12_CPU_DESCRIPTOR_HANDLE view; D3D12_CLEAR_FLAGS flags; FLOAT depth; UINT8 stencil; UINT count; };

/* An array after a call's other arguments */
#define RECORDER_AFTER(a) ((void*)((unsigned char*)(a) + RSX_CALL_RING_ALIGN(sizeof(*(a)))))
#define RECORDER_AFTER_CONST(a) ((const void*)((const unsigned char*)(a) + RSX_CALL_RING_ALIGN(sizeof(*(a)))))

/* ---- the renderer's thread ---- */

/* Views, one after another as they are at from, where they stay until the
 * calls that name them are made. The call is written after. */
static D3D12_CPU_DESCRIPTOR_HANDLE recorder_keep_views(struct rsx_d3d12_recorder *r, struct recorder_views *v,
      D3D12_CPU_DESCRIPTOR_HANDLE from, UINT count)
{
   D3D12_CPU_DESCRIPTOR_HANDLE to;

   if (v->views_used + count > RECORDER_VIEWS / 2)
   {
      v->views_left[v->views_half] = r->recorder_ring.ring_made;
      v->views_half                = !v->views_half;
      v->views_used                = 0;
      rsx_call_ring_until(&r->recorder_ring, v->views_left[v->views_half]);
   }
   to.ptr = v->views_start.ptr + (SIZE_T)(v->views_half * (RECORDER_VIEWS / 2) + v->views_used) * v->views_size;
   ID3D12Device_CopyDescriptorsSimple(r->recorder_device, count, to, from, v->views_type);
   v->views_used += count;
   return to;
}

static ULONG STDMETHODCALLTYPE recorder_keep(ID3D12GraphicsCommandList *list)
{
   (void)list;
   return 1;
}

static void STDMETHODCALLTYPE recorder_make_DrawInstanced(ID3D12GraphicsCommandList *list,
      UINT vertices, UINT instances, UINT first_vertex, UINT first_instance)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_DrawInstanced *a = (struct recorder_DrawInstanced*)rsx_call_ring_begin(ring, RECORDER_DrawInstanced, sizeof(*a));
   a->v[0] = vertices; a->v[1] = instances; a->v[2] = first_vertex; a->v[3] = first_instance;
   rsx_call_ring_end(ring, 16);
}

static void STDMETHODCALLTYPE recorder_make_DrawIndexedInstanced(ID3D12GraphicsCommandList *list,
      UINT indices, UINT instances, UINT first_index, INT base_vertex, UINT first_instance)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_DrawIndexedInstanced *a = (struct recorder_DrawIndexedInstanced*)rsx_call_ring_begin(ring, RECORDER_DrawIndexedInstanced, sizeof(*a));
   a->v[0] = indices; a->v[1] = instances; a->v[2] = first_index; a->base = base_vertex; a->first = first_instance;
   rsx_call_ring_end(ring, 16);
}

static void STDMETHODCALLTYPE recorder_make_IASetPrimitiveTopology(ID3D12GraphicsCommandList *list,
      D3D12_PRIMITIVE_TOPOLOGY topology)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_IASetPrimitiveTopology *a = (struct recorder_IASetPrimitiveTopology*)rsx_call_ring_begin(ring, RECORDER_IASetPrimitiveTopology, sizeof(*a));
   a->topology = topology;
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_OMSetStencilRef(ID3D12GraphicsCommandList *list,
      UINT value)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_OMSetStencilRef *a = (struct recorder_OMSetStencilRef*)rsx_call_ring_begin(ring, RECORDER_OMSetStencilRef, sizeof(*a));
   a->value = value;
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_SetPipelineState(ID3D12GraphicsCommandList *list,
      ID3D12PipelineState *pipeline)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_SetPipelineState *a = (struct recorder_SetPipelineState*)rsx_call_ring_begin(ring, RECORDER_SetPipelineState, sizeof(*a));
   a->pipeline = pipeline;
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_SetGraphicsRootSignature(ID3D12GraphicsCommandList *list,
      ID3D12RootSignature *root)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_SetGraphicsRootSignature *a = (struct recorder_SetGraphicsRootSignature*)rsx_call_ring_begin(ring, RECORDER_SetGraphicsRootSignature, sizeof(*a));
   a->root = root;
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_SetGraphicsRootDescriptorTable(ID3D12GraphicsCommandList *list,
      UINT parameter, D3D12_GPU_DESCRIPTOR_HANDLE table)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_SetGraphicsRootDescriptorTable *a = (struct recorder_SetGraphicsRootDescriptorTable*)rsx_call_ring_begin(ring, RECORDER_SetGraphicsRootDescriptorTable, sizeof(*a));
   a->parameter = parameter; a->table = table;
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_SetGraphicsRootConstantBufferView(ID3D12GraphicsCommandList *list,
      UINT parameter, D3D12_GPU_VIRTUAL_ADDRESS address)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_SetGraphicsRootConstantBufferView *a = (struct recorder_SetGraphicsRootConstantBufferView*)rsx_call_ring_begin(ring, RECORDER_SetGraphicsRootConstantBufferView, sizeof(*a));
   a->parameter = parameter; a->address = address;
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_CopyBufferRegion(ID3D12GraphicsCommandList *list,
      ID3D12Resource *to, UINT64 to_offset, ID3D12Resource *from, UINT64 from_offset, UINT64 bytes)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_CopyBufferRegion *a = (struct recorder_CopyBufferRegion*)rsx_call_ring_begin(ring, RECORDER_CopyBufferRegion, sizeof(*a));
   a->to = to; a->to_offset = to_offset; a->from = from; a->from_offset = from_offset; a->bytes = bytes;
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_CopyResource(ID3D12GraphicsCommandList *list,
      ID3D12Resource *to, ID3D12Resource *from)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_CopyResource *a = (struct recorder_CopyResource*)rsx_call_ring_begin(ring, RECORDER_CopyResource, sizeof(*a));
   a->to = to; a->from = from;
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_BeginQuery(ID3D12GraphicsCommandList *list,
      ID3D12QueryHeap *heap, D3D12_QUERY_TYPE type, UINT index)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_BeginQuery *a = (struct recorder_BeginQuery*)rsx_call_ring_begin(ring, RECORDER_BeginQuery, sizeof(*a));
   a->heap = heap; a->type = type; a->index = index;
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_EndQuery(ID3D12GraphicsCommandList *list,
      ID3D12QueryHeap *heap, D3D12_QUERY_TYPE type, UINT index)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_EndQuery *a = (struct recorder_EndQuery*)rsx_call_ring_begin(ring, RECORDER_EndQuery, sizeof(*a));
   a->heap = heap; a->type = type; a->index = index;
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_ResolveQueryData(ID3D12GraphicsCommandList *list,
      ID3D12QueryHeap *heap, D3D12_QUERY_TYPE type, UINT first, UINT count, ID3D12Resource *to, UINT64 offset)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_ResolveQueryData *a = (struct recorder_ResolveQueryData*)rsx_call_ring_begin(ring, RECORDER_ResolveQueryData, sizeof(*a));
   a->heap = heap; a->type = type; a->first = first; a->count = count; a->to = to; a->offset = offset;
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_SetPredication(ID3D12GraphicsCommandList *list,
      ID3D12Resource *buffer, UINT64 offset, D3D12_PREDICATION_OP operation)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_SetPredication *a = (struct recorder_SetPredication*)rsx_call_ring_begin(ring, RECORDER_SetPredication, sizeof(*a));
   a->buffer = buffer; a->offset = offset; a->operation = operation;
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_IASetIndexBuffer(ID3D12GraphicsCommandList *list,
      const D3D12_INDEX_BUFFER_VIEW *view)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_IASetIndexBuffer *a = (struct recorder_IASetIndexBuffer*)rsx_call_ring_begin(ring, RECORDER_IASetIndexBuffer, sizeof(*a));
   a->given = view != NULL;
   if (view)
      a->view = *view;
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_OMSetBlendFactor(ID3D12GraphicsCommandList *list,
      const FLOAT factor[4])
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_OMSetBlendFactor *a = (struct recorder_OMSetBlendFactor*)rsx_call_ring_begin(ring, RECORDER_OMSetBlendFactor, sizeof(*a));
   a->given = factor != NULL;
   if (factor)
      memcpy(a->factor, factor, sizeof(a->factor));
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_CopyTextureRegion(ID3D12GraphicsCommandList *list,
      const D3D12_TEXTURE_COPY_LOCATION *to, UINT x, UINT y, UINT z, const D3D12_TEXTURE_COPY_LOCATION *from, const D3D12_BOX *box)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_CopyTextureRegion *a = (struct recorder_CopyTextureRegion*)rsx_call_ring_begin(ring, RECORDER_CopyTextureRegion, sizeof(*a));
   a->to = *to; a->from = *from; a->at[0] = x; a->at[1] = y; a->at[2] = z;
   a->given = box != NULL;
   if (box)
      a->box = *box;
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_ResourceBarrier(ID3D12GraphicsCommandList *list,
      UINT count, const D3D12_RESOURCE_BARRIER *barriers)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_ResourceBarrier *a = (struct recorder_ResourceBarrier*)rsx_call_ring_begin(ring, RECORDER_ResourceBarrier,
         RSX_CALL_RING_ALIGN(sizeof(*a)) + count * sizeof(D3D12_RESOURCE_BARRIER));
   a->count = count;
   if (count)
      memcpy(RECORDER_AFTER(a), barriers, count * sizeof(D3D12_RESOURCE_BARRIER));
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_RSSetViewports(ID3D12GraphicsCommandList *list,
      UINT count, const D3D12_VIEWPORT *viewports)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_RSSetViewports *a = (struct recorder_RSSetViewports*)rsx_call_ring_begin(ring, RECORDER_RSSetViewports,
         RSX_CALL_RING_ALIGN(sizeof(*a)) + count * sizeof(D3D12_VIEWPORT));
   a->count = count;
   if (count)
      memcpy(RECORDER_AFTER(a), viewports, count * sizeof(D3D12_VIEWPORT));
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_RSSetScissorRects(ID3D12GraphicsCommandList *list,
      UINT count, const D3D12_RECT *rects)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_RSSetScissorRects *a = (struct recorder_RSSetScissorRects*)rsx_call_ring_begin(ring, RECORDER_RSSetScissorRects,
         RSX_CALL_RING_ALIGN(sizeof(*a)) + count * sizeof(D3D12_RECT));
   a->count = count;
   if (count)
      memcpy(RECORDER_AFTER(a), rects, count * sizeof(D3D12_RECT));
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_SetDescriptorHeaps(ID3D12GraphicsCommandList *list,
      UINT count, ID3D12DescriptorHeap *const *heaps)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_SetDescriptorHeaps *a = (struct recorder_SetDescriptorHeaps*)rsx_call_ring_begin(ring, RECORDER_SetDescriptorHeaps,
         RSX_CALL_RING_ALIGN(sizeof(*a)) + count * sizeof(ID3D12DescriptorHeap *));
   a->count = count;
   if (count)
      memcpy(RECORDER_AFTER(a), heaps, count * sizeof(ID3D12DescriptorHeap *));
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_SetGraphicsRoot32BitConstants(ID3D12GraphicsCommandList *list,
      UINT parameter, UINT count, const void *words, UINT offset)
{
   struct rsx_call_ring *ring = &((struct rsx_d3d12_recorder*)list)->recorder_ring;
   struct recorder_SetGraphicsRoot32BitConstants *a = (struct recorder_SetGraphicsRoot32BitConstants*)rsx_call_ring_begin(ring, RECORDER_SetGraphicsRoot32BitConstants,
         RSX_CALL_RING_ALIGN(sizeof(*a)) + count * sizeof(UINT));
   a->parameter = parameter; a->count = count; a->offset = offset;
   if (count)
      memcpy(RECORDER_AFTER(a), words, count * sizeof(UINT));
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_ClearRenderTargetView(ID3D12GraphicsCommandList *list,
      D3D12_CPU_DESCRIPTOR_HANDLE view, const FLOAT colour[4], UINT count, const D3D12_RECT *rects)
{
   struct rsx_d3d12_recorder *r = (struct rsx_d3d12_recorder*)list;
   struct rsx_call_ring *ring   = &r->recorder_ring;
   const D3D12_CPU_DESCRIPTOR_HANDLE kept = recorder_keep_views(r, &r->recorder_colours, view, 1);
   struct recorder_ClearRenderTargetView *a = (struct recorder_ClearRenderTargetView*)rsx_call_ring_begin(ring, RECORDER_ClearRenderTargetView,
         RSX_CALL_RING_ALIGN(sizeof(*a)) + count * sizeof(D3D12_RECT));
   a->view = kept; a->count = count;
   memcpy(a->colour, colour, sizeof(a->colour));
   if (count)
      memcpy(RECORDER_AFTER(a), rects, count * sizeof(D3D12_RECT));
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_ClearDepthStencilView(ID3D12GraphicsCommandList *list,
      D3D12_CPU_DESCRIPTOR_HANDLE view, D3D12_CLEAR_FLAGS flags, FLOAT depth, UINT8 stencil, UINT count, const D3D12_RECT *rects)
{
   struct rsx_d3d12_recorder *r = (struct rsx_d3d12_recorder*)list;
   struct rsx_call_ring *ring   = &r->recorder_ring;
   const D3D12_CPU_DESCRIPTOR_HANDLE kept = recorder_keep_views(r, &r->recorder_depths, view, 1);
   struct recorder_ClearDepthStencilView *a = (struct recorder_ClearDepthStencilView*)rsx_call_ring_begin(ring, RECORDER_ClearDepthStencilView,
         RSX_CALL_RING_ALIGN(sizeof(*a)) + count * sizeof(D3D12_RECT));
   a->view = kept; a->flags = flags; a->depth = depth; a->stencil = stencil; a->count = count;
   if (count)
      memcpy(RECORDER_AFTER(a), rects, count * sizeof(D3D12_RECT));
   rsx_call_ring_end(ring, 1);
}

static void STDMETHODCALLTYPE recorder_make_OMSetRenderTargets(ID3D12GraphicsCommandList *list,
      UINT count, const D3D12_CPU_DESCRIPTOR_HANDLE *views, BOOL range, const D3D12_CPU_DESCRIPTOR_HANDLE *depth)
{
   struct rsx_d3d12_recorder *r = (struct rsx_d3d12_recorder*)list;
   struct recorder_OMSetRenderTargets *a;
   D3D12_CPU_DESCRIPTOR_HANDLE colours[D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT];
   D3D12_CPU_DESCRIPTOR_HANDLE deep;
   UINT i;

   deep.ptr = 0;
   if (depth)
      deep = recorder_keep_views(r, &r->recorder_depths, *depth, 1);
   if (!views || count > D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT)
      count = 0;
   if (range && count)
      colours[0] = recorder_keep_views(r, &r->recorder_colours, views[0], count);
   else
      for (i = 0; i < count; i++)
         colours[i] = recorder_keep_views(r, &r->recorder_colours, views[i], 1);

   a = (struct recorder_OMSetRenderTargets*)rsx_call_ring_begin(&r->recorder_ring, RECORDER_OMSetRenderTargets, sizeof(*a));
   a->count = count;
   a->range = range;
   a->given = depth != NULL;
   a->depth = deep;
   if (count)
      memcpy(a->views, colours, (range ? 1 : count) * sizeof(*colours));
   rsx_call_ring_end(&r->recorder_ring, 1);
}

/* ---- the ring's thread ---- */

static void recorder_play(void *userdata, uint32_t op, const void *args)
{
   struct rsx_d3d12_recorder *r    = (struct rsx_d3d12_recorder*)userdata;
   ID3D12GraphicsCommandList *list = r->recorder_list;

   if (op == RECORDER_RUN)
   {
      const struct recorder_run *a = (const struct recorder_run*)args;
      /* a list Direct3D refuses is not run, and is waited for no longer
       * than one that is */
      if (r->recorder_open && SUCCEEDED(ID3D12GraphicsCommandList_Close(list)))
      {
         ID3D12CommandList *lists[1];
         lists[0] = (ID3D12CommandList*)list;
         ID3D12CommandQueue_ExecuteCommandLists(a->queue, 1, lists);
      }
      r->recorder_open = false;
      ID3D12CommandQueue_Signal(a->queue, r->recorder_fence, a->value);
      return;
   }

   if (op == RECORDER_OPEN)
   {
      const struct recorder_open *a = (const struct recorder_open*)args;
      if (     !retro_atomic_load_relaxed_int(&r->recorder_is_lost)
            && SUCCEEDED(ID3D12CommandAllocator_Reset(a->allocator))
            && SUCCEEDED(ID3D12GraphicsCommandList_Reset(list, a->allocator, NULL)))
         r->recorder_open = true;
      else
         retro_atomic_store_release_int(&r->recorder_is_lost, 1);
      return;
   }

   if (!r->recorder_open)
      return;

   switch (op)
   {
      case RECORDER_OMSetRenderTargets:
      {
         const struct recorder_OMSetRenderTargets *a = (const struct recorder_OMSetRenderTargets*)args;
         ID3D12GraphicsCommandList_OMSetRenderTargets(list, a->count, a->count ? a->views : NULL, a->range, a->given ? &a->depth : NULL);
         break;
      }
      case RECORDER_DrawInstanced:
      {
         const struct recorder_DrawInstanced *a = (const struct recorder_DrawInstanced*)args;
         ID3D12GraphicsCommandList_DrawInstanced(list, a->v[0], a->v[1], a->v[2], a->v[3]);
         break;
      }
      case RECORDER_DrawIndexedInstanced:
      {
         const struct recorder_DrawIndexedInstanced *a = (const struct recorder_DrawIndexedInstanced*)args;
         ID3D12GraphicsCommandList_DrawIndexedInstanced(list, a->v[0], a->v[1], a->v[2], a->base, a->first);
         break;
      }
      case RECORDER_IASetPrimitiveTopology:
      {
         const struct recorder_IASetPrimitiveTopology *a = (const struct recorder_IASetPrimitiveTopology*)args;
         ID3D12GraphicsCommandList_IASetPrimitiveTopology(list, a->topology);
         break;
      }
      case RECORDER_OMSetStencilRef:
      {
         const struct recorder_OMSetStencilRef *a = (const struct recorder_OMSetStencilRef*)args;
         ID3D12GraphicsCommandList_OMSetStencilRef(list, a->value);
         break;
      }
      case RECORDER_SetPipelineState:
      {
         const struct recorder_SetPipelineState *a = (const struct recorder_SetPipelineState*)args;
         ID3D12GraphicsCommandList_SetPipelineState(list, a->pipeline);
         break;
      }
      case RECORDER_SetGraphicsRootSignature:
      {
         const struct recorder_SetGraphicsRootSignature *a = (const struct recorder_SetGraphicsRootSignature*)args;
         ID3D12GraphicsCommandList_SetGraphicsRootSignature(list, a->root);
         break;
      }
      case RECORDER_SetGraphicsRootDescriptorTable:
      {
         const struct recorder_SetGraphicsRootDescriptorTable *a = (const struct recorder_SetGraphicsRootDescriptorTable*)args;
         ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(list, a->parameter, a->table);
         break;
      }
      case RECORDER_SetGraphicsRootConstantBufferView:
      {
         const struct recorder_SetGraphicsRootConstantBufferView *a = (const struct recorder_SetGraphicsRootConstantBufferView*)args;
         ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(list, a->parameter, a->address);
         break;
      }
      case RECORDER_CopyBufferRegion:
      {
         const struct recorder_CopyBufferRegion *a = (const struct recorder_CopyBufferRegion*)args;
         ID3D12GraphicsCommandList_CopyBufferRegion(list, a->to, a->to_offset, a->from, a->from_offset, a->bytes);
         break;
      }
      case RECORDER_CopyResource:
      {
         const struct recorder_CopyResource *a = (const struct recorder_CopyResource*)args;
         ID3D12GraphicsCommandList_CopyResource(list, a->to, a->from);
         break;
      }
      case RECORDER_BeginQuery:
      {
         const struct recorder_BeginQuery *a = (const struct recorder_BeginQuery*)args;
         ID3D12GraphicsCommandList_BeginQuery(list, a->heap, a->type, a->index);
         break;
      }
      case RECORDER_EndQuery:
      {
         const struct recorder_EndQuery *a = (const struct recorder_EndQuery*)args;
         ID3D12GraphicsCommandList_EndQuery(list, a->heap, a->type, a->index);
         break;
      }
      case RECORDER_ResolveQueryData:
      {
         const struct recorder_ResolveQueryData *a = (const struct recorder_ResolveQueryData*)args;
         ID3D12GraphicsCommandList_ResolveQueryData(list, a->heap, a->type, a->first, a->count, a->to, a->offset);
         break;
      }
      case RECORDER_SetPredication:
      {
         const struct recorder_SetPredication *a = (const struct recorder_SetPredication*)args;
         ID3D12GraphicsCommandList_SetPredication(list, a->buffer, a->offset, a->operation);
         break;
      }
      case RECORDER_IASetIndexBuffer:
      {
         const struct recorder_IASetIndexBuffer *a = (const struct recorder_IASetIndexBuffer*)args;
         ID3D12GraphicsCommandList_IASetIndexBuffer(list, a->given ? &a->view : NULL);
         break;
      }
      case RECORDER_OMSetBlendFactor:
      {
         const struct recorder_OMSetBlendFactor *a = (const struct recorder_OMSetBlendFactor*)args;
         ID3D12GraphicsCommandList_OMSetBlendFactor(list, a->given ? a->factor : NULL);
         break;
      }
      case RECORDER_CopyTextureRegion:
      {
         const struct recorder_CopyTextureRegion *a = (const struct recorder_CopyTextureRegion*)args;
         ID3D12GraphicsCommandList_CopyTextureRegion(list, &a->to, a->at[0], a->at[1], a->at[2], &a->from, a->given ? &a->box : NULL);
         break;
      }
      case RECORDER_ResourceBarrier:
      {
         const struct recorder_ResourceBarrier *a = (const struct recorder_ResourceBarrier*)args;
         ID3D12GraphicsCommandList_ResourceBarrier(list, a->count, (const D3D12_RESOURCE_BARRIER*)RECORDER_AFTER_CONST(a));
         break;
      }
      case RECORDER_RSSetViewports:
      {
         const struct recorder_RSSetViewports *a = (const struct recorder_RSSetViewports*)args;
         ID3D12GraphicsCommandList_RSSetViewports(list, a->count, (const D3D12_VIEWPORT*)RECORDER_AFTER_CONST(a));
         break;
      }
      case RECORDER_RSSetScissorRects:
      {
         const struct recorder_RSSetScissorRects *a = (const struct recorder_RSSetScissorRects*)args;
         ID3D12GraphicsCommandList_RSSetScissorRects(list, a->count, (const D3D12_RECT*)RECORDER_AFTER_CONST(a));
         break;
      }
      case RECORDER_SetDescriptorHeaps:
      {
         const struct recorder_SetDescriptorHeaps *a = (const struct recorder_SetDescriptorHeaps*)args;
         ID3D12GraphicsCommandList_SetDescriptorHeaps(list, a->count, (ID3D12DescriptorHeap * const*)RECORDER_AFTER_CONST(a));
         break;
      }
      case RECORDER_SetGraphicsRoot32BitConstants:
      {
         const struct recorder_SetGraphicsRoot32BitConstants *a = (const struct recorder_SetGraphicsRoot32BitConstants*)args;
         ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(list, a->parameter, a->count, (const UINT*)RECORDER_AFTER_CONST(a), a->offset);
         break;
      }
      case RECORDER_ClearRenderTargetView:
      {
         const struct recorder_ClearRenderTargetView *a = (const struct recorder_ClearRenderTargetView*)args;
         ID3D12GraphicsCommandList_ClearRenderTargetView(list, a->view, a->colour, a->count, a->count ? (const D3D12_RECT*)RECORDER_AFTER_CONST(a) : NULL);
         break;
      }
      case RECORDER_ClearDepthStencilView:
      {
         const struct recorder_ClearDepthStencilView *a = (const struct recorder_ClearDepthStencilView*)args;
         ID3D12GraphicsCommandList_ClearDepthStencilView(list, a->view, a->flags, a->depth, a->stencil, a->count, a->count ? (const D3D12_RECT*)RECORDER_AFTER_CONST(a) : NULL);
         break;
      }
      default:
         break;
   }
}

/* ---- both ends ---- */

static bool recorder_views_make(struct rsx_d3d12_recorder *r, struct recorder_views *v, D3D12_DESCRIPTOR_HEAP_TYPE type)
{
   D3D12_DESCRIPTOR_HEAP_DESC desc;
   memset(&desc, 0, sizeof(desc));
   desc.Type           = type;
   desc.NumDescriptors = RECORDER_VIEWS;
   if (FAILED(ID3D12Device_CreateDescriptorHeap(r->recorder_device, &desc, &IID_ID3D12DescriptorHeap, (void**)&v->views_heap)))
      return false;
   v->views_type = type;
   v->views_size = ID3D12Device_GetDescriptorHandleIncrementSize(r->recorder_device, type);
   ((recorder_heap_start_t)v->views_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart)(v->views_heap, &v->views_start);
   return true;
}

static void recorder_let_go(struct rsx_d3d12_recorder *r)
{
   if (r->recorder_colours.views_heap)
      ID3D12DescriptorHeap_Release(r->recorder_colours.views_heap);
   if (r->recorder_depths.views_heap)
      ID3D12DescriptorHeap_Release(r->recorder_depths.views_heap);
   free(r);
}

struct rsx_d3d12_recorder *rsx_d3d12_recorder_make(ID3D12Device *device, ID3D12GraphicsCommandList *list, ID3D12Fence *fence)
{
   struct rsx_d3d12_recorder *r = (struct rsx_d3d12_recorder*)calloc(1, sizeof(*r));
   ID3D12GraphicsCommandListVtbl *calls;

   if (!r)
      return NULL;
   r->recorder_device = device;
   r->recorder_list   = list;
   r->recorder_fence  = fence;
   r->recorder_open   = true;
   retro_atomic_int_init(&r->recorder_is_lost, 0);

   calls          = &r->recorder_calls;
   r->lpVtbl      = calls;
   calls->AddRef  = recorder_keep;
   calls->Release = recorder_keep;
   calls->OMSetRenderTargets = recorder_make_OMSetRenderTargets;
   calls->DrawInstanced = recorder_make_DrawInstanced;
   calls->DrawIndexedInstanced = recorder_make_DrawIndexedInstanced;
   calls->IASetPrimitiveTopology = recorder_make_IASetPrimitiveTopology;
   calls->OMSetStencilRef = recorder_make_OMSetStencilRef;
   calls->SetPipelineState = recorder_make_SetPipelineState;
   calls->SetGraphicsRootSignature = recorder_make_SetGraphicsRootSignature;
   calls->SetGraphicsRootDescriptorTable = recorder_make_SetGraphicsRootDescriptorTable;
   calls->SetGraphicsRootConstantBufferView = recorder_make_SetGraphicsRootConstantBufferView;
   calls->CopyBufferRegion = recorder_make_CopyBufferRegion;
   calls->CopyResource = recorder_make_CopyResource;
   calls->BeginQuery = recorder_make_BeginQuery;
   calls->EndQuery = recorder_make_EndQuery;
   calls->ResolveQueryData = recorder_make_ResolveQueryData;
   calls->SetPredication = recorder_make_SetPredication;
   calls->IASetIndexBuffer = recorder_make_IASetIndexBuffer;
   calls->OMSetBlendFactor = recorder_make_OMSetBlendFactor;
   calls->CopyTextureRegion = recorder_make_CopyTextureRegion;
   calls->ResourceBarrier = recorder_make_ResourceBarrier;
   calls->RSSetViewports = recorder_make_RSSetViewports;
   calls->RSSetScissorRects = recorder_make_RSSetScissorRects;
   calls->SetDescriptorHeaps = recorder_make_SetDescriptorHeaps;
   calls->SetGraphicsRoot32BitConstants = recorder_make_SetGraphicsRoot32BitConstants;
   calls->ClearRenderTargetView = recorder_make_ClearRenderTargetView;
   calls->ClearDepthStencilView = recorder_make_ClearDepthStencilView;

   if (     !recorder_views_make(r, &r->recorder_colours, D3D12_DESCRIPTOR_HEAP_TYPE_RTV)
         || !recorder_views_make(r, &r->recorder_depths, D3D12_DESCRIPTOR_HEAP_TYPE_DSV)
         || !rsx_call_ring_start(&r->recorder_ring, RECORDER_RING, recorder_play, r))
   {
      recorder_let_go(r);
      return NULL;
   }
   return r;
}

ID3D12GraphicsCommandList *rsx_d3d12_recorder_list(struct rsx_d3d12_recorder *r)
{
   return (ID3D12GraphicsCommandList*)r;
}

void rsx_d3d12_recorder_run(struct rsx_d3d12_recorder *r, ID3D12CommandQueue *queue, UINT64 value)
{
   struct recorder_run *a = (struct recorder_run*)rsx_call_ring_begin(&r->recorder_ring, RECORDER_RUN, sizeof(*a));
   a->queue = queue;
   a->value = value;
   rsx_call_ring_end(&r->recorder_ring, RSX_CALL_RING_WAKE);
}

void rsx_d3d12_recorder_open(struct rsx_d3d12_recorder *r, ID3D12CommandAllocator *allocator)
{
   struct recorder_open *a = (struct recorder_open*)rsx_call_ring_begin(&r->recorder_ring, RECORDER_OPEN, sizeof(*a));
   a->allocator = allocator;
   rsx_call_ring_end(&r->recorder_ring, 1);
}

bool rsx_d3d12_recorder_lost(struct rsx_d3d12_recorder *r)
{
   return retro_atomic_load_acquire_int(&r->recorder_is_lost) != 0;
}

void rsx_d3d12_recorder_drain(struct rsx_d3d12_recorder *r)
{
   rsx_call_ring_drain(&r->recorder_ring);
}

void rsx_d3d12_recorder_free(struct rsx_d3d12_recorder *r)
{
   if (!r)
      return;
   rsx_call_ring_stop(&r->recorder_ring);
   recorder_let_go(r);
}

#endif /* _WIN32 */
