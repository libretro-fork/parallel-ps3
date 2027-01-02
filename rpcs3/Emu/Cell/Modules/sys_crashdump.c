/* sys_crashdump: where a game wants things noted should it crash, of which
 * nothing is kept. C89. */

#include "../hle_module.h"

#define CRASHDUMP_EINVAL   0x80010002u
#define CRASHDUMP_LOG_AREA 127u   /* the highest there is */

static uint64_t crashdump_check(const struct hle_caller *call)
{
   return (HLE_ARG32(call, 0) & 0xff) > CRASHDUMP_LOG_AREA || !HLE_ARG32(call, 1) ? HLE_RESULT(CRASHDUMP_EINVAL) : 0;
}

static const struct hle_function_info sys_crashdump_functions[] =
{
   { "sys_crash_dump_get_user_log_area", "index=%1bu, entry=*0x%2x", crashdump_check, 0, 0, 0, HLE_LOG_TODO, 0 },
   { "sys_crash_dump_set_user_log_area", "index=%1bu, new_entry=*0x%2x", crashdump_check, 0, 0, 0, HLE_LOG_TODO, 0 }
};

HLE_MODULE(sys_crashdump, sys_crashdump_functions);
