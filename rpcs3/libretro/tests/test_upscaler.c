/* The frontend's temporal upscaler between the two threads
 * (libretro_upscaler.c): what the frontend asks reaches the renderer's
 * side as it was last answered, and not at all once the frontend answers
 * no or the interface is gone; the jitter is a part of a pixel each way,
 * comes back after as many frames as the enlargement calls for, and is
 * spread over the pixel; a slot's inputs are handed over with the slot and
 * a slot without any hands nothing. */

#include <stdio.h>
#include <string.h>

#include "../libretro_upscaler.h"
#include "test_common.h"

static bool front_on;
static unsigned front_width, front_calls, front_sets;
static struct retro_hw_upscaler_inputs front_got;

static bool front_request(void *handle, struct retro_hw_upscaler_request *request)
{
   (void)handle;
   front_calls++;
   if (!front_on)
      return false;
   request->output_width  = front_width;
   request->output_height = front_width * 9 / 16;
   request->render_width  = 1280;
   request->render_height = 720;
   return true;
}

static void front_inputs(void *handle, const struct retro_hw_upscaler_inputs *inputs)
{
   (void)handle;
   front_sets++;
   front_got = *inputs;
}

/* The frames that have ended and are not shown yet, against a list of them:
 * a frame gets what was left where it ended, whatever ended since */
static void held(void)
{
   struct lr_upscaler_held sets[LR_UPSCALER_HELD];
   uint32_t queue[LR_UPSCALER_HELD][2];
   unsigned queued = 0, round, frame = 0, seed = 1;

   memset(sets, 0, sizeof(sets));
   TEST_CHECK(lr_upscaler_take(sets, 0) == -1);

   for (round = 0; round < 100000; round++)
   {
      seed = seed * 1664525u + 1013904223u;
      if (queued < LR_UPSCALER_HELD && (!queued || (seed >> 16) & 1))
      {
         const uint32_t buffer = frame % (LR_UPSCALER_HELD + 1);
         unsigned set;
         TEST_CHECK(!lr_upscaler_holds(sets, buffer));
         set = lr_upscaler_hold(sets, buffer);
         TEST_CHECK(set < LR_UPSCALER_HELD && !sets[set].held_inputs.motion_vectors.image);
         sets[set].held_inputs.motion_vectors.image = ++frame;
         queue[queued][0]   = buffer;
         queue[queued++][1] = frame;
         TEST_CHECK(lr_upscaler_holds(sets, buffer));
      }
      else
      {
         /* now and then one is never shown */
         const unsigned at = queued > 1 && !((seed >> 20) & 7) ? 1 : 0;
         const int set     = lr_upscaler_take(sets, queue[at][0]);
         TEST_CHECK(set >= 0 && sets[set].held_inputs.motion_vectors.image == queue[at][1]);
         queued -= at + 1;
         memmove(queue, queue + at + 1, queued * sizeof(queue[0]));
      }
   }

   /* more than there are sets for: the oldest goes */
   memset(sets, 0, sizeof(sets));
   for (round = 0; round <= LR_UPSCALER_HELD; round++)
      sets[lr_upscaler_hold(sets, round)].held_inputs.motion_vectors.image = round + 1;
   TEST_CHECK(!lr_upscaler_holds(sets, 0) && lr_upscaler_take(sets, 0) == -1);
   for (round = 1; round <= LR_UPSCALER_HELD; round++)
   {
      const int set = lr_upscaler_take(sets, round);
      TEST_CHECK(set >= 0 && sets[set].held_inputs.motion_vectors.image == round + 1);
   }
}

