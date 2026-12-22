/* The frontend's temporal upscaler
 * (RETRO_ENVIRONMENT_GET_HW_RENDER_UPSCALER_INTERFACE: DLSS, FSR, XeSS in
 * the frontend), between the two threads that have a part in it:
 *
 *  - the thread retro_run is called on asks the frontend, once a run,
 *    whether an upscaler takes the next frame and what it wants
 *    (lr_upscaler_poll), and hands a frame's depth, motion vectors and
 *    jitter over right before the frame's picture (lr_upscaler_present);
 *  - the renderer's thread reads what was asked (lr_upscaler_wanted), draws
 *    its frame for it, and leaves the frame's inputs with the slot its
 *    picture is in (lr_upscaler_slot_inputs) before it publishes the slot.
 *
 * Neither waits for the other: the answer is read as it last stood, and a
 * slot's inputs go the way its picture goes (libretro_d3d11_frames.h).
 *
 * C89. */

#ifndef LIBRETRO_UPSCALER_H
#define LIBRETRO_UPSCALER_H

#include <stdint.h>
#include <boolean.h>
#include <libretro.h>
#include <retro_common_api.h>

RETRO_BEGIN_DECLS

/* As many as a renderer has slots for its frames */
#define LR_UPSCALER_SLOTS 16

/* ---- the thread retro_run is called on ---- */

/* The interface the frontend answered with after the context was made, or
 * NULL when the context goes or the frontend has none */
void lr_upscaler_set_interface(const struct retro_hw_render_upscaler_interface *iface);

/* Once a run, before the frame is shown: asks the frontend */
void lr_upscaler_poll(void);

/* Whether an upscaler takes the frames right now: the frontend asked on
 * the spot, for what is decided once as a game starts */
bool lr_upscaler_asked(void);

/* Before the picture in slot is handed over: its inputs, when the renderer
 * left any */
void lr_upscaler_present(int slot);

/* ---- the renderer's thread ---- */

/* Whether an upscaler takes the frames, as the frontend last said, and
 * what it asked for. False: frames are drawn as they always were. */
bool lr_upscaler_wanted(struct retro_hw_upscaler_request *request);

/* The jitter of the frame of a number: a part of a pixel each way, in
 * [-0.5, 0.5], x right and y down. The sequence is as long as the picture
 * is enlarged calls for (render_width to output_width). */
void lr_upscaler_jitter(unsigned frame, unsigned render_width, unsigned output_width, float *x, float *y);

/* What the frame in slot brings beside its picture, before the slot is
 * published; NULL when it brings nothing (the frame is shown as it is) */
void lr_upscaler_slot_inputs(int slot, const struct retro_hw_upscaler_inputs *inputs);

RETRO_END_DECLS

#endif
