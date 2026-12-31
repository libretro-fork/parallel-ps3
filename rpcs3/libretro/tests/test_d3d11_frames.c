/* The Direct3D 11 renderer's frames to the frontend
 * (libretro/libretro_d3d11_frames.c): the hand-over between the renderer's
 * thread and retro_run's, with memory standing for the textures and counters
 * for the two fences. No Direct3D here: what is held is the protocol.
 *
 * The renderer draws each frame in two steps - all of it marked unfinished,
 * then all of it the frame's number - and retro_run reads every frame it
 * takes:
 *
 * - every frame shown is whole and newer than the last, at the size it was
 *   drawn (the size changes now and then);
 * - the frontend's context was told to wait for the drawn fence at exactly
 *   the frame's own value before the frame is read, and that value had been
 *   signalled;
 * - the renderer's context was told to wait for the shown fence, at the value
 *   signalled after the slot's last read, before it draws into a slot the
 *   frontend has shown;
 * - a texture is opened on the frontend's side exactly when it was made, or
 *   made again, since retro_run last had its slot;
 * - a texture that cannot be opened is reported (-2), its slot is not read,
 *   and the frames go on;
 * - no slot's memory is touched by both threads at once (the _tsan build).
 *
 * Usage: test_d3d11_frames */

#include <pthread.h>
#include <sched.h>

#include <retro_atomic.h>

#include "../libretro_d3d11_frames.h"
#include "test_common.h"

#define FRAMES 20000
#define CELLS  64

struct fake_texture
{
   /* What the renderer drew: plain memory, so a thread reading it while the
    * other writes is a race the thread sanitizer reports */
   int      cells[CELLS];
   int      width;
   /* Made by the renderer, opened by retro_run: handed over with the slot */
   unsigned made;
   unsigned opened;
   unsigned opened_on;  /* which of the frontend's devices, s_device then */
   /* The shown fence's value after the slot's last read; 0 when the
    * renderer has drawn into it since */
   uint64_t shown;
};

static struct fake_texture s_tex[LR_D3D11_FRAMES_SLOTS];

/* The two fences, as the GPU would have them */
static retro_atomic_size_t s_drawn_fence;
static retro_atomic_size_t s_shown_fence;

/* The renderer's side */
static uint64_t s_draw_waited, s_draw_asked;
static unsigned s_makes;

/* retro_run's side */
static uint64_t s_show_waited;
static unsigned s_opens;
/* the slot each of the frontend's holders has, and the holder at work */
static int      s_show_slots[LR_D3D11_FRAMES_HOLDERS];
static unsigned s_holder;
#define s_show_slot s_show_slots[s_holder]
static int      s_fail_open;
/* the frontend's device, that it makes anew now and then */
static unsigned s_device, s_devices;

static retro_atomic_int_t s_done;

static bool op_draw_make(void *ud, unsigned slot, int width, int height)
{
   (void)ud;
   (void)height;
   s_tex[slot].width = width;
   s_tex[slot].made++;
   s_makes++;
   return true;
}

static void op_draw_signal(void *ud, uint64_t value)
{
   (void)ud;
   TEST_CHECK(value == (uint64_t)retro_atomic_load_acquire_size(&s_drawn_fence) + 1);
   retro_atomic_store_release_size(&s_drawn_fence, (size_t)value);
}

static void op_draw_wait(void *ud, uint64_t value)
{
   (void)ud;
   /* never for a value the frontend's side has not signalled */
   TEST_CHECK((uint64_t)retro_atomic_load_acquire_size(&s_shown_fence) >= value);
   s_draw_waited = value;
}

/* Now and then the GPU is behind */
static bool op_draw_past(void *ud, uint64_t value)
{
   (void)ud;
   s_draw_asked = value;
   return (value & 3) != 0;
}

static bool op_show_open(void *ud, unsigned slot)
{
   (void)ud;
   if (s_fail_open)
   {
      s_fail_open = 0;
      return false;
   }
   s_tex[slot].opened    = s_tex[slot].made;
   s_tex[slot].opened_on = s_device;
   s_opens++;
   return true;
}

static void op_show_wait(void *ud, uint64_t value)
{
   (void)ud;
   TEST_CHECK((uint64_t)retro_atomic_load_acquire_size(&s_drawn_fence) >= value);
   s_show_waited = value;
}

static void op_show_signal(void *ud, uint64_t value)
{
   (void)ud;
   TEST_CHECK(value == (uint64_t)retro_atomic_load_acquire_size(&s_shown_fence) + 1);
   /* the slot shown so far: its reads end here */
   TEST_CHECK(s_show_slot >= 0);
   if (s_show_slot >= 0)
      s_tex[s_show_slot].shown = value;
   retro_atomic_store_release_size(&s_shown_fence, (size_t)value);
}

static void *renderer(void *arg)
{
   int frame;
   (void)arg;
   for (frame = 1; frame <= FRAMES; frame++)
   {
      /* the size changes now and then */
      int width = 16 + ((frame / 997) % 3) * 16;
      int slot  = lr_d3d11_frames_draw_slot(width, 8);
      struct fake_texture *t;
      int i;

      TEST_CHECK(slot >= 0 && slot < LR_D3D11_FRAMES_SLOTS);
      if (slot < 0)
         break;
      t = &s_tex[slot];
      TEST_CHECK(t->width == width);

      /* The frontend has shown this one since the renderer last drew into
       * it: the renderer's context was told to wait for the end of its
       * reads, unless they are over */
      if (t->shown)
      {
         TEST_CHECK(s_draw_asked == t->shown);
         TEST_CHECK((s_draw_waited == t->shown) == !(t->shown & 3));
         t->shown = 0;
      }

      for (i = 0; i < CELLS; i++)
         t->cells[i] = -frame;
      for (i = 0; i < CELLS; i++)
         t->cells[i] = frame;

      lr_d3d11_frames_publish();
      if (!(frame & 15))
         sched_yield();
   }
   retro_atomic_store_release_int(&s_done, 1);
   return NULL;
}

