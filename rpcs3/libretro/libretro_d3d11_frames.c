/* The Direct3D 11 renderer's frames to the frontend: see
 * libretro_d3d11_frames.h. C89. */

#include <string.h>

#include <retro_atomic.h>

#include "libretro_d3d11_frames.h"
#include "libretro_frame_due.h"
#include "libretro_frame_queue.h"

struct d3d11_frame
{
   /* The renderer's: how often the texture was made, and at what size */
   unsigned made;
   int      made_width;
   int      made_height;
   /* The frame in it, and the drawn fence's value after its last draw */
   int      width;
   int      height;
   uint64_t drawn;
   /* retro_run's: which making of the texture it has open, and the shown
    * fence's value after the frontend's last read of it (0: never shown
    * since the renderer last drew into it) */
   unsigned opened;
   unsigned opened_for;   /* s_show_count then: on which of the frontend's devices */
   uint64_t shown;
};

static struct lr_d3d11_frames_ops s_ops;
static void *s_ops_ud;
static struct d3d11_frame s_frames[LR_D3D11_FRAMES_SLOTS];
/* When the frame in each can be shown, which retro_run looks at before it has
 * the slot */
static retro_atomic_int_t s_due[LR_D3D11_FRAMES_SLOTS];

/* The renderer's slot, retro_run's (one for each texture the frontend can
 * have at a time: holder n's is slot 3 + n at first), and the frames between
 * them. A slot's fields belong to the thread that has the slot: the queue
 * hands them over with it. */
static unsigned s_draw;
static unsigned s_show[LR_D3D11_FRAMES_HOLDERS];
static bool s_started;
static retro_atomic_int_t s_queue;

/* Each thread's count of its own fence's signals */
static uint64_t s_drawn_count;
static uint64_t s_shown_count;
/* retro_run's: whether a holder's slot holds a frame the frontend was given */
static bool s_showing[LR_D3D11_FRAMES_HOLDERS];
/* retro_run's: how many times the frontend's device was another */
static unsigned s_show_count;

static void d3d11_frames_start(void)
{
   unsigned i;
   for (i = 0; i < LR_D3D11_FRAMES_HOLDERS; i++)
      s_show[i] = 1 + LR_FRAME_QUEUE + i;
   s_draw = 0;
   lr_frame_queue_start(&s_queue, 1, 2);
   s_started = true;
}

void lr_d3d11_frames_set_ops(const struct lr_d3d11_frames_ops *ops, void *ud)
{
   s_ops    = *ops;
   s_ops_ud = ud;
   if (!s_started)
      d3d11_frames_start();
}

bool lr_d3d11_frames_draw_free(void)
{
   struct d3d11_frame *f = &s_frames[s_draw];
   if (f->shown && s_ops.draw_past(s_ops_ud, f->shown))
      f->shown = 0;
   return !f->shown;
}

int lr_d3d11_frames_draw_slot(int width, int height)
{
   struct d3d11_frame *f = &s_frames[s_draw];

   if (width <= 0 || height <= 0)
      return -1;

   /* The GPU waits, not this thread, and only with what goes into the slot.
    * (A frame the frontend never took has nothing to wait for.) */
   if (!lr_d3d11_frames_draw_free())
   {
      s_ops.draw_wait(s_ops_ud, f->shown);
      f->shown = 0;
   }

   if (!f->made || f->made_width != width || f->made_height != height)
   {
      /* Not the frontend's: it is past this one */
      if (!s_ops.draw_make(s_ops_ud, s_draw, width, height))
      {
         f->made = 0;
         return -1;
      }
      /* never 0, which says it is not made */
      if (!++f->made)
         f->made = 1;
      f->made_width  = width;
      f->made_height = height;
   }

   f->width  = width;
   f->height = height;
   return (int)s_draw;
}

void lr_d3d11_frames_publish(void)
{
   struct d3d11_frame *f = &s_frames[s_draw];

   if (!f->made)
      return;

   f->drawn = ++s_drawn_count;
   s_ops.draw_signal(s_ops_ud, f->drawn);

   retro_atomic_store_release_int(&s_due[s_draw], lr_frame_due_of());
   s_draw = lr_frame_queue_publish(&s_queue, s_draw);
}

int lr_d3d11_frames_take(int *width, int *height)
{
   return lr_d3d11_frames_take_for(0, width, height);
}

int lr_d3d11_frames_take_for(unsigned holder, int *width, int *height)
{
   struct d3d11_frame *f;
   int oldest;

   if (holder >= LR_D3D11_FRAMES_HOLDERS || !s_started)
      return -1;

   oldest = lr_frame_queue_oldest(&s_queue);
   if (oldest < 0 || !lr_frame_is_due(retro_atomic_load_acquire_int(&s_due[oldest])))
      return -1;

   /* The one this holder had so far goes back to the renderer. Every read
    * of it has been issued (the caller holds the frontend's context, the
    * frontend is done with what the holder was last given, and it is given
    * the new one before the context is let go): the fence says where they
    * end. */
   f = &s_frames[s_show[holder]];
   if (s_showing[holder])
   {
      f->shown = ++s_shown_count;
      s_ops.show_signal(s_ops_ud, f->shown);
   }

   s_show[holder]    = lr_frame_queue_take(&s_queue, s_show[holder]);
   s_showing[holder] = false;
   f                 = &s_frames[s_show[holder]];

   if (!f->made)
      return -2;

   if (f->opened != f->made || f->opened_for != s_show_count)
   {
      if (!s_ops.show_open(s_ops_ud, s_show[holder]))
      {
         f->opened = 0;
         return -2;
      }
      f->opened     = f->made;
      f->opened_for = s_show_count;
   }

   s_ops.show_wait(s_ops_ud, f->drawn);
   s_showing[holder] = true;
   *width            = f->width;
   *height           = f->height;
   return (int)s_show[holder];
}

void lr_d3d11_frames_done(unsigned holder)
{
   if (holder < LR_D3D11_FRAMES_HOLDERS)
      s_showing[holder] = false;
}

void lr_d3d11_frames_show_again(void)
{
   memset(s_showing, 0, sizeof(s_showing));
   s_show_count++;
}

void lr_d3d11_frames_reset(void)
{
   memset(s_frames, 0, sizeof(s_frames));
   memset(&s_ops, 0, sizeof(s_ops));
   s_ops_ud      = NULL;
   s_started     = false;
   memset(s_showing, 0, sizeof(s_showing));
   s_drawn_count = 0;
   s_shown_count = 0;
   s_show_count  = 0;
}
