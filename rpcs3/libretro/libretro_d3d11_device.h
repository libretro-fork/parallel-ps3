/* The Direct3D 11 renderer's own device, and its frames' textures and fences
 * as Direct3D has them (the ops of libretro_d3d11_frames.h).
 *
 * The device is made on the adapter the frontend's device is on, so a frame's
 * texture can be open on both and is never copied on its way to the screen.
 * The renderer's thread has the device's immediate context to itself.
 *
 * Windows only. C89. */

#ifndef LIBRETRO_D3D11_DEVICE_H
#define LIBRETRO_D3D11_DEVICE_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d11_1.h>

#include <boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The frontend's thread, where the frontend hands its device over
 * (context_reset), with the frontend's context its own: makes the renderer's
 * device on the same adapter, the fences where both devices have them, and
 * shows that a texture made on the one opens on the other. Sets the frames'
 * ops (lr_d3d11_frames_set_ops). False, with nothing kept, when any of it
 * cannot be had: there is then no Direct3D 11 renderer on this system. */
bool lr_d3d11_device_open(ID3D11Device *frontend_device, ID3D11DeviceContext *frontend_context);

/* Without a frontend's device (the frontend draws with something else, or
 * was asked for no Direct3D 11 context): the renderer's device on the default
 * adapter, by itself. Its frames are then read back into memory
 * (lr_d3d11_device_readback_*) and shown as software frames. False when
 * there is no Direct3D 11 device to be had. */
bool lr_d3d11_device_open_alone(void);

/* The frontend's thread, the renderer's thread ended: everything released,
 * the frames started over (lr_d3d11_frames_reset) */
void lr_d3d11_device_close(void);

/* The renderer's device and its context, NULL before lr_d3d11_device_open.
 * The context is the renderer thread's alone; its ID3D11DeviceContext1 is
 * there on Direct3D 11.1 (constant buffers bound by range), else NULL. */
ID3D11Device         *lr_d3d11_device(void);
ID3D11DeviceContext  *lr_d3d11_device_context(void);
ID3D11DeviceContext1 *lr_d3d11_device_context1(void);
D3D_FEATURE_LEVEL     lr_d3d11_device_level(void);

/* Whether the two devices' order is kept by fences (else by flushes) */
bool lr_d3d11_device_fenced(void);

/* The renderer's thread: what to draw a frame into, for the slot
 * lr_d3d11_frames_draw_slot gave */
ID3D11RenderTargetView *lr_d3d11_device_slot_target(int slot);

/* retro_run: the frontend's device's texture for the slot
 * lr_d3d11_frames_take gave, to hand to the frontend */
ID3D11Texture2D *lr_d3d11_device_slot_texture(int slot);

/* retro_run: the same as a view, for a frontend that takes a frame as the
 * view bound to its context (NULL when it could not be made) */
ID3D11ShaderResourceView *lr_d3d11_device_slot_view(int slot);

/* The renderer's thread: the texture lr_d3d11_device_slot_target draws
 * into, to copy a frame into */
ID3D11Texture2D *lr_d3d11_device_slot_draw_texture(int slot);

/* Either thread: whether frames go to the frontend in shared textures
 * (lr_d3d11_device_open, until lr_d3d11_device_front_lost); else they are
 * read back */
bool lr_d3d11_device_shared(void);

/* retro_run, where the frontend takes its device away (context_destroy)
 * while the renderer's thread runs on: everything of the frontend's device
 * is let go of, and frames are read back from the renderer's next on. The
 * renderer's device stays as it is. */
void lr_d3d11_device_front_lost(void);

/* retro_run, where the frontend is there again (context_reset) with a new
 * device after that, the renderer's thread running all the while: what the
 * two share is opened on the new one, and frames go to it as textures again.
 * False when it cannot be (another GPU): frames stay read back. */
bool lr_d3d11_device_front_again(ID3D11Device *frontend_device, ID3D11DeviceContext *frontend_context);

/* --- read back, where the frames cannot be shared with the frontend ----- */

/* The renderer's thread: what to draw the next frame into, width x height
 * (made again when the size changes); NULL when it cannot be had */
ID3D11RenderTargetView *lr_d3d11_device_readback_target(int width, int height);

/* The renderer's thread: the frame drawn since, copied out of the GPU into
 * the software frames retro_run shows (libretro_sw_frames.h). The thread
 * waits here for the GPU to finish the frame: this is the path without a
 * shared texture, not the one a frame normally takes. */
void lr_d3d11_device_readback_publish(void);

#ifdef __cplusplus
}
#endif

#endif
