/* The Direct3D 11 renderer's frames given to the frontend: the frontend's
 * Direct3D 11 context asked for, its device taken at context_reset, and the
 * newest finished frame handed over in retro_run - the texture itself, open
 * on the frontend's device (libretro_d3d11_device.h), never its pixels.
 *
 * With version 2 of the frontend's interface (libretro_d3d11.h) the frontend
 * may read a frame on a thread of its own: the frame is given under the
 * context's lock, and a texture goes back to the renderer only once the
 * frontend is done with it (one holder for each sync index). With version 1
 * the frame is the view left bound to the frontend's context.
 *
 * No Direct3D header is needed to call this. The frontend's thread (the one
 * retro_run is called on). Windows only. C89. */

#ifndef LIBRETRO_D3D11_PRESENT_H
#define LIBRETRO_D3D11_PRESENT_H

#include <boolean.h>
#include <libretro.h>

#ifdef __cplusplus
extern "C" {
#endif

/* retro_load_game: asks the frontend for a Direct3D 11 context, with the
 * core's context_reset and context_destroy. False when the frontend gives
 * none (it draws with something else): nothing was asked for then. */
bool lr_d3d11_present_request(retro_environment_t environ_cb,
      retro_hw_context_reset_t context_reset, retro_hw_context_reset_t context_destroy);

/* context_reset: the frontend's device is there. Makes the renderer's own
 * device beside it.
 *  1: frames go to the frontend in shared textures (lr_d3d11_present_frame)
 *  0: the renderer has a device, but its frames are read back into memory
 *     and shown as software frames (the two devices share no texture, the
 *     frontend gave no interface, or it took its device away once already)
 * -1: there is no Direct3D 11 device to be had */
int lr_d3d11_present_reset(retro_environment_t environ_cb);

/* context_destroy: the frontend's device goes. The renderer goes on, and
 * its frames are read back from here on. */
void lr_d3d11_present_destroy(void);

/* retro_run: gives the frontend the newest frame finished since the last
 * call, or says there is none (video_refresh with no frame). *width and
 * *height are set when there is a new one, and are what the frontend is
 * told either way. True when a new frame was given. */
bool lr_d3d11_present_frame(retro_video_refresh_t video_cb, unsigned *width, unsigned *height);

/* retro_deinit, the renderer's thread ended: forgets the frontend's
 * interface. The device is closed apart (lr_d3d11_device_close). */
void lr_d3d11_present_forget(void);

#ifdef __cplusplus
}
#endif

#endif
