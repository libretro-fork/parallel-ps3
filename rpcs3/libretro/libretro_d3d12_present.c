/* The Direct3D 12 renderer's frames given to the frontend: see
 * libretro_d3d12_present.h. Windows only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>

#include <string.h>

#include <libretro.h>
#include <libretro_d3d12.h>

#include "libretro_d3d12_present.h"
#include "libretro_upscaler.h"
#include "libretro_d3d12_device.h"
#include "libretro_d3d11_frames.h"

static struct retro_hw_render_callback lr_d3d12_present_hw;
static struct retro_hw_render_context_negotiation_interface_d3d12 lr_d3d12_present_negotiation;

/* The frontend's interface, from context_reset to context_destroy */
static const struct retro_hw_render_interface_d3d12 *lr_d3d12_present_iface;
/* Version 2: a frame is given with its fence, a holder for each sync index */
static bool lr_d3d12_present_v2;
/* the last holder is of more than one of the frontend's indices */
static bool lr_d3d12_present_shares;
/* Which holder a sync index is: how many indices the frontend has below it */
static unsigned char lr_d3d12_present_holder[32];

bool lr_d3d12_present_request(retro_environment_t environ_cb,
      retro_hw_context_reset_t context_reset, retro_hw_context_reset_t context_destroy)
{
   struct retro_hw_render_context_negotiation_interface probe;

   memset(&lr_d3d12_present_hw, 0, sizeof(lr_d3d12_present_hw));
   lr_d3d12_present_hw.context_type    = RETRO_HW_CONTEXT_D3D12;
   lr_d3d12_present_hw.version_major   = 12;
   lr_d3d12_present_hw.version_minor   = 0;
   lr_d3d12_present_hw.context_reset   = context_reset;
   lr_d3d12_present_hw.context_destroy = context_destroy;
   /* the device is kept over a rebuild of the frontend's video driver */
   lr_d3d12_present_hw.cache_context   = true;
   if (!environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER, &lr_d3d12_present_hw))
      return false;

   /* Version 2 of the interface, where the frontend has it */
   memset(&probe, 0, sizeof(probe));
   probe.interface_type    = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D12;
   probe.interface_version = 0;
   if (     environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_SUPPORT, &probe)
         && probe.interface_version >= 1)
   {
      lr_d3d12_present_negotiation.interface_type               = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D12;
      lr_d3d12_present_negotiation.interface_version            = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D12_VERSION;
      lr_d3d12_present_negotiation.max_render_interface_version = RETRO_HW_RENDER_INTERFACE_D3D12_VERSION_2;
      environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE, &lr_d3d12_present_negotiation);
   }

   lr_d3d12_present_iface = NULL;
   lr_d3d12_present_v2    = false;
   return true;
}

int lr_d3d12_present_reset(retro_environment_t environ_cb)
{
   const struct retro_hw_render_interface_d3d12 *iface = NULL;
   unsigned i, holders = 0;

   lr_d3d12_present_iface = NULL;
   lr_d3d12_present_v2    = false;

   if (     !environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void*)&iface)
         || !iface
         || iface->interface_type != RETRO_HW_RENDER_INTERFACE_D3D12
         || !iface->device
         || !iface->queue
         || !iface->set_texture)
      iface = NULL;

   if (lr_d3d12_device())
   {
      /* The frontend's context again - it made its video driver anew, for
       * a full screen say - with the renderer running all the while */
      if (!iface || !lr_d3d12_device_front_again(iface->device, iface->queue, iface->required_state))
         return 0;
   }
   else if (!iface || !lr_d3d12_device_open(iface->device, iface->queue, iface->required_state))
      return lr_d3d12_device_open_alone() ? 0 : -1;

   lr_d3d12_present_iface = iface;
   lr_d3d12_present_v2    = iface->interface_version >= RETRO_HW_RENDER_INTERFACE_D3D12_VERSION_2
      && iface->get_sync_index && iface->get_sync_index_mask && iface->wait_sync_index
      && iface->set_texture_fenced;

   memset(lr_d3d12_present_holder, 0, sizeof(lr_d3d12_present_holder));
   if (lr_d3d12_present_v2)
   {
      unsigned mask = iface->get_sync_index_mask(iface->handle);
      for (i = 0; i < 32; i++)
      {
         if (mask & (1u << i))
         {
            /* more indices than there are holders: the last ones share
             * one, and may show a frame the renderer is drawing over */
            lr_d3d12_present_holder[i] = (unsigned char)(holders < LR_D3D11_FRAMES_HOLDERS
                  ? holders : LR_D3D11_FRAMES_HOLDERS - 1);
            holders++;
         }
      }
      lr_d3d12_present_shares = holders > LR_D3D11_FRAMES_HOLDERS;
   }
   return 1;
}

void lr_d3d12_present_destroy(void)
{
   if (lr_d3d12_present_iface)
      lr_d3d12_device_front_lost();
   lr_d3d12_present_iface = NULL;
   lr_d3d12_present_v2    = false;
}

void lr_d3d12_present_forget(void)
{
   lr_d3d12_present_iface = NULL;
   lr_d3d12_present_v2    = false;
}

bool lr_d3d12_present_frame(retro_video_refresh_t video_cb, unsigned *width, unsigned *height)
{
   const struct retro_hw_render_interface_d3d12 *iface = lr_d3d12_present_iface;
   unsigned holder = 0;
   bool fresh      = false;
   int w = 0, h = 0;
   int slot;

   if (!iface)
   {
      video_cb(NULL, *width, *height, 0);
      return false;
   }

   if (lr_d3d12_present_v2)
   {
      unsigned index = iface->get_sync_index(iface->handle);
      holder         = lr_d3d12_present_holder[index & 31];
      /* The frontend is done with what it was last given for this index:
       * that texture can go back to the renderer */
      iface->wait_sync_index(iface->handle);
      /* (on the GPU too, unless more than one index shares the holder) */
      if (holder < LR_D3D11_FRAMES_HOLDERS - 1 || !lr_d3d12_present_shares)
         lr_d3d11_frames_done(holder);
   }

   slot = lr_d3d11_frames_take_for(holder, &w, &h);
   if (slot >= 0)
   {
      ID3D12Resource *texture = lr_d3d12_device_slot_texture(slot);
      /* what a temporal upscaler takes beside the picture, before it: the
       * fence the picture is given with is the one they are finished by */
      lr_upscaler_present(slot);
      if (lr_d3d12_present_v2)
         iface->set_texture_fenced(iface->handle, texture, LR_D3D12_FRAME_FORMAT,
               lr_d3d12_device_drawn_fence(), lr_d3d12_device_drawn_value());
      else
      {
         /* the frontend copies the texture before video_refresh returns:
          * it has to be drawn by then */
         lr_d3d12_device_drawn_wait();
         iface->set_texture(iface->handle, texture, LR_D3D12_FRAME_FORMAT);
      }
      *width  = (unsigned)w;
      *height = (unsigned)h;
      fresh   = true;
   }

   video_cb(fresh ? RETRO_HW_FRAME_BUFFER_VALID : NULL, *width, *height, 0);
   return fresh;
}

#endif /* _WIN32 */
