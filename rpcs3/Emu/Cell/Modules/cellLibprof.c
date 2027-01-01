/* cellLibprof: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info cellLibprof_functions[] =
{
   HLE_TODO(cellUserTraceInit, ""),
   HLE_TODO(cellUserTraceRegister, ""),
   HLE_TODO(cellUserTraceUnregister, ""),
   HLE_TODO(cellUserTraceTerminate, "")
};

HLE_MODULE(cellLibprof, cellLibprof_functions);
