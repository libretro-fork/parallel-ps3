/* The Direct3D 11 renderer's frames given to the frontend: see
 * libretro_d3d11_present.h. Windows only. C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d11.h>

#include <string.h>

#include <libretro.h>
#include <libretro_d3d11.h>

#include "libretro_d3d11_present.h"
#include "libretro_d3d11_device.h"
#include "libretro_d3d11_frames.h"

static struct retro_hw_render_callback lr_d3d11_present_hw;
static struct retro_hw_render_context_negotiation_interface_d3d11 lr_d3d11_present_negotiation;

/* The frontend's interface, from context_reset to context_destroy */
static const struct retro_hw_render_interface_d3d11 *lr_d3d11_present_iface;
/* Version 2: the context is taken turns at, and a frame is a texture given
 * under its lock */
static bool lr_d3d11_present_v2;
/* The frontend took its device away while the renderer ran: its frames are
 * read back for the rest of the session */
static bool lr_d3d11_present_lost;
/* Which holder a sync index is: how many indices the frontend has below it */
static unsigned char lr_d3d11_present_holder[32];

bool lr_d3d11_present_request(retro_environment_t environ_cb,
      retro_hw_context_reset_t context_reset, retro_hw_context_reset_t context_destroy)
{
   struct retro_hw_render_context_negotiation_interface probe;

   memset(&lr_d3d11_present_hw, 0, sizeof(lr_d3d11_present_hw));
   lr_d3d11_present_hw.context_type    = RETRO_HW_CONTEXT_D3D11;
   lr_d3d11_present_hw.version_major   = 11;
   lr_d3d11_present_hw.version_minor   = 0;
   lr_d3d11_present_hw.context_reset   = context_reset;
   lr_d3d11_present_hw.context_destroy = context_destroy;
   /* the device is kept over a rebuild of the frontend's video driver */
   lr_d3d11_present_hw.cache_context   = true;
   if (!environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER, &lr_d3d11_present_hw))
      return false;

   /* Version 2 of the interface, where the frontend has it */
   memset(&probe, 0, sizeof(probe));
   probe.interface_type    = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D11;
   probe.interface_version = 0;
   if (     environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_SUPPORT, &probe)
         && probe.interface_version >= 1)
   {
      lr_d3d11_present_negotiation.interface_type               = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D11;
      lr_d3d11_present_negotiation.interface_version            = RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_D3D11_VERSION;
      lr_d3d11_present_negotiation.max_render_interface_version = RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2;
      environ_cb(RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE, &lr_d3d11_present_negotiation);
   }

   lr_d3d11_present_iface = NULL;
   lr_d3d11_present_v2    = false;
   lr_d3d11_present_lost  = false;
   return true;
}

int lr_d3d11_present_reset(retro_environment_t environ_cb)
{
   const struct retro_hw_render_interface_d3d11 *iface = NULL;
   unsigned i, holders = 0;

   lr_d3d11_present_iface = NULL;
   lr_d3d11_present_v2    = false;

   if (lr_d3d11_device())
   {
      /* The frontend's device again, with the renderer on its own all the
       * while: its frames stay read back */
      return 0;
   }

   if (     !environ_cb(RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE, (void*)&iface)
         || !iface
         || iface->interface_type != RETRO_HW_RENDER_INTERFACE_D3D11
         || !iface->device
         || !iface->context
         || !lr_d3d11_device_open(iface->device, iface->context))
      return lr_d3d11_device_open_alone() ? 0 : -1;

   lr_d3d11_present_iface = iface;
   lr_d3d11_present_v2    = iface->interface_version >= RETRO_HW_RENDER_INTERFACE_D3D11_VERSION_2
      && iface->lock_context && iface->unlock_context && iface->set_texture
      && iface->get_sync_index && iface->get_sync_index_mask && iface->wait_sync_index;

   memset(lr_d3d11_present_holder, 0, sizeof(lr_d3d11_present_holder));
   if (lr_d3d11_present_v2)
   {
      unsigned mask = iface->get_sync_index_mask(iface->handle);
      for (i = 0; i < 32; i++)
      {
         if (mask & (1u << i))
         {
            /* more indices than there are holders: the last ones share
             * one, and may show a frame the renderer is drawing over */
            lr_d3d11_present_holder[i] = (unsigned char)(holders < LR_D3D11_FRAMES_HOLDERS
                  ? holders : LR_D3D11_FRAMES_HOLDERS - 1);
            holders++;
         }
      }
   }
   return 1;
}

void lr_d3d11_present_destroy(void)
{
   if (lr_d3d11_present_iface)
   {
      lr_d3d11_device_front_lost();
      lr_d3d11_present_lost = true;
   }
   lr_d3d11_present_iface = NULL;
   lr_d3d11_present_v2    = false;
}

void lr_d3d11_present_forget(void)
{
   lr_d3d11_present_iface = NULL;
   lr_d3d11_present_v2    = false;
   lr_d3d11_present_lost  = false;
}

bool lr_d3d11_present_frame(retro_video_refresh_t video_cb, unsigned *width, unsigned *height)
{
   const struct retro_hw_render_interface_d3d11 *iface = lr_d3d11_present_iface;
   unsigned holder = 0;
   bool fresh      = false;
   int w = 0, h = 0;
   int slot;

   if (!iface)
   {
      video_cb(NULL, *width, *height, 0);
      return false;
   }

   if (lr_d3d11_present_v2)
   {
      unsigned index = iface->get_sync_index(iface->handle);
      holder         = lr_d3d11_present_holder[index & 31];
      /* The frontend is done with what it was last given for this index:
       * that texture can go back to the renderer. Not under the lock. */
      iface->wait_sync_index(iface->handle);
      iface->lock_context(iface->handle);
   }

   slot = lr_d3d11_frames_take_for(holder, &w, &h);
   if (slot >= 0)
   {
      if (lr_d3d11_present_v2)
         iface->set_texture(iface->handle, lr_d3d11_device_slot_texture(slot));
      else
      {
         ID3D11ShaderResourceView *view = lr_d3d11_device_slot_view(slot);
         ID3D11DeviceContext_PSSetShaderResources(iface->context, 0, 1, &view);
      }
      *width  = (unsigned)w;
      *height = (unsigned)h;
      fresh   = true;
   }
   else if (slot == -2 && lr_d3d11_present_v2)
      iface->set_texture(iface->handle, NULL);

   if (lr_d3d11_present_v2)
      iface->unlock_context(iface->handle);

   video_cb(fresh ? RETRO_HW_FRAME_BUFFER_VALID : NULL, *width, *height, 0);
   return fresh;
}

#endif /* _WIN32 */
