/* The Direct3D 12 renderer's device, queue, and its frames' textures and
 * fences: see libretro_d3d12_device.h. Windows only. C89. */

#ifdef _WIN32

/* The interface identifiers used here are defined here: no import library
 * for them is needed */
#define INITGUID
#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d12.h>

#include <string.h>

#include <dynamic/dylib.h>

#include <retro_atomic.h>

#include "libretro_d3d12_device.h"
#include "libretro_d3d11_frames.h"
#include "libretro_sw_frames.h"

typedef HRESULT (WINAPI *lr_d3d12_create_device_t)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);

/* A heap's first descriptor. The method gives a struct back, which C
 * headers have had two ways: called here as the binary interface has it. */
typedef void (STDMETHODCALLTYPE *lr_d3d12_heap_start_t)(ID3D12DescriptorHeap*, D3D12_CPU_DESCRIPTOR_HANDLE*);

#define LR_D3D12_RELEASE(type, what) do { if (what) { type##_Release(what); (what) = NULL; } } while (0)

static struct
{
   dylib_t                library;
   ID3D12Device          *device;
   ID3D12CommandQueue    *draw_queue;    /* the renderer's thread's: the frontend's, but without one */
   ID3D12CommandQueue    *front_queue;   /* retro_run's */
   /* The frontend's new one (ID3D12CommandQueue*), held, for the renderer's
    * thread to take */
   retro_atomic_ptr_t     next_queue;
   ID3D12Fence           *moved;
   UINT64                 moved_value;
   ID3D12Fence           *drawn;
   ID3D12Fence           *shown;
   HANDLE                 drawn_event;
   UINT64                 drawn_value;   /* retro_run's: what the frame taken last is drawn at */
   D3D12_RESOURCE_STATES  frame_state;
   ID3D12DescriptorHeap  *targets;       /* a view for each slot, then the read-back texture's */
   UINT                   target_size;
   ID3D12Resource        *slots[LR_D3D11_FRAMES_SLOTS];
   /* Nonzero while frames go to the frontend as textures; read by the
    * renderer's thread at every frame */
   retro_atomic_int_t     shared;

   /* read back */
   ID3D12Resource            *readback_texture;
   ID3D12Resource            *readback_buffer;
   ID3D12CommandAllocator    *readback_allocator;
   ID3D12GraphicsCommandList *readback_list;
   ID3D12Fence               *readback_fence;
   HANDLE                     readback_event;
   UINT64                     readback_value;
   int                        readback_width;
   int                        readback_height;
   UINT                       readback_pitch;
} lr_d3d12;

static void lr_d3d12_target_at(unsigned index, D3D12_CPU_DESCRIPTOR_HANDLE *target)
{
   ((lr_d3d12_heap_start_t)lr_d3d12.targets->lpVtbl->GetCPUDescriptorHandleForHeapStart)(lr_d3d12.targets, target);
   target->ptr += (SIZE_T)lr_d3d12.target_size * index;
}

static ID3D12Resource *lr_d3d12_make_texture(int width, int height, DXGI_FORMAT format, D3D12_RESOURCE_STATES state)
{
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;
   D3D12_CLEAR_VALUE clear;
   ID3D12Resource *texture = NULL;

   memset(&heap, 0, sizeof(heap));
   heap.Type = D3D12_HEAP_TYPE_DEFAULT;
   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
   desc.Width            = (UINT64)width;
   desc.Height           = (UINT)height;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.Format           = format;
   desc.SampleDesc.Count = 1;
   desc.Flags            = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
   memset(&clear, 0, sizeof(clear));
   clear.Format = format;
   if (FAILED(ID3D12Device_CreateCommittedResource(lr_d3d12.device, &heap, D3D12_HEAP_FLAG_NONE, &desc, state,
               &clear, &IID_ID3D12Resource, (void**)&texture)))
      return NULL;
   return texture;
}

/* --- the frames' ops ----------------------------------------------------- */

static bool lr_d3d12_op_draw_make(void *ud, unsigned slot, int width, int height)
{
   D3D12_CPU_DESCRIPTOR_HANDLE target;
   (void)ud;

   /* the frontend is past the slot, and the renderer's queue past its last
    * draw into it: the wait the hand-over put in the queue came before */
   LR_D3D12_RELEASE(ID3D12Resource, lr_d3d12.slots[slot]);
   lr_d3d12.slots[slot] = lr_d3d12_make_texture(width, height, LR_D3D12_FRAME_FORMAT, lr_d3d12.frame_state);
   if (!lr_d3d12.slots[slot])
      return false;
   lr_d3d12_target_at(slot, &target);
   ID3D12Device_CreateRenderTargetView(lr_d3d12.device, lr_d3d12.slots[slot], NULL, target);
   return true;
}

