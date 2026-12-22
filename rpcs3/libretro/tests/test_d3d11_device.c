/* The Direct3D 11 renderer's own device and its frames to the frontend
 * (libretro/libretro_d3d11_device.c, libretro_d3d11_frames.c) on a Direct3D
 * 11 driver: a device standing for the frontend's, the renderer's made
 * beside it on the same adapter, each used from its own thread.
 *
 * The renderer draws each frame in two steps - all of it in a colour no
 * frame has, then all of it in the frame's own colour - and the frontend's
 * thread copies every frame it takes out of the texture it was handed and
 * reads it back:
 *
 * - every frame shown is whole and the frame's own colour: none half drawn,
 *   none drawn over by the next;
 * - every frame shown is newer than the last, at the size it was drawn (the
 *   size changes now and then);
 * - neither thread waits for the other.
 *
 * Windows only (built and run there, or under wine). Where a texture of one
 * device cannot be opened on another - wine without shared resources - it
 * says so and passes: there is then no Direct3D 11 renderer to test.
 *
 * Usage: test_d3d11_device.exe */

#define COBJMACROS
#include <windows.h>
#include <d3d11.h>

#include <retro_atomic.h>

#include "../libretro_d3d11_device.h"
#include "../libretro_d3d11_frames.h"
#include "../libretro_sw_frames.h"
#include "test_common.h"

#define FRAMES 3000

static retro_atomic_int_t s_done;

