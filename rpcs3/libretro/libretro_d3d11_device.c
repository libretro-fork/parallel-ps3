/* The Direct3D 11 renderer's own device and its frames' textures and fences:
 * see libretro_d3d11_device.h. Windows only. C89. */

#ifdef _WIN32

/* The interface identifiers used here are defined here: no import library
 * for them is needed */
#define INITGUID
#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d11_4.h>
#include <dxgi.h>

#include <string.h>

#include <dynamic/dylib.h>

#include <retro_atomic.h>

#include "libretro_d3d11_device.h"
#include "libretro_d3d11_frames.h"
#include "libretro_sw_frames.h"

typedef HRESULT (WINAPI *lr_d3d11_create_device_t)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
      const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

struct lr_d3d11_slot
{
   /* The renderer's device's */
   ID3D11Texture2D        *draw_texture;
   ID3D11RenderTargetView *draw_target;
   /* The texture's name between the two devices: the texture's own, not to
    * be closed */
   HANDLE                  shared;
   /* The frontend's device's */
   ID3D11Texture2D          *show_texture;
   ID3D11ShaderResourceView *show_view;
};

static struct
{
   dylib_t               library;
   ID3D11Device         *own_device;
   ID3D11DeviceContext  *own_context;
   ID3D11DeviceContext1 *own_context1;
   ID3D11DeviceContext4 *own_context4;
   D3D_FEATURE_LEVEL     own_level;
   ID3D11Device         *front_device;
   ID3D11DeviceContext4 *front_context4;
   /* Each fence as each device has it open; all four or none */
   ID3D11Fence          *drawn_own;
   ID3D11Fence          *drawn_front;
   ID3D11Fence          *shown_own;
   ID3D11Fence          *shown_front;
   struct lr_d3d11_slot  slots[LR_D3D11_FRAMES_SLOTS];
   /* Nonzero while frames go to the frontend in shared textures; read by
    * the renderer's thread at every frame */
   retro_atomic_int_t    shared;
   /* Whether they did at first: the frames' ops are set, and may again */
   bool                  began_shared;
   /* Read back: the frame, and the copy of it the CPU can read */
   ID3D11Texture2D        *readback_texture;
   ID3D11RenderTargetView *readback_target;
   ID3D11Texture2D        *readback_staging;
   int                     readback_width;
   int                     readback_height;
} lr_d3d11;

#define LR_D3D11_RELEASE(type, p) do { if (p) { type##_Release(p); (p) = NULL; } } while (0)

static bool lr_d3d11_make_shared(int width, int height, ID3D11Texture2D **texture, HANDLE *shared)
{
   D3D11_TEXTURE2D_DESC desc;
   IDXGIResource *resource = NULL;

   memset(&desc, 0, sizeof(desc));
   desc.Width            = (UINT)width;
   desc.Height           = (UINT)height;
   desc.MipLevels        = 1;
   desc.ArraySize        = 1;
   /* the format the renderer's colour buffers have: Direct3D copies between
    * two textures only when their formats are of one family */
   desc.Format           = DXGI_FORMAT_B8G8R8A8_UNORM;
   desc.SampleDesc.Count = 1;
   desc.Usage            = D3D11_USAGE_DEFAULT;
   desc.BindFlags        = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
   desc.MiscFlags        = D3D11_RESOURCE_MISC_SHARED;

   *texture = NULL;
   *shared  = NULL;
   if (FAILED(ID3D11Device_CreateTexture2D(lr_d3d11.own_device, &desc, NULL, texture)))
      return false;
   if (     FAILED(ID3D11Texture2D_QueryInterface(*texture, &IID_IDXGIResource, (void**)&resource))
         || FAILED(IDXGIResource_GetSharedHandle(resource, shared))
         || !*shared)
   {
      LR_D3D11_RELEASE(IDXGIResource, resource);
      LR_D3D11_RELEASE(ID3D11Texture2D, *texture);
      *shared = NULL;
      return false;
   }
   IDXGIResource_Release(resource);
   return true;
}

static bool lr_d3d11_open_shared(HANDLE shared, ID3D11Texture2D **texture)
{
   *texture = NULL;
   return SUCCEEDED(ID3D11Device_OpenSharedResource(lr_d3d11.front_device, shared,
            &IID_ID3D11Texture2D, (void**)texture)) && *texture;
}

/* --- the frames' ops --------------------------------------------------- */