int main(void)
{
   static const struct lr_d3d11_frames_ops ops = {
      op_draw_make, op_draw_signal, op_draw_wait, op_draw_past,
      op_show_open, op_show_wait, op_show_signal
   };
   pthread_t thread;
   int last = 0, shown = 0, refused = 0, width = 0, height = 0;
   int round;

   for (round = 0; round < 3; round++)
   {
      /* the last time the frontend says that it is done with each: nobody
       * signals, and nobody waits */
      const int says = round == 2;
      int finished = 0;
      /* one texture at the frontend at a time, then three */
      unsigned holders = round ? 3 : 1;
      unsigned h;

      for (h = 0; h < LR_D3D11_FRAMES_HOLDERS; h++)
         s_show_slots[h] = -1;
      s_holder = 0;

      lr_d3d11_frames_set_ops(&ops, NULL);
      TEST_CHECK(lr_d3d11_frames_take(&width, &height) == -1);

      pthread_create(&thread, NULL, renderer, NULL);
      while (finished < 4)
      {
         int slot;

         /* more after the renderer has ended: its last frames */
         if (retro_atomic_load_acquire_int(&s_done))
            finished++;

         /* The frontend made its driver anew, with the renderer at work: it
          * is past all it had, and has none of it open */
         if (shown && !(shown % 211) && s_devices != (unsigned)shown)
         {
            s_devices = (unsigned)shown;
            s_device++;
            lr_d3d11_frames_show_again();
            for (h = 0; h < LR_D3D11_FRAMES_HOLDERS; h++)
               s_show_slots[h] = -1;
         }

         /* now and then the texture cannot be opened */
         if (shown == 500 && !refused)
            s_fail_open = 1;

         if (says)
            lr_d3d11_frames_done(s_holder);
         slot = holders == 1 ? lr_d3d11_frames_take(&width, &height)
            : lr_d3d11_frames_take_for(s_holder, &width, &height);
         if (slot == -1)
         {
            sched_yield();
            continue;
         }
         if (slot == -2)
         {
            /* only when a texture was to be opened and could not be */
            refused++;
            s_show_slot = -1;
            continue;
         }

         TEST_CHECK(slot >= 0 && slot < LR_D3D11_FRAMES_SLOTS);
         {
            const struct fake_texture *t = &s_tex[slot];
            int frame = t->cells[0];
            int i;

            TEST_CHECK(t->opened == t->made && t->opened_on == s_device);
            TEST_CHECK(width == t->width && height == 8);
            TEST_CHECK(frame > last);
            for (i = 0; i < CELLS; i++)
               TEST_CHECK(t->cells[i] == frame);
            /* the frontend's context waits for exactly this frame */
            TEST_CHECK(s_show_waited == (uint64_t)frame);
            last = frame;
            shown++;
         }
         s_show_slot = slot;

         /* What the other holders have is still whole, each its own frame,
          * while the renderer draws on: it is in none of them */
         for (h = 0; h < holders; h++)
         {
            const struct fake_texture *t;
            int i, frame;
            if (s_show_slots[h] < 0)
               continue;
            TEST_CHECK(h == s_holder || s_show_slots[h] != slot);
            t     = &s_tex[s_show_slots[h]];
            frame = t->cells[0];
            TEST_CHECK(frame > 0);
            for (i = 0; i < CELLS; i++)
               TEST_CHECK(t->cells[i] == frame);
         }
         s_holder = (s_holder + 1) % holders;
      }
      pthread_join(thread, NULL);

      /* the last frame drawn is the last shown */
      TEST_CHECK(last == FRAMES);
      TEST_CHECK(!says || (!s_draw_waited && !retro_atomic_load_acquire_size(&s_shown_fence)));
      TEST_CHECK(lr_d3d11_frames_take(&width, &height) == -1);

      /* and over again from the start */
      lr_d3d11_frames_reset();
      memset(s_tex, 0, sizeof(s_tex));
      retro_atomic_store_release_size(&s_drawn_fence, 0);
      retro_atomic_store_release_size(&s_shown_fence, 0);
      retro_atomic_store_release_int(&s_done, 0);
      s_draw_waited = s_draw_asked = s_show_waited = 0;
      s_show_slot   = -1;
      last          = 0;
   }

   TEST_CHECK(refused == 1);
   TEST_CHECK(shown >= 100);
   /* four textures, made again at each of the sizes that came round */
   TEST_CHECK(s_makes >= 6 && s_opens >= 6);
   TEST_CHECK(s_device ? s_opens <= s_makes + s_device * LR_D3D11_FRAMES_SLOTS : s_opens <= s_makes);
   TEST_CHECK(s_device >= 1);

   printf("test_d3d11_frames: %d frames shown of %d drawn, each whole and after its fence; %u textures made, %u opened on %u devices, %d refused: %s\n",
         shown, FRAMES * 3, s_makes, s_opens, s_device + 1, refused, test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
