/* cellSysutilAp: a library of the console's, most of which is not there yet. C89. */

#include "../hle_module.h"

static uint64_t cellSysutilApGetRequiredMemSize(const struct hle_caller *call)
{
   (void)call;
   return 1024 * 1024;
}

static const struct hle_function_info cellSysutilAp_functions[] =
{
   HLE_FUNC(cellSysutilApGetRequiredMemSize, "", HLE_LOG_TRACE),
   HLE_TODO(cellSysutilApOn, "pParam=*0x%1x, container=0x%2x"),
   HLE_TODO(cellSysutilApOff, "")
};

HLE_MODULE(cellSysutilAp, cellSysutilAp_functions);
