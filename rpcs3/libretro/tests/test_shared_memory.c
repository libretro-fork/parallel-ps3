/* The megabytes the RSX was given (Emu/RSX/Common/shared_memory.c):
 *
 * - none at first, below the addresses it reaches without the IO map; all
 *   from there on;
 * - one that is given is, whole, and its neighbours are not;
 * - a reservation takes the RSX's lock there and nowhere else, never with
 *   the setting off, and never in the RSX's own memory. */

#include "../../Emu/RSX/Common/shared_memory.h"
#include "test_common.h"

int main(void)
{
   uint32_t mb;

   for (mb = 0; mb < 4096; mb++)
   {
      TEST_CHECK(rsx_shared_memory_has(mb << 20) == (mb >= 0x400));
      TEST_CHECK(rsx_shared_memory_locks(true, mb << 20) == (mb >= 0x400 && mb < 0xc00));
      TEST_CHECK(!rsx_shared_memory_locks(false, mb << 20));
   }

   rsx_shared_memory_give(0x37400000u);
   rsx_shared_memory_give(0x3ff00000u);
   rsx_shared_memory_give(0x40000000u); /* past the table */
   rsx_shared_memory_give(0xfff00000u);
   TEST_CHECK(rsx_shared_memory_has(0x37400000u));
   TEST_CHECK(rsx_shared_memory_has(0x374fff80u));
   TEST_CHECK(rsx_shared_memory_locks(true, 0x374ff100u));
   TEST_CHECK(!rsx_shared_memory_locks(false, 0x374ff100u));
   TEST_CHECK(!rsx_shared_memory_has(0x373fff80u));
   TEST_CHECK(!rsx_shared_memory_has(0x37500000u));
   TEST_CHECK(rsx_shared_memory_has(0x3fffff80u));
   TEST_CHECK(!rsx_shared_memory_has(0x3fefff80u));

   if (test_failures)
      return 1;
   printf("PASS: test_shared_memory\n");
   return 0;
}
