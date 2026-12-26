/* When a finished frame may be shown: at which of the frontend's frames.
 *
 * A game's flip that waits for the vertical blank has its picture finished
 * before that blank, which is retro_run's to give. Handed over once the
 * blank had come, the picture was with retro_run in time to be shown by it or
 * was not, as a few microseconds had it, and a game that is as even as can be
 * was shown for one frame of the frontend's too few and then for one too
 * many. So the picture is handed over before it, and says which blank it is
 * for; retro_run gives that and has the picture already. Nobody waits, and
 * nothing is shown later than it was at best.
 *
 * Blanks are counted as retro_run asks for them, in a number that wraps.
 * C89. */

#ifndef LIBRETRO_FRAME_DUE_H
#define LIBRETRO_FRAME_DUE_H

#ifdef __cplusplus
extern "C" {
#endif

/* retro_run, before it takes a frame: the blanks it has asked for so far */
void lr_frame_due_now(int blanks);

/* The renderer's thread: the frame it shows next is for that blank */
void lr_frame_due_at(int blank);

/* The renderer's thread: frames from here on can be shown as they come, as
 * at first */
void lr_frame_due_any(void);

/* The renderer's thread, finishing a frame: what to keep beside it */
int lr_frame_due_of(void);

/* retro_run: whether a frame with that beside it can be shown now */
int lr_frame_is_due(int due);

#ifdef __cplusplus
}
#endif

#endif