static bool lr_d3d11_op_draw_make(void *ud, unsigned slot, int width, int height)
{
   struct lr_d3d11_slot *s = &lr_d3d11.slots[slot];
   (void)ud;

   /* What the frontend's device has open of the old one stays its own until
    * retro_run opens the new one */
   LR_D3D11_RELEASE(ID3D11RenderTargetView, s->draw_target);
   LR_D3D11_RELEASE(ID3D11Texture2D, s->draw_texture);
   s->shared = NULL;

   if (!lr_d3d11_make_shared(width, height, &s->draw_texture, &s->shared))
      return false;
   if (FAILED(ID3D11Device_CreateRenderTargetView(lr_d3d11.own_device,
               (ID3D11Resource*)s->draw_texture, NULL, &s->draw_target)))
   {
      LR_D3D11_RELEASE(ID3D11Texture2D, s->draw_texture);
      s->shared = NULL;
      return false;
   }
   return true;
}

static void lr_d3d11_op_draw_signal(void *ud, uint64_t value)
{
   (void)ud;
   if (lr_d3d11.drawn_own)
      ID3D11DeviceContext4_Signal(lr_d3d11.own_context4, lr_d3d11.drawn_own, value);
   /* What was drawn, and the signal after it, on their way to the GPU: the
    * frontend's context may be told to wait for them next */
   ID3D11DeviceContext_Flush(lr_d3d11.own_context);
}

static void lr_d3d11_op_draw_wait(void *ud, uint64_t value)
{
   (void)ud;
   if (lr_d3d11.shown_own)
      ID3D11DeviceContext4_Wait(lr_d3d11.own_context4, lr_d3d11.shown_own, value);
}

static bool lr_d3d11_op_draw_past(void *ud, uint64_t value)
{
   (void)ud;
   return !lr_d3d11.shown_own || ID3D11Fence_GetCompletedValue(lr_d3d11.shown_own) >= value;
}

static bool lr_d3d11_op_show_open(void *ud, unsigned slot)
{
   struct lr_d3d11_slot *s = &lr_d3d11.slots[slot];
   (void)ud;
   LR_D3D11_RELEASE(ID3D11ShaderResourceView, s->show_view);
   LR_D3D11_RELEASE(ID3D11Texture2D, s->show_texture);
   if (!s->shared || !lr_d3d11_open_shared(s->shared, &s->show_texture))
      return false;
   /* For a frontend that takes a frame as a view bound to its context */
   if (FAILED(ID3D11Device_CreateShaderResourceView(lr_d3d11.front_device,
               (ID3D11Resource*)s->show_texture, NULL, &s->show_view)))
      s->show_view = NULL;
   return true;
}

static void lr_d3d11_op_show_wait(void *ud, uint64_t value)
{
   (void)ud;
   if (lr_d3d11.drawn_front)
      ID3D11DeviceContext4_Wait(lr_d3d11.front_context4, lr_d3d11.drawn_front, value);
}

static void lr_d3d11_op_show_signal(void *ud, uint64_t value)
{
   (void)ud;
   if (lr_d3d11.shown_front)
      ID3D11DeviceContext4_Signal(lr_d3d11.front_context4, lr_d3d11.shown_front, value);
}

/* --- the device --------------------------------------------------------- */

/* One fence, open on both devices */
static bool lr_d3d11_make_fence(ID3D11Device5 *own, ID3D11Device5 *front, ID3D11Fence **on_own, ID3D11Fence **on_front)
{
   HANDLE shared = NULL;
   bool ok;

   *on_own   = NULL;
   *on_front = NULL;
   if (FAILED(ID3D11Device5_CreateFence(own, 0, D3D11_FENCE_FLAG_SHARED, &IID_ID3D11Fence, (void**)on_own)) || !*on_own)
      return false;
   ok =     SUCCEEDED(ID3D11Fence_CreateSharedHandle(*on_own, NULL, GENERIC_ALL, NULL, &shared))
         && shared
         && SUCCEEDED(ID3D11Device5_OpenSharedFence(front, shared, &IID_ID3D11Fence, (void**)on_front))
         && *on_front;
   if (shared)
      CloseHandle(shared);
   if (!ok)
   {
      LR_D3D11_RELEASE(ID3D11Fence, *on_front);
      LR_D3D11_RELEASE(ID3D11Fence, *on_own);
   }
   return ok;
}

