/* The Direct3D 12 renderer's device and its frames to the frontend
 * (libretro/libretro_d3d12_device.c, libretro_d3d11_frames.c) on a Direct3D
 * 12 driver: a queue standing for the frontend's, the renderer's own beside
 * it on the same device, each used from its own thread.
 *
 * The renderer draws each frame in two steps - all of it in a colour no
 * frame has, then all of it in the frame's own colour - and the frontend's
 * thread copies every frame it takes out of the texture it was handed, on
 * its own queue after the fence it was given, and reads it back:
 *
 * - every frame shown is whole and the frame's own colour: none half drawn,
 *   none drawn over by the next;
 * - every frame shown is newer than the last, at the size it was drawn (the
 *   size changes now and then).
 *
 * Windows only (built and run there, or under wine with a Direct3D 12).
 *
 * Usage: test_d3d12_device.exe */

#define COBJMACROS
#include <windows.h>
#include <d3d12.h>

#include <retro_atomic.h>

#include "../libretro_d3d12_device.h"
#include "../libretro_d3d11_frames.h"
#include "../libretro_sw_frames.h"
#include "test_common.h"

#define FRAMES 2000

static retro_atomic_int_t s_done;

/* A queue's lists, one at a time: run, and waited for before the next */
struct lists
{
   ID3D12CommandQueue        *queue;
   ID3D12CommandAllocator    *allocator;
   ID3D12GraphicsCommandList *list;
   ID3D12Fence               *fence;
   HANDLE                     event;
   UINT64                     value;
};

static int lists_make(struct lists *l, ID3D12Device *device, ID3D12CommandQueue *queue)
{
   memset(l, 0, sizeof(*l));
   l->queue = queue;
   l->event = CreateEventA(NULL, FALSE, FALSE, NULL);
   return SUCCEEDED(ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void**)&l->allocator))
      && SUCCEEDED(ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, l->allocator, NULL, &IID_ID3D12GraphicsCommandList, (void**)&l->list))
      && SUCCEEDED(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void**)&l->fence));
}

static void lists_run(struct lists *l, int wait)
{
   ID3D12CommandList *run[1];
   ID3D12GraphicsCommandList_Close(l->list);
   run[0] = (ID3D12CommandList*)l->list;
   ID3D12CommandQueue_ExecuteCommandLists(l->queue, 1, run);
   ID3D12CommandQueue_Signal(l->queue, l->fence, ++l->value);
   if (wait && ID3D12Fence_GetCompletedValue(l->fence) < l->value)
   {
      ID3D12Fence_SetEventOnCompletion(l->fence, l->value, l->event);
      WaitForSingleObject(l->event, INFINITE);
   }
}

/* The list again, once the queue is past the last it ran */
static void lists_again(struct lists *l)
{
   if (ID3D12Fence_GetCompletedValue(l->fence) < l->value)
   {
      ID3D12Fence_SetEventOnCompletion(l->fence, l->value, l->event);
      WaitForSingleObject(l->event, INFINITE);
   }
   ID3D12CommandAllocator_Reset(l->allocator);
   ID3D12GraphicsCommandList_Reset(l->list, l->allocator, NULL);
}

static void lists_free(struct lists *l)
{
   ID3D12Fence_Release(l->fence);
   ID3D12GraphicsCommandList_Release(l->list);
   ID3D12CommandAllocator_Release(l->allocator);
   CloseHandle(l->event);
}

static void transition(ID3D12GraphicsCommandList *list, ID3D12Resource *what, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
   D3D12_RESOURCE_BARRIER barrier;
   memset(&barrier, 0, sizeof(barrier));
   barrier.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
   barrier.Transition.pResource   = what;
   barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
   barrier.Transition.StateBefore = from;
   barrier.Transition.StateAfter  = to;
   ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &barrier);
}

