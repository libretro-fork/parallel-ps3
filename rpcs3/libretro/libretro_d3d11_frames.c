/* The Direct3D 11 renderer's frames to the frontend: see
 * libretro_d3d11_frames.h. C89. */

#include <string.h>

#include <retro_atomic.h>

#include "libretro_d3d11_frames.h"

#define D3D11_FRAMES_NEW  16 /* in s_ready, beside the slot's index: not taken yet */
#define D3D11_FRAMES_SLOT 15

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

/* The renderer's slot, retro_run's (one for each texture the frontend can
 * have at a time: holder n's is slot 2 + n at first), and the one between
 * them (with D3D11_FRAMES_NEW when it holds a frame retro_run has not
 * taken). Zero, as static storage starts, is slot 0 between them with
 * nothing new. A slot's fields belong to the thread that has the slot: the
 * exchange hands them over with it. */
static unsigned s_draw = 1;
static unsigned s_show[LR_D3D11_FRAMES_HOLDERS];
static bool s_show_set;
static retro_atomic_int_t s_ready;

/* Each thread's count of its own fence's signals */
static uint64_t s_drawn_count;
static uint64_t s_shown_count;
/* retro_run's: whether a holder's slot holds a frame the frontend was given */
static bool s_showing[LR_D3D11_FRAMES_HOLDERS];
/* retro_run's: how many times the frontend's device was another */
static unsigned s_show_count;

static void d3d11_frames_show_slots(void)
{
   unsigned i;
   for (i = 0; i < LR_D3D11_FRAMES_HOLDERS; i++)
      s_show[i] = 2 + i;
   s_show_set = true;
}

void lr_d3d11_frames_set_ops(const struct lr_d3d11_frames_ops *ops, void *ud)
{
   s_ops    = *ops;
   s_ops_ud = ud;
}

int lr_d3d11_frames_draw_slot(int width, int height)
{
   struct d3d11_frame *f = &s_frames[s_draw];

   if (width <= 0 || height <= 0)
      return -1;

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
   int previous;

   if (!f->made)
      return;

   f->drawn = ++s_drawn_count;
   s_ops.draw_signal(s_ops_ud, f->drawn);

   previous = retro_atomic_exchange_int(&s_ready, (int)s_draw | D3D11_FRAMES_NEW);
   s_draw   = (unsigned)previous & D3D11_FRAMES_SLOT;

   /* The next frame is drawn into this one once the frontend is past it:
    * the GPU waits, not this thread. (A frame the frontend never took has
    * nothing to wait for.) */
   f = &s_frames[s_draw];
   if (f->shown)
   {
      s_ops.draw_wait(s_ops_ud, f->shown);
      f->shown = 0;
   }
}

int lr_d3d11_frames_take(int *width, int *height)
{
   return lr_d3d11_frames_take_for(0, width, height);
}

int lr_d3d11_frames_take_for(unsigned holder, int *width, int *height)
{
   struct d3d11_frame *f;
   int previous;

   if (holder >= LR_D3D11_FRAMES_HOLDERS)
      return -1;
   if (!s_show_set)
      d3d11_frames_show_slots();

   if (!(retro_atomic_load_acquire_int(&s_ready) & D3D11_FRAMES_NEW))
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

   previous          = retro_atomic_exchange_int(&s_ready, (int)s_show[holder]);
   s_show[holder]    = (unsigned)previous & D3D11_FRAMES_SLOT;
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
   s_draw        = 1;
   d3d11_frames_show_slots();
   memset(s_showing, 0, sizeof(s_showing));
   s_drawn_count = 0;
   s_shown_count = 0;
   s_show_count  = 0;
   retro_atomic_store_release_int(&s_ready, 0);
}