static void lr_d3d12_op_draw_signal(void *ud, uint64_t value)
{
   (void)ud;
   ID3D12CommandQueue_Signal(lr_d3d12.draw_queue, lr_d3d12.drawn, (UINT64)value);
}

static void lr_d3d12_op_draw_wait(void *ud, uint64_t value)
{
   (void)ud;
   ID3D12CommandQueue_Wait(lr_d3d12.draw_queue, lr_d3d12.shown, (UINT64)value);
}

static bool lr_d3d12_op_draw_past(void *ud, uint64_t value)
{
   (void)ud;
   return ID3D12Fence_GetCompletedValue(lr_d3d12.shown) >= (UINT64)value;
}

static bool lr_d3d12_op_show_open(void *ud, unsigned slot)
{
   /* one device: the texture is the frontend's to read as it is */
   (void)ud;
   return lr_d3d12.slots[slot] != NULL;
}

static void lr_d3d12_op_show_wait(void *ud, uint64_t value)
{
   /* the frontend waits for it, or lr_d3d12_device_drawn_wait does */
   (void)ud;
   lr_d3d12.drawn_value = (UINT64)value;
}

static void lr_d3d12_op_show_signal(void *ud, uint64_t value)
{
   (void)ud;
   if (lr_d3d12.front_queue)
      ID3D12CommandQueue_Signal(lr_d3d12.front_queue, lr_d3d12.shown, (UINT64)value);
}

/* --- the device ----------------------------------------------------------- */

static bool lr_d3d12_open_rest(void)
{
   static const struct lr_d3d11_frames_ops ops =
   {
      lr_d3d12_op_draw_make, lr_d3d12_op_draw_signal, lr_d3d12_op_draw_wait, lr_d3d12_op_draw_past,
      lr_d3d12_op_show_open, lr_d3d12_op_show_wait, lr_d3d12_op_show_signal
   };
   D3D12_DESCRIPTOR_HEAP_DESC heap;

   memset(&heap, 0, sizeof(heap));
   heap.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
   heap.NumDescriptors = LR_D3D11_FRAMES_SLOTS + 1;
   if (     FAILED(ID3D12Device_CreateFence(lr_d3d12.device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void**)&lr_d3d12.moved))
         || FAILED(ID3D12Device_CreateFence(lr_d3d12.device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void**)&lr_d3d12.drawn))
         || FAILED(ID3D12Device_CreateFence(lr_d3d12.device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void**)&lr_d3d12.shown))
         || FAILED(ID3D12Device_CreateFence(lr_d3d12.device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void**)&lr_d3d12.readback_fence))
         || FAILED(ID3D12Device_CreateDescriptorHeap(lr_d3d12.device, &heap, &IID_ID3D12DescriptorHeap, (void**)&lr_d3d12.targets))
         || FAILED(ID3D12Device_CreateCommandAllocator(lr_d3d12.device, D3D12_COMMAND_LIST_TYPE_DIRECT,
               &IID_ID3D12CommandAllocator, (void**)&lr_d3d12.readback_allocator))
         || FAILED(ID3D12Device_CreateCommandList(lr_d3d12.device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT,
               lr_d3d12.readback_allocator, NULL, &IID_ID3D12GraphicsCommandList, (void**)&lr_d3d12.readback_list)))
      return false;
   ID3D12GraphicsCommandList_Close(lr_d3d12.readback_list);
   lr_d3d12.target_size    = ID3D12Device_GetDescriptorHandleIncrementSize(lr_d3d12.device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
   lr_d3d12.drawn_event    = CreateEventA(NULL, FALSE, FALSE, NULL);
   lr_d3d12.readback_event = CreateEventA(NULL, FALSE, FALSE, NULL);
   if (!lr_d3d12.drawn_event || !lr_d3d12.readback_event)
      return false;
   lr_d3d11_frames_set_ops(&ops, NULL);
   return true;
}

bool lr_d3d12_device_open(ID3D12Device *frontend_device, ID3D12CommandQueue *frontend_queue,
      D3D12_RESOURCE_STATES required_state)
{
   lr_d3d12_device_close();
   if (!frontend_device || !frontend_queue)
      return false;

   lr_d3d12.device = frontend_device;
   ID3D12Device_AddRef(frontend_device);
   lr_d3d12.front_queue = frontend_queue;
   ID3D12CommandQueue_AddRef(frontend_queue);
   lr_d3d12.draw_queue = frontend_queue;
   ID3D12CommandQueue_AddRef(frontend_queue);
   lr_d3d12.frame_state = required_state;
   if (!lr_d3d12_open_rest())
   {
      lr_d3d12_device_close();
      return false;
   }
   retro_atomic_store_release_int(&lr_d3d12.shared, 1);
   return true;
}