static void lr_d3d11_make_fences(ID3D11DeviceContext *frontend_context)
{
   ID3D11Device5 *own   = NULL;
   ID3D11Device5 *front = NULL;

   if (     SUCCEEDED(ID3D11Device_QueryInterface(lr_d3d11.own_device, &IID_ID3D11Device5, (void**)&own))
         && SUCCEEDED(ID3D11Device_QueryInterface(lr_d3d11.front_device, &IID_ID3D11Device5, (void**)&front))
         && SUCCEEDED(ID3D11DeviceContext_QueryInterface(lr_d3d11.own_context, &IID_ID3D11DeviceContext4, (void**)&lr_d3d11.own_context4))
         && SUCCEEDED(ID3D11DeviceContext_QueryInterface(frontend_context, &IID_ID3D11DeviceContext4, (void**)&lr_d3d11.front_context4))
         && lr_d3d11_make_fence(own, front, &lr_d3d11.drawn_own, &lr_d3d11.drawn_front)
         && lr_d3d11_make_fence(own, front, &lr_d3d11.shown_own, &lr_d3d11.shown_front))
   {
      /* all four */
   }
   else
   {
      LR_D3D11_RELEASE(ID3D11Fence, lr_d3d11.drawn_front);
      LR_D3D11_RELEASE(ID3D11Fence, lr_d3d11.drawn_own);
      LR_D3D11_RELEASE(ID3D11Fence, lr_d3d11.shown_front);
      LR_D3D11_RELEASE(ID3D11Fence, lr_d3d11.shown_own);
      LR_D3D11_RELEASE(ID3D11DeviceContext4, lr_d3d11.front_context4);
      LR_D3D11_RELEASE(ID3D11DeviceContext4, lr_d3d11.own_context4);
   }
   LR_D3D11_RELEASE(ID3D11Device5, front);
   LR_D3D11_RELEASE(ID3D11Device5, own);
}

bool lr_d3d11_device_open(ID3D11Device *frontend_device, ID3D11DeviceContext *frontend_context)
{
   static const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
   static const struct lr_d3d11_frames_ops ops = {
      lr_d3d11_op_draw_make, lr_d3d11_op_draw_signal, lr_d3d11_op_draw_wait, lr_d3d11_op_draw_past,
      lr_d3d11_op_show_open, lr_d3d11_op_show_wait, lr_d3d11_op_show_signal
   };
   lr_d3d11_create_device_t create;
   IDXGIDevice  *dxgi_device = NULL;
   IDXGIAdapter *adapter     = NULL;
   ID3D11Texture2D *probe_own = NULL, *probe_front = NULL;
   HANDLE probe_shared = NULL;
   HRESULT hr;

   lr_d3d11_device_close();
   if (!frontend_device || !frontend_context)
      return false;

   lr_d3d11.library = dylib_load("d3d11.dll");
   create = lr_d3d11.library ? (lr_d3d11_create_device_t)dylib_proc(lr_d3d11.library, "D3D11CreateDevice") : NULL;
   if (!create)
      goto fail;

   /* The adapter the frontend's device is on */
   if (     FAILED(ID3D11Device_QueryInterface(frontend_device, &IID_IDXGIDevice, (void**)&dxgi_device))
         || FAILED(IDXGIDevice_GetAdapter(dxgi_device, &adapter)))
      goto fail;

   hr = create(adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0, levels, 2, D3D11_SDK_VERSION,
         &lr_d3d11.own_device, &lr_d3d11.own_level, &lr_d3d11.own_context);
   if (hr == E_INVALIDARG)
   {
      /* A runtime that does not know 11.1 refuses the list with it in */
      hr = create(adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0, levels + 1, 1, D3D11_SDK_VERSION,
            &lr_d3d11.own_device, &lr_d3d11.own_level, &lr_d3d11.own_context);
   }
   if (FAILED(hr) || !lr_d3d11.own_device || !lr_d3d11.own_context)
      goto fail;

   lr_d3d11.front_device = frontend_device;
   ID3D11Device_AddRef(frontend_device);

   /* A texture made on the one device opens on the other, or there is no
    * way for a frame to the frontend */
   if (     !lr_d3d11_make_shared(1, 1, &probe_own, &probe_shared)
         || !lr_d3d11_open_shared(probe_shared, &probe_front))
      goto fail;
   LR_D3D11_RELEASE(ID3D11Texture2D, probe_front);
   LR_D3D11_RELEASE(ID3D11Texture2D, probe_own);

   if (FAILED(ID3D11DeviceContext_QueryInterface(lr_d3d11.own_context, &IID_ID3D11DeviceContext1, (void**)&lr_d3d11.own_context1)))
      lr_d3d11.own_context1 = NULL;

   lr_d3d11_make_fences(frontend_context);

   LR_D3D11_RELEASE(IDXGIAdapter, adapter);
   LR_D3D11_RELEASE(IDXGIDevice, dxgi_device);
   lr_d3d11_frames_set_ops(&ops, NULL);
   lr_d3d11.began_shared = true;
   retro_atomic_store_release_int(&lr_d3d11.shared, 1);
   return true;

fail:
   LR_D3D11_RELEASE(ID3D11Texture2D, probe_front);
   LR_D3D11_RELEASE(ID3D11Texture2D, probe_own);
   LR_D3D11_RELEASE(IDXGIAdapter, adapter);
   LR_D3D11_RELEASE(IDXGIDevice, dxgi_device);
   lr_d3d11_device_close();
   return false;
}