static DWORD WINAPI renderer(LPVOID arg)
{
   ID3D11DeviceContext *context = lr_d3d11_device_context();
   int frame;
   (void)arg;

   for (frame = 1; frame <= FRAMES; frame++)
   {
      static const FLOAT unfinished[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
      FLOAT colour[4];
      int width = 64 + ((frame / 499) % 3) * 32;
      int slot  = lr_d3d11_frames_draw_slot(width, 48);
      ID3D11RenderTargetView *target = lr_d3d11_device_slot_target(slot);

      TEST_CHECK(slot >= 0 && target);
      if (!target)
         break;

      /* the frame's number in blue and green - the texture's first two
       * bytes - red 0: never the unfinished white */
      colour[2] = (FLOAT)(frame & 255) / 255.0f;
      colour[1] = (FLOAT)((frame >> 8) & 255) / 255.0f;
      colour[0] = 0.0f;
      colour[3] = 1.0f;
      ID3D11DeviceContext_ClearRenderTargetView(context, target, unfinished);
      ID3D11DeviceContext_ClearRenderTargetView(context, target, colour);
      lr_d3d11_frames_publish();
   }
   retro_atomic_store_release_int(&s_done, 1);
   return 0;
}

/* The device by itself, its frames read back: a frame cleared to a colour
 * comes out of the software frames as that colour, blue first, at the size
 * it was drawn, and again at another size */
static int alone(void)
{
   static const FLOAT colour[4] = { 0.2f, 0.4f, 0.6f, 1.0f };
   int size, frames = 0;

   if (!lr_d3d11_device_open_alone())
   {
      printf("test_d3d11_device: no Direct3D 11 device here: skipped\n");
      return 0;
   }
   TEST_CHECK(lr_d3d11_device() && lr_d3d11_device_context());
   TEST_CHECK(lr_d3d11_device_level() >= D3D_FEATURE_LEVEL_11_0);

   for (size = 0; size < 3; size++)
   {
      int width = size == 1 ? 96 : 64, height = size == 1 ? 40 : 48;
      ID3D11RenderTargetView *target = lr_d3d11_device_readback_target(width, height);
      const void *data = NULL;
      unsigned got_width = 0, got_height = 0;
      size_t pitch = 0;

      TEST_CHECK(target != NULL);
      if (!target)
         break;
      /* the same size again is the same target */
      TEST_CHECK(lr_d3d11_device_readback_target(width, height) == target);
      ID3D11DeviceContext_ClearRenderTargetView(lr_d3d11_device_context(), target, colour);
      lr_d3d11_device_readback_publish();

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
   lr_d3d11_device_close();
   sw_frames_free();
   TEST_CHECK(!lr_d3d11_device());
   printf("test_d3d11_device: the device by itself: %d frames read back whole, in the colour they were cleared to\n", frames);
   return frames;
}

int main(void)
{
   static const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
   ID3D11Device *device = NULL;
   ID3D11DeviceContext *context = NULL;
   ID3D11Texture2D *staging = NULL;
   int staging_width = 0;
   HANDLE thread;
   int last = 0, shown = 0, finished = 0;

   if (alone() != 3 && test_failures)
      return 1;

   if (FAILED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1,
               D3D11_SDK_VERSION, &device, NULL, &context)))
   {
      printf("test_d3d11_device: no Direct3D 11 device here: skipped\n");
      return 0;
   }

   if (!lr_d3d11_device_open(device, context))
   {
      printf("test_d3d11_device: a second device beside the first, or a texture open on both, cannot be had here: skipped\n");
      ID3D11DeviceContext_Release(context);
      ID3D11Device_Release(device);
      return test_failures ? 1 : 0;
   }
   TEST_CHECK(lr_d3d11_device() && lr_d3d11_device() != device);

   thread = CreateThread(NULL, 0, renderer, NULL, 0, NULL);
   while (finished < 2)
   {
      D3D11_MAPPED_SUBRESOURCE map;
      ID3D11Texture2D *texture;
      int width = 0, height = 0, slot;

      if (retro_atomic_load_acquire_int(&s_done))
         finished++;

      slot = lr_d3d11_frames_take(&width, &height);
      if (slot == -1)
      {
         SwitchToThread();
         continue;
      }
      texture = lr_d3d11_device_slot_texture(slot);
      TEST_CHECK(slot >= 0 && texture);
      if (!texture)
         break;

      if (!staging || staging_width != width)
      {
         D3D11_TEXTURE2D_DESC desc;
         if (staging)
            ID3D11Texture2D_Release(staging);
         ID3D11Texture2D_GetDesc(texture, &desc);
         TEST_CHECK((int)desc.Width == width && (int)desc.Height == height);
         desc.Usage          = D3D11_USAGE_STAGING;
         desc.BindFlags      = 0;
         desc.MiscFlags      = 0;
         desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
         staging             = NULL;
         TEST_CHECK(SUCCEEDED(ID3D11Device_CreateTexture2D(device, &desc, NULL, &staging)));
         staging_width       = width;
         if (!staging)
            break;
      }

      /* The frontend's read of it: after the wait the hand-over put in its
       * context */
      ID3D11DeviceContext_CopyResource(context, (ID3D11Resource*)staging, (ID3D11Resource*)texture);
      if (SUCCEEDED(ID3D11DeviceContext_Map(context, (ID3D11Resource*)staging, 0, D3D11_MAP_READ, 0, &map)))
      {
         const uint8_t *first = (const uint8_t*)map.pData;
         int frame = first[0] | (first[1] << 8);
         int x, y, whole = 1;
         for (y = 0; y < height; y++)
         {
            const uint8_t *row = first + (size_t)y * map.RowPitch;
            for (x = 0; x < width; x++)
               whole &= !memcmp(row + x * 4, first, 4);
         }
         TEST_CHECK(whole);
         TEST_CHECK(first[2] == 0);
         /* 16 bits of it: newer than the last */
         TEST_CHECK(frame > last);
         last = frame;
         shown++;
         ID3D11DeviceContext_Unmap(context, (ID3D11Resource*)staging, 0);
      }
      else
         TEST_CHECK(!"the staging texture maps");
   }
   WaitForSingleObject(thread, INFINITE);
   CloseHandle(thread);

   TEST_CHECK(last == FRAMES);
   TEST_CHECK(shown >= 10);

   printf("test_d3d11_device: %d frames shown of %d drawn on a second device, each whole and newer; the order kept by %s: %s\n",
         shown, FRAMES, lr_d3d11_device_fenced() ? "fences" : "flushes", test_failures ? "FAIL" : "ok");

   if (staging)
      ID3D11Texture2D_Release(staging);
   lr_d3d11_device_close();
   TEST_CHECK(!lr_d3d11_device());
   ID3D11DeviceContext_Release(context);
   ID3D11Device_Release(device);
   return test_failures ? 1 : 0;
}
