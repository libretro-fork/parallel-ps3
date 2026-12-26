/* Frames that lack something (Emu/RSX/Common/rsx_frames_lack.c):
 *
 * - one a draw was left out of is not shown, the next is;
 * - nor is one made of its picture, in the same frame, the next, or through
 *   others; as Dark Souls does, two frames of one scene, for as long as
 *   something is missing;
 * - pictures that go into the next one for ever do not pass it on for ever;
 * - six at the most are held one after another, and all are shown then;
 * - more pictures than there is room for lose none that are there. */

#include "../../Emu/RSX/Common/rsx_frames_lack.h"
#include "test_common.h"

#define SCENE  0xc0b10000u
#define DEPTH  0xc1000000u
#define BLUR   0xc2000000u
#define FIRST  0xc0390000u
#define SECOND 0xc0750000u

static struct rsx_frames_lack s_lack;

static void read_into(uint32_t from, uint32_t to)
{
   if (rsx_frames_lack_recent(&s_lack))
      rsx_frames_lack_pass(&s_lack, rsx_frames_lack_since(&s_lack, from), &to, 1);
}

static bool flip(unsigned buffer)
{
   rsx_frames_lack_ended(&s_lack, buffer);
   return rsx_frames_lack_shown(&s_lack, buffer);
}

int main(void)
{
   const uint32_t scene[2] = { SCENE, DEPTH };
   uint32_t many[100];
   unsigned i, shown = 0;

   /* Nothing left out */
   TEST_CHECK(!rsx_frames_lack_recent(&s_lack));
   for (i = 0; i < 100; i++)
   {
      TEST_CHECK(!rsx_frames_lack_since(&s_lack, SCENE));
      read_into(SCENE, FIRST);
      TEST_CHECK(flip(i & 1));
   }
   TEST_CHECK(!rsx_frames_lack_recent(&s_lack) && !s_lack.lack_count);

   /* One draw, then a frame that has all */
   rsx_frames_lack_left_out(&s_lack, scene, 2);
   TEST_CHECK(rsx_frames_lack_recent(&s_lack) && rsx_frames_lack_since(&s_lack, DEPTH));
   TEST_CHECK(!rsx_frames_lack_since(&s_lack, BLUR) && !rsx_frames_lack_since(&s_lack, 0));
   TEST_CHECK(!flip(0));
   TEST_CHECK(flip(1));
   TEST_CHECK(flip(0));
   TEST_CHECK(!rsx_frames_lack_recent(&s_lack));

   /* A scene, a frame of it, and another of it with one draw */
   for (i = 0; i < 2; i++)
   {
      rsx_frames_lack_left_out(&s_lack, scene, 2);
      read_into(SCENE, FIRST);
      TEST_CHECK(rsx_frames_lack_since(&s_lack, FIRST));
      TEST_CHECK(!flip(0));
      read_into(SCENE, BLUR);
      read_into(BLUR, SECOND);
      TEST_CHECK(!flip(1));
   }
   /* all is there: the scene is made anew, of nothing that lacked it */
   read_into(SCENE, FIRST);
   TEST_CHECK(flip(0));
   read_into(SCENE, SECOND);
   TEST_CHECK(flip(1));
   TEST_CHECK(!s_lack.lack_count);

   /* Each picture into the next */
   rsx_frames_lack_left_out(&s_lack, scene, 2);
   read_into(SCENE, BLUR);
   TEST_CHECK(!flip(0));
   read_into(BLUR, SCENE);
   read_into(SCENE, BLUR);
   TEST_CHECK(!flip(1));
   for (i = 0; i < 10; i++)
   {
      read_into(BLUR, SCENE);
      read_into(SCENE, BLUR);
      TEST_CHECK(flip(i & 1));
   }

   /* Six, then all, and six again after one that has all */
   for (i = 0; i < 50; i++)
   {
      rsx_frames_lack_left_out(&s_lack, scene, 2);
      TEST_CHECK(flip(i & 1) == (i >= RSX_FRAMES_LACK_HELD));
   }
   TEST_CHECK(flip(0));
   rsx_frames_lack_left_out(&s_lack, scene, 2);
   TEST_CHECK(!flip(0));
   TEST_CHECK(flip(1));

   /* A buffer that is shown again is what it was; one that is none of them */
   rsx_frames_lack_left_out(&s_lack, scene, 2);
   TEST_CHECK(!flip(3));
   TEST_CHECK(rsx_frames_lack_shown(&s_lack, 2));
   TEST_CHECK(!rsx_frames_lack_shown(&s_lack, 3));
   TEST_CHECK(rsx_frames_lack_shown(&s_lack, 32) && rsx_frames_lack_shown(&s_lack, 0xffffffffu));
   rsx_frames_lack_ended(&s_lack, 0xffffffffu);

   /* Too many */
   for (i = 0; i < 100; i++)
      many[i] = 0x1000u * (i + 1);
   rsx_frames_lack_left_out(&s_lack, many, 100);
   for (i = 0; i < 100; i++)
      shown += rsx_frames_lack_since(&s_lack, many[i]) != 0;
   TEST_CHECK(shown == RSX_FRAMES_LACK_PICTURES);
   TEST_CHECK(!flip(0));

   if (test_failures)
      return 1;
   printf("PASS: test_rsx_frames_lack\n");
   return 0;
}