bool lr_d3d11_device_open_alone(void)
{
   static const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
   lr_d3d11_create_device_t create;
   HRESULT hr;

   lr_d3d11_device_close();
   lr_d3d11.library = dylib_load("d3d11.dll");
   create = lr_d3d11.library ? (lr_d3d11_create_device_t)dylib_proc(lr_d3d11.library, "D3D11CreateDevice") : NULL;
   if (!create)
   {
      lr_d3d11_device_close();
      return false;
   }

   hr = create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, levels, 2, D3D11_SDK_VERSION,
         &lr_d3d11.own_device, &lr_d3d11.own_level, &lr_d3d11.own_context);
   if (hr == E_INVALIDARG)
      hr = create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, levels + 1, 1, D3D11_SDK_VERSION,
            &lr_d3d11.own_device, &lr_d3d11.own_level, &lr_d3d11.own_context);
   if (FAILED(hr) || !lr_d3d11.own_device || !lr_d3d11.own_context)
   {
      lr_d3d11_device_close();
      return false;
   }
   if (FAILED(ID3D11DeviceContext_QueryInterface(lr_d3d11.own_context, &IID_ID3D11DeviceContext1, (void**)&lr_d3d11.own_context1)))
      lr_d3d11.own_context1 = NULL;
   return true;
}

ID3D11RenderTargetView *lr_d3d11_device_readback_target(int width, int height)
{
   D3D11_TEXTURE2D_DESC desc;

   if (!lr_d3d11.own_device || width <= 0 || height <= 0)
      return NULL;
   if (lr_d3d11.readback_target && lr_d3d11.readback_width == width && lr_d3d11.readback_height == height)
      return lr_d3d11.readback_target;

   LR_D3D11_RELEASE(ID3D11RenderTargetView, lr_d3d11.readback_target);
   LR_D3D11_RELEASE(ID3D11Texture2D, lr_d3d11.readback_texture);
   LR_D3D11_RELEASE(ID3D11Texture2D, lr_d3d11.readback_staging);

   /* Blue first, as the frontend's 32-bit software frames are */
   memset(&desc, 0, sizeof(desc));
   desc.Width            = (UINT)width;
   desc.Height           = (UINT)height;
   desc.MipLevels        = 1;
   desc.ArraySize        = 1;
   desc.Format           = DXGI_FORMAT_B8G8R8A8_UNORM;
   desc.SampleDesc.Count = 1;
   desc.Usage            = D3D11_USAGE_DEFAULT;
   desc.BindFlags        = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
   if (     FAILED(ID3D11Device_CreateTexture2D(lr_d3d11.own_device, &desc, NULL, &lr_d3d11.readback_texture))
         || FAILED(ID3D11Device_CreateRenderTargetView(lr_d3d11.own_device,
               (ID3D11Resource*)lr_d3d11.readback_texture, NULL, &lr_d3d11.readback_target)))
      goto fail;
   desc.Usage          = D3D11_USAGE_STAGING;
   desc.BindFlags      = 0;
   desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
   if (FAILED(ID3D11Device_CreateTexture2D(lr_d3d11.own_device, &desc, NULL, &lr_d3d11.readback_staging)))
      goto fail;

   lr_d3d11.readback_width  = width;
   lr_d3d11.readback_height = height;
   return lr_d3d11.readback_target;

fail:
   LR_D3D11_RELEASE(ID3D11RenderTargetView, lr_d3d11.readback_target);
   LR_D3D11_RELEASE(ID3D11Texture2D, lr_d3d11.readback_texture);
   LR_D3D11_RELEASE(ID3D11Texture2D, lr_d3d11.readback_staging);
   return NULL;
}

