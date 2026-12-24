/* The frontend's temporal upscaler: see libretro_upscaler.h. C89. */

#include <string.h>

#include <retro_atomic.h>

#include "libretro_upscaler.h"

static const struct retro_hw_render_upscaler_interface *lr_upscaler_iface;
/* that there is one, for the threads that make programs */
static retro_atomic_int_t lr_upscaler_set;

/* What the frontend last answered, written by one thread and read by the
 * other: the count is odd while it is being written, and a reader that
 * finds it changed reads again */
static retro_atomic_int_t lr_upscaler_count;
static retro_atomic_int_t lr_upscaler_on;
static retro_atomic_int_t lr_upscaler_words[8];

static struct retro_hw_upscaler_inputs lr_upscaler_inputs[LR_UPSCALER_SLOTS];
static bool lr_upscaler_inputs_there[LR_UPSCALER_SLOTS];

void lr_upscaler_set_interface(const struct retro_hw_render_upscaler_interface *iface)
{
   lr_upscaler_iface = (iface && iface->interface_version >= 1 && iface->get_request && iface->set_inputs)
      ? iface : NULL;
   retro_atomic_store_release_int(&lr_upscaler_set, lr_upscaler_iface != NULL);
   if (!lr_upscaler_iface)
      retro_atomic_store_release_int(&lr_upscaler_on, 0);
}

void lr_upscaler_poll(void)
{
   struct retro_hw_upscaler_request request;
   const struct retro_hw_render_upscaler_interface *iface = lr_upscaler_iface;
   int count;

   memset(&request, 0, sizeof(request));
   if (!iface || !iface->get_request(iface->handle, &request) || !request.output_width || !request.output_height)
   {
      if (retro_atomic_load_acquire_int(&lr_upscaler_on))
         retro_atomic_store_release_int(&lr_upscaler_on, 0);
      return;
   }

   /* most runs it is what it was: nothing is written */
   if (     retro_atomic_load_acquire_int(&lr_upscaler_on)
         && (unsigned)retro_atomic_load_acquire_int(&lr_upscaler_words[0]) == request.output_width
         && (unsigned)retro_atomic_load_acquire_int(&lr_upscaler_words[1]) == request.output_height
         && (unsigned)retro_atomic_load_acquire_int(&lr_upscaler_words[2]) == request.render_width
         && (unsigned)retro_atomic_load_acquire_int(&lr_upscaler_words[3]) == request.render_height)
      return;

   count = retro_atomic_load_acquire_int(&lr_upscaler_count);
   retro_atomic_store_release_int(&lr_upscaler_count, count + 1);
   retro_atomic_store_release_int(&lr_upscaler_words[0], (int)request.output_width);
   retro_atomic_store_release_int(&lr_upscaler_words[1], (int)request.output_height);
   retro_atomic_store_release_int(&lr_upscaler_words[2], (int)request.render_width);
   retro_atomic_store_release_int(&lr_upscaler_words[3], (int)request.render_height);
   retro_atomic_store_release_int(&lr_upscaler_words[4], (int)request.min_render_width);
   retro_atomic_store_release_int(&lr_upscaler_words[5], (int)request.min_render_height);
   retro_atomic_store_release_int(&lr_upscaler_words[6], (int)request.max_render_width);
   retro_atomic_store_release_int(&lr_upscaler_words[7], (int)request.max_render_height);
   retro_atomic_store_release_int(&lr_upscaler_count, count + 2);
   retro_atomic_store_release_int(&lr_upscaler_on, 1);
}

bool lr_upscaler_there(void)
{
   return retro_atomic_load_acquire_int(&lr_upscaler_set) != 0;
}

bool lr_upscaler_wanted(struct retro_hw_upscaler_request *request)
{
   /* the renderer's thread's own */
   static struct retro_hw_upscaler_request last;
   unsigned tries;

   if (!retro_atomic_load_acquire_int(&lr_upscaler_on))
      return false;
   for (tries = 0; tries < 4; tries++)
   {
      int count = retro_atomic_load_acquire_int(&lr_upscaler_count);
      if (count & 1)
         continue;
      memset(request, 0, sizeof(*request));
      request->output_width      = (unsigned)retro_atomic_load_acquire_int(&lr_upscaler_words[0]);
      request->output_height     = (unsigned)retro_atomic_load_acquire_int(&lr_upscaler_words[1]);
      request->render_width      = (unsigned)retro_atomic_load_acquire_int(&lr_upscaler_words[2]);
      request->render_height     = (unsigned)retro_atomic_load_acquire_int(&lr_upscaler_words[3]);
      request->min_render_width  = (unsigned)retro_atomic_load_acquire_int(&lr_upscaler_words[4]);
      request->min_render_height = (unsigned)retro_atomic_load_acquire_int(&lr_upscaler_words[5]);
      request->max_render_width  = (unsigned)retro_atomic_load_acquire_int(&lr_upscaler_words[6]);
      request->max_render_height = (unsigned)retro_atomic_load_acquire_int(&lr_upscaler_words[7]);
      if (retro_atomic_load_acquire_int(&lr_upscaler_count) == count)
      {
         last = *request;
         return true;
      }
   }
   /* being written all the while: as it was, for this frame */
   *request = last;
   return last.output_width != 0;
}

