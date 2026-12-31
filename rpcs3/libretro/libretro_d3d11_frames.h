/* The Direct3D 11 renderer's frames on their way to the frontend.
 *
 * The renderer draws on a device of its own, so its thread has that device's
 * immediate context to itself: it takes no lock of the frontend's, and no
 * state of its is ever the frontend's to change. A frame reaches the frontend
 * in a texture both devices have open (a shared texture): the renderer
 * drawing into one, the frontend showing another (or one for each of its
 * sync indices), and up to two finished ones waiting their turn - handed
 * between the two threads with no lock (libretro_frame_queue.h), as the
 * OpenGL renderer's are (libretro_gl_frames.h). A texture is made when a
 * frame is first drawn into it: with one holder, four are ever made.
 *
 * Between the two devices the order is kept by the GPU, not by a thread
 * waiting: the renderer's context signals a fence after a frame's last draw
 * and the frontend's context waits on it before it reads the texture; the
 * frontend's context signals another once it is past a texture and the
 * renderer's waits on that before it draws into the texture again. Where
 * there are no fences to share (before Windows 10's Direct3D 11.4, or a
 * driver without them) the renderer flushes its context at the hand-over and
 * the order is that of submission.
 *
 * This file is the hand-over alone. What a texture, a fence and a flush are
 * is the caller's (lr_d3d11_frames_ops): Direct3D's in the core
 * (libretro_d3d11_device.c), plain memory in the test. One renderer thread,
 * one retro_run thread. C89. */

#ifndef LIBRETRO_D3D11_FRAMES_H
#define LIBRETRO_D3D11_FRAMES_H

#include <stddef.h>
#include <stdint.h>

#include <boolean.h>

#ifdef __cplusplus
extern "C" {
#endif

/* How many textures the frontend can have at a time: one, where it is past
 * a frame's texture when it is given the next; one for each of its sync
 * indices, where it reads a texture on a thread of its own until it is
 * given the next for the same index (libretro_d3d11.h, version 2) */
#define LR_D3D11_FRAMES_HOLDERS 8

/* The renderer's, two that wait and the holders' */
#define LR_D3D11_FRAMES_SLOTS (LR_D3D11_FRAMES_HOLDERS + 3)

struct lr_d3d11_frames_ops
{
   /* --- the renderer's thread, on its own device ------------------------ */

   /* Makes slot's texture, or makes it again at another size. The frontend
    * is past the slot. False when it cannot be had. */
   bool (*draw_make)(void *ud, unsigned slot, int width, int height);
   /* A frame's last draw has been issued: signals the drawn fence with
    * value after it, and flushes */
   void (*draw_signal)(void *ud, uint64_t value);
   /* Before the first draw into a slot the frontend has shown: the
    * renderer's context waits (the GPU, not the thread) for the shown fence
    * to reach value */
   void (*draw_wait)(void *ud, uint64_t value);
   /* Whether the shown fence has reached value */
   bool (*draw_past)(void *ud, uint64_t value);

   /* --- retro_run's thread, with the frontend's context its own --------- */

   /* Opens slot's texture on the frontend's device: it was made, or made
    * again, since this thread last had the slot. False when it cannot. */
   bool (*show_open)(void *ud, unsigned slot);
   /* Before the frontend reads a slot: its context waits for the drawn
    * fence to reach value */
   void (*show_wait)(void *ud, uint64_t value);
   /* Every read of the slot shown so far has been issued: signals the shown
    * fence with value after them */
   void (*show_signal)(void *ud, uint64_t value);
};

/* Either thread, once, before anything else; again only after
 * lr_d3d11_frames_reset. ops is copied. */
void lr_d3d11_frames_set_ops(const struct lr_d3d11_frames_ops *ops, void *ud);

/* The renderer's thread: whether the frontend is past the slot that
 * lr_d3d11_frames_draw_slot will give. When it is not, that call has the
 * GPU wait: what was drawn for the frame so far, elsewhere, should be on its
 * way before it, as it need not wait. */
bool lr_d3d11_frames_draw_free(void);

/* The renderer's thread: the slot to draw the next frame into, width x
 * height; -1 when its texture cannot be had. The GPU waits for the frontend
 * from here on, if it has to: only what is drawn into the slot is to come
 * after this, not all of the frame. */
int lr_d3d11_frames_draw_slot(int width, int height);

/* The renderer's thread: the frame drawn since lr_d3d11_frames_draw_slot is
 * finished - signalled, flushed and handed over */
void lr_d3d11_frames_publish(void);

/* retro_run, holding the frontend's context (lock_context, where the
 * interface has one): the slot of the oldest finished frame that was not
 * taken yet, open on the frontend's device and to be given to the frontend
 * (set_texture) before the context is let go. *width and *height say its
 * size. -1, with nothing changed, when there is none, or it is for a later
 * frame of the frontend's (libretro_frame_due.h). -2 when it
 * cannot be opened: the one shown so far has gone back to the renderer, and
 * the frontend is to be given none (set_texture(NULL)) before the context
 * is let go. */
int lr_d3d11_frames_take(int *width, int *height);

/* The same for one of the frontend's holders (0 to LR_D3D11_FRAMES_HOLDERS
 * - 1): what the holder had so far goes back to the renderer, so the
 * frontend is to be done with that one (wait_sync_index, for the holder's
 * sync index) before this is called. lr_d3d11_frames_take is holder 0's. */
int lr_d3d11_frames_take_for(unsigned holder, int *width, int *height);

/* retro_run, before that: the frontend is done with what the holder has, on
 * the GPU as well, so nobody has to wait for it. (A signal would come after
 * all that the frontend's queue has by now - newer frames, and the display
 * they wait for.) */
void lr_d3d11_frames_done(unsigned holder);

/* retro_run, where the frontend has another device or driver than it was given
 * the frames so far on, with the renderer's thread running all the while: no
 * holder has a frame any more (that frontend is past them all), and each
 * slot's texture is opened again (show_open) when it is next shown. */
void lr_d3d11_frames_show_again(void);

/* Both threads stopped (the renderer's has ended): starts over as at first.
 * The textures and fences are the caller's to release. */
void lr_d3d11_frames_reset(void);

#ifdef __cplusplus
}
#endif

#endif
