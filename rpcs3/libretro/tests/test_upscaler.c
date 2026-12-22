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

   TEST_CHECK(!lr_upscaler_asked());
   lr_upscaler_set_interface(&iface);
   lr_upscaler_poll();
   TEST_CHECK(!lr_upscaler_wanted(&request));
   TEST_CHECK(!lr_upscaler_asked());

   front_on    = true;
   front_width = 2560;
   /* asked on the spot, whatever was last polled */
   TEST_CHECK(lr_upscaler_asked());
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
   TEST_CHECK(!lr_upscaler_wanted(&request));

   /* an interface without its functions is none */
   iface.set_inputs = NULL;
   lr_upscaler_set_interface(&iface);
   lr_upscaler_poll();
   TEST_CHECK(!lr_upscaler_wanted(&request));

   printf("test_upscaler: %s\n", test_failures ? "FAIL" : "ok");
   return test_failures ? 1 : 0;
}