/* The percent of size nearest below wanted, that still is min at least */
static unsigned lr_upscaler_percent(unsigned size, unsigned wanted, unsigned least)
{
   unsigned percent = (unsigned)((uint64_t)wanted * 100 / size);
   if ((uint64_t)size * percent < (uint64_t)least * 100)
      percent++;
   return percent;
}

unsigned lr_upscaler_scale(unsigned width, unsigned height, unsigned percent)
{
   struct retro_hw_upscaler_request request;
   unsigned across, down;

   if (!width || !height || !lr_upscaler_wanted(&request) || !request.render_width || !request.render_height)
      return percent;
   across = lr_upscaler_percent(width, request.render_width, request.min_render_width);
   down   = lr_upscaler_percent(height, request.render_height, request.min_render_height);
   /* a picture of other proportions than the screen: all of it fits */
   if (down < across)
      across = down;
   /* what the renderers draw at */
   if (across < 25)
      across = 25;
   if (across > 800)
      across = 800;
   return across;
}

bool lr_upscaler_takes(const struct retro_hw_upscaler_request *request, unsigned width, unsigned height)
{
   return width >= request->min_render_width && height >= request->min_render_height
      && (!request->max_render_width || width <= request->max_render_width)
      && (!request->max_render_height || height <= request->max_render_height);
}

static float lr_upscaler_halton(unsigned index, unsigned base)
{
   float r = 0.0f, f = 1.0f;
   for (index++; index > 0; index /= base)
   {
      f /= (float)base;
      r += f * (float)(index % base);
   }
   return r;
}

void lr_upscaler_jitter(unsigned frame, unsigned render_width, unsigned output_width, float *x, float *y)
{
   /* eight places for a picture shown as large as it is drawn, more the
    * more it is enlarged: 8 * (output / render) squared, to 64 */
   unsigned phase = 8;
   if (render_width && output_width > render_width)
   {
      float ratio = (float)output_width / (float)render_width;
      phase = (unsigned)(8.0f * ratio * ratio + 0.999f);
      if (phase < 8)
         phase = 8;
      if (phase > 64)
         phase = 64;
   }
   frame %= phase;
   *x = lr_upscaler_halton(frame, 2) - 0.5f;
   *y = lr_upscaler_halton(frame, 3) - 0.5f;
}

void lr_upscaler_slot_inputs(int slot, const struct retro_hw_upscaler_inputs *inputs)
{
   if (slot < 0 || slot >= LR_UPSCALER_SLOTS)
      return;
   if (inputs)
      lr_upscaler_inputs[slot] = *inputs;
   lr_upscaler_inputs_there[slot] = inputs != NULL;
}

void lr_upscaler_present(int slot)
{
   const struct retro_hw_render_upscaler_interface *iface = lr_upscaler_iface;
   if (!iface || slot < 0 || slot >= LR_UPSCALER_SLOTS || !lr_upscaler_inputs_there[slot])
      return;
   iface->set_inputs(iface->handle, &lr_upscaler_inputs[slot]);
}

unsigned lr_upscaler_hold(struct lr_upscaler_held *held, uint32_t buffer)
{
   unsigned i;
   unsigned set   = 0;
   uint32_t order = 0;

   for (i = 0; i < LR_UPSCALER_HELD; i++)
   {
      if (held[i].held_used && (!order || (int32_t)(held[i].held_order - order) > 0))
         order = held[i].held_order;
      /* free before used, then the oldest */
      if (held[set].held_used && (!held[i].held_used || (int32_t)(held[i].held_order - held[set].held_order) < 0))
         set = i;
   }

   if (!++order)
      order = 1;

   memset(&held[set].held_inputs, 0, sizeof(held[set].held_inputs));
   held[set].held_buffer = buffer;
   held[set].held_order  = order;
   held[set].held_used   = true;
   return set;
}

bool lr_upscaler_holds(const struct lr_upscaler_held *held, uint32_t buffer)
{
   unsigned i;
   for (i = 0; i < LR_UPSCALER_HELD; i++)
      if (held[i].held_used && held[i].held_buffer == buffer)
         return true;
   return false;
}

int lr_upscaler_take(struct lr_upscaler_held *held, uint32_t buffer)
{
   unsigned i;
   int set = -1;

   /* the first that ended, of those with that buffer */
   for (i = 0; i < LR_UPSCALER_HELD; i++)
      if (     held[i].held_used && held[i].held_buffer == buffer
            && (set < 0 || (int32_t)(held[i].held_order - held[set].held_order) < 0))
         set = (int)i;

   if (set < 0)
      return -1;

   for (i = 0; i < LR_UPSCALER_HELD; i++)
      if ((int32_t)(held[i].held_order - held[set].held_order) <= 0)
         held[i].held_used = false;
   return set;
}
