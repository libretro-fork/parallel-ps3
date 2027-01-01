/* A library's word to the game that what it asked for is done
 * (hle_module.h). C89. */

#include "hle_module.h"

/* args: the game's function, its userdata */
static int32_t hle_finish(struct ppu_thread *thread, const uint64_t *args)
{
   uint64_t told[2];
   told[0] = 0;
   told[1] = args[1];
   hle_guest_call(thread, (uint32_t)args[0], told, 2);
   return 0;
}

void hle_sysutil_finish(uint32_t func, uint32_t userdata)
{
   uint64_t args[2];
   args[0] = func;
   args[1] = userdata;
   hle_sysutil_callback(hle_finish, args, 2);
}
