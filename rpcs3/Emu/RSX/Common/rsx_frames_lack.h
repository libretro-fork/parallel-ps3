/* Frames that lack something: a draw was left out of them because what it is
 * drawn with is new to this computer, and still being compiled.
 *
 * One is not shown: the one before it stays, for a few of the game's flips at
 * the most until all is there. Then what there is is shown, until a frame
 * lacks nothing again.
 *
 * What is missing goes with the picture. What is drawn or copied from one
 * that lacks something lacks it as well: a game can make its scene once and
 * two frames of it, the second with a single draw. Not for longer than the
 * frame after: where each picture goes into the next (what moves is smeared),
 * something of the one that lacked it is in all that follow.
 *
 * Pictures are known by where they are in the console's memory. All zero to
 * begin with. The renderer's thread alone. C89. */

#ifndef RSX_FRAMES_LACK_H
#define RSX_FRAMES_LACK_H

#include <boolean.h>
#include <stdint.h>

#include <retro_inline.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Flips one after another that can be held back: a tenth of a second at 60 */
#define RSX_FRAMES_LACK_HELD     6u

/* Pictures of two frames; what is past them is only known to be of the frame */
#define RSX_FRAMES_LACK_PICTURES 64

struct rsx_frames_lack
{
   uint32_t lack_now;        /* the frame that is drawn */
   uint32_t lack_last;       /* the last one with something left out, and one: 0 for none */
   uint32_t lack_buffers;    /* which of the game's buffers were last drawn by a frame that lacks */
   uint32_t lack_held;       /* how many were not shown, one after another */
   uint32_t lack_count;
   uint32_t lack_address[RSX_FRAMES_LACK_PICTURES];
   uint32_t lack_since[RSX_FRAMES_LACK_PICTURES]; /* as lack_last */
   bool     lack_frame;      /* the frame that is drawn does, up to now */
};

/* Whether any picture can lack something: with no, there is nothing to ask */
static INLINE bool rsx_frames_lack_recent(const struct rsx_frames_lack *lack)
{
   return lack->lack_last && lack->lack_last >= lack->lack_now;
}

/* A draw to these pictures was left out */
void rsx_frames_lack_left_out(struct rsx_frames_lack *lack,
      const uint32_t *pictures, unsigned count);

/* Since when the picture there lacks something, as far as it matters; 0 when
 * it does not */
uint32_t rsx_frames_lack_since(const struct rsx_frames_lack *lack,
      uint32_t picture);

/* These pictures were drawn to from one that lacks something since then;
 * nothing with 0 */
void rsx_frames_lack_pass(struct rsx_frames_lack *lack, uint32_t since,
      const uint32_t *pictures, unsigned count);

/* The frame is done, in that one of the game's buffers (0 to 31) */
void rsx_frames_lack_ended(struct rsx_frames_lack *lack, unsigned buffer);

/* The game flips to that buffer: whether it is to be shown */
bool rsx_frames_lack_shown(struct rsx_frames_lack *lack, unsigned buffer);

#ifdef __cplusplus
}
#endif

#endif
