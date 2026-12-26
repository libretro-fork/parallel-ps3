/* Which of a renderer's frame slots is where: with the renderer, waiting for
 * the frontend, or free. One word, so either thread changes all of it with
 * one compare-and-swap and neither waits for the other.
 *
 * Finished frames wait in order, LR_FRAME_QUEUE at the most, and each is
 * shown once. A renderer's frame times vary a little and the frontend's do
 * not: with the newest frame alone kept, two that finish between two frames
 * of the frontend's are one that is never seen, and the next time there is
 * none and one is shown twice. No frame is late on average and the picture
 * judders. Past LR_FRAME_QUEUE the oldest goes back unseen, which bounds how
 * far behind the picture is, and keeps the renderer going while the frontend
 * takes none.
 *
 * With one slot at each holder of the frontend's, one with the renderer and
 * LR_FRAME_QUEUE more, there is always a free one for the renderer.
 * One renderer thread, one retro_run thread. C89. */

#ifndef LIBRETRO_FRAME_QUEUE_H
#define LIBRETRO_FRAME_QUEUE_H

#include <retro_atomic.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LR_FRAME_QUEUE 2

/* No threads yet: these two slots (0 to 15) free, the others handed out */
void lr_frame_queue_start(retro_atomic_int_t *queue, unsigned free_first, unsigned free_second);

/* The renderer: slot's frame is finished. The slot for the next one: the one
 * free longest, or the oldest that waited when there are too many. */
unsigned lr_frame_queue_publish(retro_atomic_int_t *queue, unsigned slot);

/* retro_run: how many frames wait. Once there are any there still are when
 * they are taken: the renderer only takes one to put another in its place */
int lr_frame_queue_waiting(retro_atomic_int_t *queue);

/* retro_run: the slot of the oldest that waits, or -1 */
int lr_frame_queue_oldest(retro_atomic_int_t *queue);

/* retro_run: the oldest that waits, and back, which the frontend is past, is
 * free. Only when there are any. */
unsigned lr_frame_queue_take(retro_atomic_int_t *queue, unsigned back);

#ifdef __cplusplus
}
#endif

#endif