bool lr_d3d12_device_open_alone(void)
{
   lr_d3d12_create_device_t create;
   D3D12_COMMAND_QUEUE_DESC queue;

   lr_d3d12_device_close();
   lr_d3d12.library = dylib_load("d3d12.dll");
   create = lr_d3d12.library ? (lr_d3d12_create_device_t)dylib_proc(lr_d3d12.library, "D3D12CreateDevice") : NULL;
   if (     !create
         || FAILED(create(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void**)&lr_d3d12.device))
         || !lr_d3d12.device)
   {
      lr_d3d12_device_close();
      return false;
   }
   lr_d3d12.frame_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
   memset(&queue, 0, sizeof(queue));
   queue.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
   if (     FAILED(ID3D12Device_CreateCommandQueue(lr_d3d12.device, &queue, &IID_ID3D12CommandQueue, (void**)&lr_d3d12.draw_queue))
         || !lr_d3d12_open_rest())
   {
      lr_d3d12_device_close();
      return false;
   }
   return true;
}

void lr_d3d12_device_close(void)
{
   ID3D12CommandQueue *next = (ID3D12CommandQueue*)retro_atomic_exchange_ptr(&lr_d3d12.next_queue, NULL);
   unsigned i;

   retro_atomic_store_release_int(&lr_d3d12.shared, 0);
   LR_D3D12_RELEASE(ID3D12CommandQueue, next);
   for (i = 0; i < LR_D3D11_FRAMES_SLOTS; i++)
      LR_D3D12_RELEASE(ID3D12Resource, lr_d3d12.slots[i]);
   LR_D3D12_RELEASE(ID3D12Resource, lr_d3d12.readback_texture);
   LR_D3D12_RELEASE(ID3D12Resource, lr_d3d12.readback_buffer);
   LR_D3D12_RELEASE(ID3D12GraphicsCommandList, lr_d3d12.readback_list);
   LR_D3D12_RELEASE(ID3D12CommandAllocator, lr_d3d12.readback_allocator);
   LR_D3D12_RELEASE(ID3D12Fence, lr_d3d12.readback_fence);
   LR_D3D12_RELEASE(ID3D12DescriptorHeap, lr_d3d12.targets);
   LR_D3D12_RELEASE(ID3D12Fence, lr_d3d12.drawn);
   LR_D3D12_RELEASE(ID3D12Fence, lr_d3d12.shown);
   LR_D3D12_RELEASE(ID3D12Fence, lr_d3d12.moved);
   LR_D3D12_RELEASE(ID3D12CommandQueue, lr_d3d12.draw_queue);
   LR_D3D12_RELEASE(ID3D12CommandQueue, lr_d3d12.front_queue);
   LR_D3D12_RELEASE(ID3D12Device, lr_d3d12.device);
   if (lr_d3d12.drawn_event)
      CloseHandle(lr_d3d12.drawn_event);
   if (lr_d3d12.readback_event)
      CloseHandle(lr_d3d12.readback_event);
   if (lr_d3d12.library)
      dylib_close(lr_d3d12.library);
   memset(&lr_d3d12, 0, sizeof(lr_d3d12));
   lr_d3d11_frames_reset();
}

ID3D12Device         *lr_d3d12_device(void)             { return lr_d3d12.device; }
D3D12_RESOURCE_STATES lr_d3d12_device_frame_state(void) { return lr_d3d12.frame_state; }
ID3D12Fence          *lr_d3d12_device_drawn_fence(void) { return lr_d3d12.drawn; }
UINT64                lr_d3d12_device_drawn_value(void) { return lr_d3d12.drawn_value; }

bool lr_d3d12_device_queue_moved(void)
{
   return retro_atomic_load_acquire_ptr(&lr_d3d12.next_queue) != NULL;
}

ID3D12CommandQueue *lr_d3d12_device_queue(void)
{
   ID3D12CommandQueue *next = (ID3D12CommandQueue*)retro_atomic_load_acquire_ptr(&lr_d3d12.next_queue);

   if (next && (next = (ID3D12CommandQueue*)retro_atomic_exchange_ptr(&lr_d3d12.next_queue, NULL)))
   {
      if (lr_d3d12.draw_queue)
      {
         /* what comes now is after all that went to the last one */
         ID3D12CommandQueue_Signal(lr_d3d12.draw_queue, lr_d3d12.moved, ++lr_d3d12.moved_value);
         ID3D12CommandQueue_Wait(next, lr_d3d12.moved, lr_d3d12.moved_value);
         ID3D12CommandQueue_Release(lr_d3d12.draw_queue);
      }
      lr_d3d12.draw_queue = next;
   }
   return lr_d3d12.draw_queue;
}