void lr_d3d11_device_readback_publish(void)
{
   D3D11_MAPPED_SUBRESOURCE map;
   size_t pitch = (size_t)lr_d3d11.readback_width * 4;
   uint8_t *out;
   int y;

   if (!lr_d3d11.readback_staging)
      return;

   ID3D11DeviceContext_CopyResource(lr_d3d11.own_context, (ID3D11Resource*)lr_d3d11.readback_staging,
         (ID3D11Resource*)lr_d3d11.readback_texture);
   if (FAILED(ID3D11DeviceContext_Map(lr_d3d11.own_context, (ID3D11Resource*)lr_d3d11.readback_staging,
               0, D3D11_MAP_READ, 0, &map)))
      return;

   out = sw_frames_begin(pitch * (size_t)lr_d3d11.readback_height);
   if (out)
   {
      for (y = 0; y < lr_d3d11.readback_height; y++)
         memcpy(out + (size_t)y * pitch, (const uint8_t*)map.pData + (size_t)y * map.RowPitch, pitch);
      sw_frames_end((unsigned)lr_d3d11.readback_width, (unsigned)lr_d3d11.readback_height, pitch);
   }
   ID3D11DeviceContext_Unmap(lr_d3d11.own_context, (ID3D11Resource*)lr_d3d11.readback_staging, 0);
}

void lr_d3d11_device_close(void)
{
   unsigned i;

   LR_D3D11_RELEASE(ID3D11RenderTargetView, lr_d3d11.readback_target);
   LR_D3D11_RELEASE(ID3D11Texture2D, lr_d3d11.readback_texture);
   LR_D3D11_RELEASE(ID3D11Texture2D, lr_d3d11.readback_staging);
   lr_d3d11.readback_width = lr_d3d11.readback_height = 0;

   for (i = 0; i < LR_D3D11_FRAMES_SLOTS; i++)
   {
      struct lr_d3d11_slot *s = &lr_d3d11.slots[i];
      LR_D3D11_RELEASE(ID3D11ShaderResourceView, s->show_view);
      LR_D3D11_RELEASE(ID3D11Texture2D, s->show_texture);
      LR_D3D11_RELEASE(ID3D11RenderTargetView, s->draw_target);
      LR_D3D11_RELEASE(ID3D11Texture2D, s->draw_texture);
      s->shared = NULL;
   }
   lr_d3d11_frames_reset();
   retro_atomic_store_release_int(&lr_d3d11.shared, 0);

   LR_D3D11_RELEASE(ID3D11Fence, lr_d3d11.drawn_front);
   LR_D3D11_RELEASE(ID3D11Fence, lr_d3d11.drawn_own);
   LR_D3D11_RELEASE(ID3D11Fence, lr_d3d11.shown_front);
   LR_D3D11_RELEASE(ID3D11Fence, lr_d3d11.shown_own);
   LR_D3D11_RELEASE(ID3D11DeviceContext4, lr_d3d11.front_context4);
   LR_D3D11_RELEASE(ID3D11DeviceContext4, lr_d3d11.own_context4);
   LR_D3D11_RELEASE(ID3D11DeviceContext1, lr_d3d11.own_context1);
   LR_D3D11_RELEASE(ID3D11Device, lr_d3d11.front_device);
   if (lr_d3d11.own_context)
   {
      ID3D11DeviceContext_ClearState(lr_d3d11.own_context);
      ID3D11DeviceContext_Flush(lr_d3d11.own_context);
   }
   LR_D3D11_RELEASE(ID3D11DeviceContext, lr_d3d11.own_context);
   LR_D3D11_RELEASE(ID3D11Device, lr_d3d11.own_device);
   if (lr_d3d11.library)
   {
      dylib_close(lr_d3d11.library);
      lr_d3d11.library = NULL;
   }
}

ID3D11Device *lr_d3d11_device(void)                  { return lr_d3d11.own_device; }
ID3D11DeviceContext *lr_d3d11_device_context(void)   { return lr_d3d11.own_context; }
ID3D11DeviceContext1 *lr_d3d11_device_context1(void) { return lr_d3d11.own_context1; }
D3D_FEATURE_LEVEL lr_d3d11_device_level(void)        { return lr_d3d11.own_level; }
bool lr_d3d11_device_fenced(void)                    { return lr_d3d11.drawn_own != NULL; }

ID3D11RenderTargetView *lr_d3d11_device_slot_target(int slot)
{
   return slot >= 0 && slot < LR_D3D11_FRAMES_SLOTS ? lr_d3d11.slots[slot].draw_target : NULL;
}

