/* The Direct3D 12 renderer's device, its queue, and its frames' textures and
 * fences as Direct3D 12 has them (the ops of libretro_d3d11_frames.h, whose
 * hand-over the two Direct3D renderers share: one of them runs at a time).
 *
 * Direct3D 12 has one device for an adapter in a process, and any thread may
 * use it, and its queue: the renderer draws on the frontend's own device and
 * queue, and a frame's texture is handed to the frontend as it is. Nothing
 * is shared between devices and nothing is copied on the way. The renderer
 * holds the device itself, so what it made stays whole when the frontend
 * lets go of its context.
 *
 * With a queue each, a GPU that draws for one queue at a time would go from
 * one to the other, and wait for Windows to tell it, at every frame. In one
 * queue a frame is drawn, then shown, in the order the two threads ran it.
 *
 * The fences say the same, for a frontend that looks at them, and for where
 * the queues are two after all (the frontend made its driver anew, and the
 * renderer has not come to its next frame): one is signalled after a frame's
 * last list, another once the frontend is past a texture, and the renderer
 * draws into the texture again after that. No thread waits, but where the
 * frontend takes a frame the older way (lr_d3d12_device_drawn_wait).
 *
 * Windows only. C89. */

#ifndef LIBRETRO_D3D12_DEVICE_H
#define LIBRETRO_D3D12_DEVICE_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d12.h>

#include <boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The format of a frame's texture: the one the renderer's colour buffers
 * have, as Direct3D copies between two textures only when their formats
 * are of one family */
#define LR_D3D12_FRAME_FORMAT DXGI_FORMAT_B8G8R8A8_UNORM

/* The frontend's thread, where the frontend hands its device over
 * (context_reset): held, with the two fences made and the frames' ops set
 * (lr_d3d11_frames_set_ops). required_state is the state the frontend wants
 * a frame's texture left in. False, with nothing kept, when any of it cannot
 * be had. */
bool lr_d3d12_device_open(ID3D12Device *frontend_device, ID3D12CommandQueue *frontend_queue,
      D3D12_RESOURCE_STATES required_state);

/* Without a frontend's device (the frontend draws with something else): the
 * default adapter's device. Its frames are then read back into memory
 * (lr_d3d12_device_readback_*) and shown as software frames. False when
 * there is no Direct3D 12 device to be had. */
bool lr_d3d12_device_open_alone(void);

/* The frontend's thread, the renderer's thread ended and its queue idle:
 * everything released, the frames started over (lr_d3d11_frames_reset) */
void lr_d3d12_device_close(void);

/* The device, NULL before it is open */
ID3D12Device       *lr_d3d12_device(void);

/* The renderer's thread: whether lr_d3d12_device_queue is about to change
 * queues, which it does to both of them: what is to run on the last one is to
 * be there before */
bool                lr_d3d12_device_queue_moved(void);

/* The renderer's thread: the queue its lists go to, NULL before it is open.
 * Asked for at each frame, as it is another one once the frontend is there
 * again (lr_d3d12_device_front_again); what runs there then comes after what
 * ran on the last. */
ID3D12CommandQueue *lr_d3d12_device_queue(void);

/* The state a frame's texture is in whenever the renderer is not drawing
 * into it: the one the frontend asked for */
D3D12_RESOURCE_STATES lr_d3d12_device_frame_state(void);

/* The renderer's thread: the texture of the slot lr_d3d11_frames_draw_slot
 * gave, and where its render target view is. The renderer takes it out of
 * lr_d3d12_device_frame_state, draws, puts it back, runs its lists on its
 * queue and then calls lr_d3d11_frames_publish. */
ID3D12Resource *lr_d3d12_device_slot_texture(int slot);
void            lr_d3d12_device_slot_target(int slot, D3D12_CPU_DESCRIPTOR_HANDLE *target);

/* retro_run, after lr_d3d11_frames_take gave a slot: the fence and the value
 * it has once that frame is drawn, for a frontend that waits for it itself
 * (set_texture_fenced) */
ID3D12Fence *lr_d3d12_device_drawn_fence(void);
UINT64       lr_d3d12_device_drawn_value(void);

/* retro_run, for a frontend that reads the texture as soon as it is given
 * it (set_texture): waits, on the fence's event, until the frame taken is
 * drawn */
void lr_d3d12_device_drawn_wait(void);

/* Either thread: whether frames go to the frontend as textures
 * (lr_d3d12_device_open, until lr_d3d12_device_front_lost); else they are
 * read back */
bool lr_d3d12_device_shared(void);

/* retro_run, where the frontend takes its context away (context_destroy)
 * while the renderer's thread runs on: the frontend's queue is let go of,
 * and frames are read back from the renderer's next on. The device stays. */
void lr_d3d12_device_front_lost(void);

/* retro_run, where the frontend is there again (context_reset) after that,
 * the renderer's thread running all the while: frames go to it as textures
 * again. Direct3D 12 has one device for a GPU for as long as anyone holds it,
 * so that the frontend's new one is the renderer's. False when it is not (the
 * frontend is on another GPU now): frames stay read back. */
bool lr_d3d12_device_front_again(ID3D12Device *frontend_device, ID3D12CommandQueue *frontend_queue,
      D3D12_RESOURCE_STATES required_state);

/* --- read back, where the frames cannot go to the frontend as textures --- */

/* The renderer's thread: the texture to draw the next frame into, width x
 * height (made again when the size changes), blue first, in the render
 * target state between frames, and where its view is; NULL when it cannot
 * be had */
ID3D12Resource *lr_d3d12_device_readback_target(int width, int height, D3D12_CPU_DESCRIPTOR_HANDLE *target);

/* The renderer's thread, its lists for the frame run: the frame copied out
 * of the GPU into the software frames retro_run shows (libretro_sw_frames.h).
 * The thread waits here for the GPU to finish the frame: this is the path
 * without a frontend's device, not the one a frame normally takes. */
void lr_d3d12_device_readback_publish(void);

#ifdef __cplusplus
}
#endif

#endif