ID3D12Resource *lr_d3d12_device_slot_texture(int slot)
{
   return slot >= 0 && slot < LR_D3D11_FRAMES_SLOTS ? lr_d3d12.slots[slot] : NULL;
}

void lr_d3d12_device_slot_target(int slot, D3D12_CPU_DESCRIPTOR_HANDLE *target)
{
   target->ptr = 0;
   if (slot >= 0 && slot < LR_D3D11_FRAMES_SLOTS && lr_d3d12.targets)
      lr_d3d12_target_at((unsigned)slot, target);
}

void lr_d3d12_device_drawn_wait(void)
{
   if (!lr_d3d12.drawn || ID3D12Fence_GetCompletedValue(lr_d3d12.drawn) >= lr_d3d12.drawn_value)
      return;
   if (SUCCEEDED(ID3D12Fence_SetEventOnCompletion(lr_d3d12.drawn, lr_d3d12.drawn_value, lr_d3d12.drawn_event)))
      WaitForSingleObject(lr_d3d12.drawn_event, INFINITE);
}

bool lr_d3d12_device_shared(void)
{
   return retro_atomic_load_acquire_int(&lr_d3d12.shared) != 0;
}

void lr_d3d12_device_front_lost(void)
{
   /* the renderer's thread reads this at its next frame, and draws that one
    * to be read back */
   retro_atomic_store_release_int(&lr_d3d12.shared, 0);
   LR_D3D12_RELEASE(ID3D12CommandQueue, lr_d3d12.front_queue);
}

bool lr_d3d12_device_front_again(ID3D12Device *frontend_device, ID3D12CommandQueue *frontend_queue,
      D3D12_RESOURCE_STATES required_state)
{
   ID3D12CommandQueue *last;

   if (     !lr_d3d12.device || !frontend_queue
         || frontend_device != lr_d3d12.device || required_state != lr_d3d12.frame_state)
      return false;

   lr_d3d12_device_front_lost();
   lr_d3d12.front_queue = frontend_queue;
   ID3D12CommandQueue_AddRef(frontend_queue);

   /* the renderer's from its next frame on; one it never came to is let go */
   ID3D12CommandQueue_AddRef(frontend_queue);
   last = (ID3D12CommandQueue*)retro_atomic_exchange_ptr(&lr_d3d12.next_queue, frontend_queue);
   LR_D3D12_RELEASE(ID3D12CommandQueue, last);

   lr_d3d11_frames_show_again();
   retro_atomic_store_release_int(&lr_d3d12.shared, 1);
   return true;
}

/* --- read back ----------------------------------------------------------- */

ID3D12Resource *lr_d3d12_device_readback_target(int width, int height, D3D12_CPU_DESCRIPTOR_HANDLE *target)
{
   D3D12_HEAP_PROPERTIES heap;
   D3D12_RESOURCE_DESC desc;

   target->ptr = 0;
   if (!lr_d3d12.device || width <= 0 || height <= 0)
      return NULL;
   lr_d3d12_target_at(LR_D3D11_FRAMES_SLOTS, target);
   if (lr_d3d12.readback_texture && lr_d3d12.readback_width == width && lr_d3d12.readback_height == height)
      return lr_d3d12.readback_texture;

   /* the last frame of the old size was waited for where it was published */
   LR_D3D12_RELEASE(ID3D12Resource, lr_d3d12.readback_texture);
   LR_D3D12_RELEASE(ID3D12Resource, lr_d3d12.readback_buffer);

   /* Blue first, as the frontend's 32-bit software frames are; a row of the
    * copy starts at a multiple of 256 bytes */
   lr_d3d12.readback_pitch   = ((UINT)width * 4u + 255u) & ~255u;
   lr_d3d12.readback_texture = lr_d3d12_make_texture(width, height, DXGI_FORMAT_B8G8R8A8_UNORM, D3D12_RESOURCE_STATE_RENDER_TARGET);
   memset(&heap, 0, sizeof(heap));
   heap.Type = D3D12_HEAP_TYPE_READBACK;
   memset(&desc, 0, sizeof(desc));
   desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
   desc.Width            = (UINT64)lr_d3d12.readback_pitch * (UINT)height;
   desc.Height           = 1;
   desc.DepthOrArraySize = 1;
   desc.MipLevels        = 1;
   desc.SampleDesc.Count = 1;
   desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
   if (     !lr_d3d12.readback_texture
         || FAILED(ID3D12Device_CreateCommittedResource(lr_d3d12.device, &heap, D3D12_HEAP_FLAG_NONE, &desc,
               D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&lr_d3d12.readback_buffer)))
   {
      LR_D3D12_RELEASE(ID3D12Resource, lr_d3d12.readback_texture);
      LR_D3D12_RELEASE(ID3D12Resource, lr_d3d12.readback_buffer);
      target->ptr = 0;
      return NULL;
   }
   ID3D12Device_CreateRenderTargetView(lr_d3d12.device, lr_d3d12.readback_texture, NULL, *target);
   lr_d3d12.readback_width  = width;
   lr_d3d12.readback_height = height;
   return lr_d3d12.readback_texture;
}