int main(void)
{
   struct retro_hw_render_upscaler_interface iface;
   struct retro_hw_upscaler_request request;
   struct retro_hw_upscaler_inputs inputs;
   float x, y, x0, y0, sum_x = 0.0f, sum_y = 0.0f;
   unsigned i;

   memset(&iface, 0, sizeof(iface));
   iface.interface_version = RETRO_HW_RENDER_UPSCALER_INTERFACE_VERSION;
   iface.get_request       = front_request;
   iface.set_inputs        = front_inputs;

   /* no interface: nothing is wanted */
   lr_upscaler_poll();
   TEST_CHECK(!lr_upscaler_wanted(&request));

   TEST_CHECK(!lr_upscaler_there());
   lr_upscaler_set_interface(&iface);
   lr_upscaler_poll();
   TEST_CHECK(!lr_upscaler_wanted(&request));
   /* there, though it takes no frames yet */
   TEST_CHECK(lr_upscaler_there());

   front_on    = true;
   front_width = 2560;
   TEST_CHECK(!lr_upscaler_wanted(&request));
   front_calls = 0;
   lr_upscaler_poll();
   TEST_CHECK(lr_upscaler_wanted(&request));
   TEST_CHECK(request.output_width == 2560 && request.output_height == 1440 && request.render_width == 1280);

   /* another size */
   front_width = 3840;
   lr_upscaler_poll();
   TEST_CHECK(lr_upscaler_wanted(&request) && request.output_width == 3840 && request.output_height == 2160);

   /* turned off, and on again */
   front_on = false;
   lr_upscaler_poll();
   TEST_CHECK(!lr_upscaler_wanted(&request));
   front_on = true;
   lr_upscaler_poll();
   TEST_CHECK(lr_upscaler_wanted(&request) && request.output_width == 3840);
   TEST_CHECK(front_calls == 4);

   /* the jitter: within the pixel, over it evenly, and back after 8
    * frames at one size, 32 at twice, 64 at most */
   for (i = 0; i < 64; i++)
   {
      lr_upscaler_jitter(i, 1280, 3840, &x, &y);
      TEST_CHECK(x >= -0.5f && x <= 0.5f && y >= -0.5f && y <= 0.5f);
      sum_x += x;
      sum_y += y;
   }
   TEST_CHECK(sum_x > -2.0f && sum_x < 2.0f && sum_y > -2.0f && sum_y < 2.0f);
   lr_upscaler_jitter(3, 1280, 1280, &x0, &y0);
   lr_upscaler_jitter(3 + 8, 1280, 1280, &x, &y);
   TEST_CHECK(x == x0 && y == y0);
   lr_upscaler_jitter(3 + 4, 1280, 1280, &x, &y);
   TEST_CHECK(x != x0 || y != y0);
   lr_upscaler_jitter(5, 1280, 2560, &x0, &y0);
   lr_upscaler_jitter(5 + 32, 1280, 2560, &x, &y);
   TEST_CHECK(x == x0 && y == y0);
   lr_upscaler_jitter(5 + 16, 1280, 2560, &x, &y);
   TEST_CHECK(x != x0 || y != y0);
   lr_upscaler_jitter(7, 1280, 7680, &x0, &y0);
   lr_upscaler_jitter(7 + 64, 1280, 7680, &x, &y);
   TEST_CHECK(x == x0 && y == y0);

   /* a slot's inputs go with the slot */
   memset(&inputs, 0, sizeof(inputs));
   inputs.jitter_x = 0.25f;
   inputs.motion_vectors.image = 77;
   lr_upscaler_slot_inputs(3, &inputs);
   lr_upscaler_present(2);
   TEST_CHECK(front_sets == 0);
   lr_upscaler_present(3);
   TEST_CHECK(front_sets == 1 && front_got.jitter_x == 0.25f && front_got.motion_vectors.image == 77);
   lr_upscaler_slot_inputs(3, NULL);
   lr_upscaler_present(3);
   TEST_CHECK(front_sets == 1);
   lr_upscaler_present(-1);
   lr_upscaler_present(LR_UPSCALER_SLOTS);
   lr_upscaler_slot_inputs(LR_UPSCALER_SLOTS, &inputs);
   TEST_CHECK(front_sets == 1);

   /* the context goes */
   lr_upscaler_slot_inputs(3, &inputs);
   lr_upscaler_set_interface(NULL);
   lr_upscaler_present(3);
   TEST_CHECK(front_sets == 1);
   TEST_CHECK(!lr_upscaler_wanted(&request) && !lr_upscaler_there());

   /* the scale is the user's again */
   TEST_CHECK(lr_upscaler_scale(1280, 720, 150) == 150);

   /* an interface without its functions is none */
   iface.set_inputs = NULL;
   lr_upscaler_set_interface(&iface);
   lr_upscaler_poll();
   TEST_CHECK(!lr_upscaler_wanted(&request));

   held();

   printf("test_upscaler: %s\n", test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