ID3D11Texture2D *lr_d3d11_device_slot_texture(int slot)
{
   return slot >= 0 && slot < LR_D3D11_FRAMES_SLOTS ? lr_d3d11.slots[slot].show_texture : NULL;
}

ID3D11ShaderResourceView *lr_d3d11_device_slot_view(int slot)
{
   return slot >= 0 && slot < LR_D3D11_FRAMES_SLOTS ? lr_d3d11.slots[slot].show_view : NULL;
}

ID3D11Texture2D *lr_d3d11_device_slot_draw_texture(int slot)
{
   return slot >= 0 && slot < LR_D3D11_FRAMES_SLOTS ? lr_d3d11.slots[slot].draw_texture : NULL;
}

bool lr_d3d11_device_shared(void)
{
   return retro_atomic_load_acquire_int(&lr_d3d11.shared) != 0;
}

void lr_d3d11_device_front_lost(void)
{
   unsigned i;

   /* The renderer's thread goes on, on its own device: from its next frame
    * it reads them back */
   retro_atomic_store_release_int(&lr_d3d11.shared, 0);

   for (i = 0; i < LR_D3D11_FRAMES_SLOTS; i++)
   {
      struct lr_d3d11_slot *s = &lr_d3d11.slots[i];
      LR_D3D11_RELEASE(ID3D11ShaderResourceView, s->show_view);
      LR_D3D11_RELEASE(ID3D11Texture2D, s->show_texture);
   }
   LR_D3D11_RELEASE(ID3D11Fence, lr_d3d11.drawn_front);
   LR_D3D11_RELEASE(ID3D11Fence, lr_d3d11.shown_front);
   LR_D3D11_RELEASE(ID3D11DeviceContext4, lr_d3d11.front_context4);
   LR_D3D11_RELEASE(ID3D11Device, lr_d3d11.front_device);
}

/* The renderer's fence, as the frontend's new device has it open */
static bool lr_d3d11_open_fence(ID3D11Device5 *front, ID3D11Fence *own, ID3D11Fence **front_fence)
{
   HANDLE shared = NULL;
   bool opened   = SUCCEEDED(ID3D11Fence_CreateSharedHandle(own, NULL, GENERIC_ALL, NULL, &shared))
      && SUCCEEDED(ID3D11Device5_OpenSharedFence(front, shared, &IID_ID3D11Fence, (void**)front_fence));
   if (shared)
      CloseHandle(shared);
   return opened && *front_fence;
}

bool lr_d3d11_device_front_again(ID3D11Device *frontend_device, ID3D11DeviceContext *frontend_context)
{
   ID3D11Texture2D *probe_own = NULL, *probe_front = NULL;
   ID3D11Device5 *front       = NULL;
   HANDLE probe_shared        = NULL;
   bool again;

   /* (a renderer that began on a device of its own alone shares nothing) */
   if (!lr_d3d11.own_device || !lr_d3d11.began_shared || !frontend_device || !frontend_context)
      return false;

   lr_d3d11_device_front_lost();
   lr_d3d11.front_device = frontend_device;
   ID3D11Device_AddRef(frontend_device);

   again = lr_d3d11_make_shared(1, 1, &probe_own, &probe_shared)
      && lr_d3d11_open_shared(probe_shared, &probe_front);
   LR_D3D11_RELEASE(ID3D11Texture2D, probe_front);
   LR_D3D11_RELEASE(ID3D11Texture2D, probe_own);

   /* Fences where the renderer has them: its context waits for the
    * frontend's, and would wait for ever */
   if (again && lr_d3d11.drawn_own)
   {
      again = SUCCEEDED(ID3D11Device_QueryInterface(frontend_device, &IID_ID3D11Device5, (void**)&front))
         && SUCCEEDED(ID3D11DeviceContext_QueryInterface(frontend_context, &IID_ID3D11DeviceContext4, (void**)&lr_d3d11.front_context4))
         && lr_d3d11_open_fence(front, lr_d3d11.drawn_own, &lr_d3d11.drawn_front)
         && lr_d3d11_open_fence(front, lr_d3d11.shown_own, &lr_d3d11.shown_front);
      LR_D3D11_RELEASE(ID3D11Device5, front);
   }

   if (!again)
   {
      lr_d3d11_device_front_lost();
      return false;
   }

   lr_d3d11_frames_show_again();
   retro_atomic_store_release_int(&lr_d3d11.shared, 1);
   return true;
}

#endif /* _WIN32 */