void lr_d3d12_device_readback_publish(void)
{
   D3D12_TEXTURE_COPY_LOCATION dst, src;
   D3D12_RESOURCE_BARRIER barrier;
   ID3D12CommandList *lists[1];
   D3D12_RANGE none;
   size_t pitch = (size_t)lr_d3d12.readback_width * 4;
   uint8_t *out, *map = NULL;
   int y;

   if (!lr_d3d12.readback_texture)
      return;
   if (     FAILED(ID3D12CommandAllocator_Reset(lr_d3d12.readback_allocator))
         || FAILED(ID3D12GraphicsCommandList_Reset(lr_d3d12.readback_list, lr_d3d12.readback_allocator, NULL)))
      return;

   memset(&barrier, 0, sizeof(barrier));
   barrier.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
   barrier.Transition.pResource   = lr_d3d12.readback_texture;
   barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
   barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
   barrier.Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_SOURCE;
   ID3D12GraphicsCommandList_ResourceBarrier(lr_d3d12.readback_list, 1, &barrier);
   memset(&dst, 0, sizeof(dst));
   memset(&src, 0, sizeof(src));
   src.pResource = lr_d3d12.readback_texture;
   src.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
   dst.pResource = lr_d3d12.readback_buffer;
   dst.Type      = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
   dst.PlacedFootprint.Footprint.Format   = DXGI_FORMAT_B8G8R8A8_UNORM;
   dst.PlacedFootprint.Footprint.Width    = (UINT)lr_d3d12.readback_width;
   dst.PlacedFootprint.Footprint.Height   = (UINT)lr_d3d12.readback_height;
   dst.PlacedFootprint.Footprint.Depth    = 1;
   dst.PlacedFootprint.Footprint.RowPitch = lr_d3d12.readback_pitch;
   ID3D12GraphicsCommandList_CopyTextureRegion(lr_d3d12.readback_list, &dst, 0, 0, 0, &src, NULL);
   barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
   barrier.Transition.StateAfter  = D3D12_RESOURCE_STATE_RENDER_TARGET;
   ID3D12GraphicsCommandList_ResourceBarrier(lr_d3d12.readback_list, 1, &barrier);
   if (FAILED(ID3D12GraphicsCommandList_Close(lr_d3d12.readback_list)))
      return;
   lists[0] = (ID3D12CommandList*)lr_d3d12.readback_list;
   ID3D12CommandQueue_ExecuteCommandLists(lr_d3d12.draw_queue, 1, lists);
   ID3D12CommandQueue_Signal(lr_d3d12.draw_queue, lr_d3d12.readback_fence, ++lr_d3d12.readback_value);
   if (     ID3D12Fence_GetCompletedValue(lr_d3d12.readback_fence) < lr_d3d12.readback_value
         && SUCCEEDED(ID3D12Fence_SetEventOnCompletion(lr_d3d12.readback_fence, lr_d3d12.readback_value, lr_d3d12.readback_event)))
      WaitForSingleObject(lr_d3d12.readback_event, INFINITE);

   if (FAILED(ID3D12Resource_Map(lr_d3d12.readback_buffer, 0, NULL, (void**)&map)) || !map)
      return;
   out = sw_frames_begin(pitch * (size_t)lr_d3d12.readback_height);
   if (out)
   {
      for (y = 0; y < lr_d3d12.readback_height; y++)
         memcpy(out + (size_t)y * pitch, map + (size_t)y * lr_d3d12.readback_pitch, pitch);
      sw_frames_end((unsigned)lr_d3d12.readback_width, (unsigned)lr_d3d12.readback_height, pitch);
   }
   none.Begin = none.End = 0;
   ID3D12Resource_Unmap(lr_d3d12.readback_buffer, 0, &none);
}

#endif /* _WIN32 */