static DWORD WINAPI renderer(LPVOID arg)
{
   struct lists l;
   int frame;
   (void)arg;

   TEST_CHECK(lists_make(&l, lr_d3d12_device(), lr_d3d12_device_queue()));
   for (frame = 1; frame <= FRAMES; frame++)
   {
      static const FLOAT unfinished[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
      D3D12_CPU_DESCRIPTOR_HANDLE target;
      FLOAT colour[4];
      int width = 64 + ((frame / 499) % 3) * 32;
      int slot  = lr_d3d11_frames_draw_slot(width, 48);
      ID3D12Resource *texture = lr_d3d12_device_slot_texture(slot);

      TEST_CHECK(slot >= 0 && texture);
      if (!texture)
         break;
      lr_d3d12_device_slot_target(slot, &target);

      /* the frame's number in blue and green - the texture's first two
       * bytes - red 0: never the unfinished white */
      colour[2] = (FLOAT)(frame & 255) / 255.0f;
      colour[1] = (FLOAT)((frame >> 8) & 255) / 255.0f;
      colour[0] = 0.0f;
      colour[3] = 1.0f;
      transition(l.list, texture, lr_d3d12_device_frame_state(), D3D12_RESOURCE_STATE_RENDER_TARGET);
      ID3D12GraphicsCommandList_ClearRenderTargetView(l.list, target, unfinished, 0, NULL);
      ID3D12GraphicsCommandList_ClearRenderTargetView(l.list, target, colour, 0, NULL);
      transition(l.list, texture, D3D12_RESOURCE_STATE_RENDER_TARGET, lr_d3d12_device_frame_state());
      lists_run(&l, 0);
      lr_d3d11_frames_publish();
      lists_again(&l);
   }
   lists_free(&l);
   retro_atomic_store_release_int(&s_done, 1);
   return 0;
}

/* The device by itself, its frames read back: a frame cleared to a colour
 * comes out of the software frames as that colour, blue first, at the size
 * it was drawn, and again at another size */
static int alone(void)
{
   static const FLOAT colour[4] = { 0.2f, 0.4f, 0.6f, 1.0f };
   struct lists l;
   int size, frames = 0;

   if (!lr_d3d12_device_open_alone())
   {
      printf("test_d3d12_device: no Direct3D 12 device here: skipped\n");
      return 0;
   }
   TEST_CHECK(lr_d3d12_device() && lr_d3d12_device_queue());
   TEST_CHECK(!lr_d3d12_device_shared());
   TEST_CHECK(lists_make(&l, lr_d3d12_device(), lr_d3d12_device_queue()));

   for (size = 0; size < 3; size++)
   {
      int width = size == 1 ? 96 : 64, height = size == 1 ? 40 : 48;
      D3D12_CPU_DESCRIPTOR_HANDLE target, again;
      ID3D12Resource *texture = lr_d3d12_device_readback_target(width, height, &target);
      const void *data = NULL;
      unsigned got_width = 0, got_height = 0;
      size_t pitch = 0;

      TEST_CHECK(texture != NULL && target.ptr);
      if (!texture)
         break;
      /* the same size again is the same texture */
      TEST_CHECK(lr_d3d12_device_readback_target(width, height, &again) == texture && again.ptr == target.ptr);
      ID3D12GraphicsCommandList_ClearRenderTargetView(l.list, target, colour, 0, NULL);
      lists_run(&l, 0);
      lr_d3d12_device_readback_publish();
      lists_again(&l);

      TEST_CHECK(sw_frames_take(&data, &got_width, &got_height, &pitch));
      TEST_CHECK((int)got_width == width && (int)got_height == height && pitch == (size_t)width * 4);
      if (data && (int)got_width == width && (int)got_height == height)
      {
         const uint8_t *first = (const uint8_t*)data;
         int x, y, whole = 1;
         for (y = 0; y < height; y++)
            for (x = 0; x < width; x++)
               whole &= !memcmp(first + (size_t)y * pitch + x * 4, first, 4);
         TEST_CHECK(whole);
         /* blue, green, red */
         TEST_CHECK(first[0] == 153 && first[1] == 102 && first[2] == 51 && first[3] == 255);
         frames++;
      }
   }
   lists_free(&l);
   lr_d3d12_device_close();
   sw_frames_free();
   TEST_CHECK(!lr_d3d12_device());
   printf("test_d3d12_device: the device by itself: %d frames read back whole, in the colour they were cleared to\n", frames);
   return frames;
}

int main(void)
{
   ID3D12Device *device = NULL;
   ID3D12CommandQueue *queue = NULL;
   ID3D12Resource *buffer = NULL;
   D3D12_COMMAND_QUEUE_DESC queue_desc;
   struct lists l;
   HANDLE thread;
   int last = 0, shown = 0, finished = 0;

   setvbuf(stdout, NULL, _IONBF, 0);
   if (alone() != 3 && test_failures)
      return 1;

   memset(&queue_desc, 0, sizeof(queue_desc));
   if (     FAILED(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void**)&device))
         || FAILED(ID3D12Device_CreateCommandQueue(device, &queue_desc, &IID_ID3D12CommandQueue, (void**)&queue)))
   {
      printf("test_d3d12_device: no Direct3D 12 device here: skipped\n");
      return test_failures ? 1 : 0;
   }
   TEST_CHECK(lr_d3d12_device_open(device, queue, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE));
   TEST_CHECK(lr_d3d12_device() == device && lr_d3d12_device_queue() == queue);
   TEST_CHECK(lr_d3d12_device_shared());
   TEST_CHECK(lists_make(&l, device, queue));
   {
      /* where the frontend reads a frame back: rows of up to 128 pixels, 256 bytes apart... 512 */
      D3D12_HEAP_PROPERTIES heap;
      D3D12_RESOURCE_DESC desc;
      memset(&heap, 0, sizeof(heap));
      heap.Type = D3D12_HEAP_TYPE_READBACK;
      memset(&desc, 0, sizeof(desc));
      desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
      desc.Width            = 512 * 48;
      desc.Height           = 1;
      desc.DepthOrArraySize = 1;
      desc.MipLevels        = 1;
      desc.SampleDesc.Count = 1;
      desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
      TEST_CHECK(SUCCEEDED(ID3D12Device_CreateCommittedResource(device, &heap, D3D12_HEAP_FLAG_NONE, &desc,
                  D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource, (void**)&buffer)));
   }
   if (!buffer)
      return 1;

   thread = CreateThread(NULL, 0, renderer, NULL, 0, NULL);
   while (finished < 2)
   {
      D3D12_TEXTURE_COPY_LOCATION dst, src;
      D3D12_RANGE none;
      ID3D12Resource *texture;
      uint8_t *map = NULL;
      int width = 0, height = 0, slot;

      if (retro_atomic_load_acquire_int(&s_done))
         finished++;

      slot = lr_d3d11_frames_take(&width, &height);
      if (slot == -1)
      {
         SwitchToThread();
         continue;
      }
      texture = lr_d3d12_device_slot_texture(slot);
      TEST_CHECK(slot >= 0 && texture && height == 48 && width <= 128);
      if (!texture)
         break;

      /* The frontend's read of it: on its queue, after the fence it was
       * given has the value it was given */
      ID3D12CommandQueue_Wait(queue, lr_d3d12_device_drawn_fence(), lr_d3d12_device_drawn_value());
      memset(&dst, 0, sizeof(dst));
      memset(&src, 0, sizeof(src));
      src.pResource = texture;
      src.Type      = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      dst.pResource = buffer;
      dst.Type      = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      dst.PlacedFootprint.Footprint.Format   = LR_D3D12_FRAME_FORMAT;
      dst.PlacedFootprint.Footprint.Width    = (UINT)width;
      dst.PlacedFootprint.Footprint.Height   = (UINT)height;
      dst.PlacedFootprint.Footprint.Depth    = 1;
      dst.PlacedFootprint.Footprint.RowPitch = 512;
      transition(l.list, texture, lr_d3d12_device_frame_state(), D3D12_RESOURCE_STATE_COPY_SOURCE);
      ID3D12GraphicsCommandList_CopyTextureRegion(l.list, &dst, 0, 0, 0, &src, NULL);
      transition(l.list, texture, D3D12_RESOURCE_STATE_COPY_SOURCE, lr_d3d12_device_frame_state());
      lists_run(&l, 1);
      lists_again(&l);

      if (SUCCEEDED(ID3D12Resource_Map(buffer, 0, NULL, (void**)&map)) && map)
      {
         int frame = map[0] | (map[1] << 8);
         int x, y, whole = 1;
         for (y = 0; y < height; y++)
            for (x = 0; x < width; x++)
               whole &= !memcmp(map + (size_t)y * 512 + x * 4, map, 4);
         TEST_CHECK(whole);
         TEST_CHECK(map[2] == 0);
         /* 16 bits of it: newer than the last */
         TEST_CHECK(frame > last);
         /* at the size it was drawn */
         TEST_CHECK(width == 64 + ((frame / 499) % 3) * 32);
         last = frame;
         shown++;
         none.Begin = none.End = 0;
         ID3D12Resource_Unmap(buffer, 0, &none);
      }
      else
         TEST_CHECK(!"the buffer maps");
   }
   WaitForSingleObject(thread, INFINITE);
   CloseHandle(thread);

   TEST_CHECK(last == FRAMES);
   TEST_CHECK(shown >= 10);

   /* the frontend takes its context away: frames are read back from here on */
   lr_d3d12_device_front_lost();
   TEST_CHECK(!lr_d3d12_device_shared() && lr_d3d12_device() == device);

   /* and is there again with another queue, twice before the renderer comes to
    * its next frame: what runs on that is after all that ran on the first */
   {
      ID3D12CommandQueue *again[2];
      ID3D12Fence *first = NULL, *then = NULL;
      int i;
      TEST_CHECK(SUCCEEDED(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void**)&first)));
      TEST_CHECK(SUCCEEDED(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void**)&then)));
      for (i = 0; i < 2; i++)
      {
         TEST_CHECK(SUCCEEDED(ID3D12Device_CreateCommandQueue(device, &queue_desc, &IID_ID3D12CommandQueue, (void**)&again[i])));
         TEST_CHECK(lr_d3d12_device_front_again(device, again[i], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE));
      }
      TEST_CHECK(lr_d3d12_device_shared());
      ID3D12CommandQueue_Wait(queue, first, 1);
      TEST_CHECK(lr_d3d12_device_queue() == again[1] && lr_d3d12_device_queue() == again[1]);
      ID3D12CommandQueue_Signal(again[1], then, 1);
      for (i = 0; i < 1000; i++)
         SwitchToThread();
      TEST_CHECK(ID3D12Fence_GetCompletedValue(then) == 0);
      ID3D12Fence_Signal(first, 1);
      ID3D12Fence_SetEventOnCompletion(then, 1, l.event);
      TEST_CHECK(WaitForSingleObject(l.event, 10000) == WAIT_OBJECT_0);
      for (i = 0; i < 2; i++)
      {
         /* nobody has the one that was never drawn on */
         ID3D12CommandQueue_AddRef(again[i]);
         TEST_CHECK((ID3D12CommandQueue_Release(again[i]) == 1) == (i == 0));
         ID3D12CommandQueue_Release(again[i]);
      }
      ID3D12Fence_Release(first);
      ID3D12Fence_Release(then);
   }

   printf("test_d3d12_device: %d frames shown of %d drawn on the one queue, each whole and newer, the order kept by fences: %s\n",
         shown, FRAMES, test_failures ? "FAIL" : "ok");

   lists_free(&l);
   ID3D12Resource_Release(buffer);
   lr_d3d12_device_close();
   TEST_CHECK(!lr_d3d12_device());
   ID3D12CommandQueue_Release(queue);
   ID3D12Device_Release(device);
   return test_failures ? 1 : 0;
}
