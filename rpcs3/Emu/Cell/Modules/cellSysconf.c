/* cellSysconf: the console's own settings, opened from a game. None are
 * shown; the game is told that they were closed again. C89. */

#include "../hle_module.h"

#define SYSCONF_ERROR_PARAM 0x8002bb01u

static uint64_t cellSysconfOpen(const struct hle_caller *call)
{
   hle_sysutil_finish(HLE_ARG32(call, 1), HLE_ARG32(call, 2));
   return 0;
}

static uint64_t cellSysconfBtGetDeviceList(const struct hle_caller *call)
{
   return HLE_ARG32(call, 0) ? 0 : HLE_RESULT(SYSCONF_ERROR_PARAM);
}

static const struct hle_function_info cellSysconfOpen_functions[] =
{
   HLE_TODO(cellSysconfAbort, ""),
   HLE_FUNC(cellSysconfOpen, "type=%1u, func=*0x%2x, userdata=*0x%3x, extparam=*0x%4x, id=%5u", HLE_LOG_TODO)
};

static const struct hle_function_info cellSysconfExtUtility_functions[] =
{
   HLE_FUNC(cellSysconfBtGetDeviceList, "deviceList=*0x%1x", HLE_LOG_TODO)
};

HLE_MODULE_PART(cellSysutil, cellSysconfOpen, cellSysconfOpen_functions);
HLE_MODULE(cellSysconfExtUtility, cellSysconfExtUtility_functions);
