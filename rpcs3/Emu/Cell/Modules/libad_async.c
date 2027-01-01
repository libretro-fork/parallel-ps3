/* libad_async: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info libad_async_functions[] =
{
   HLE_TODO(sceAdAsyncOpenContext, ""),
   HLE_TODO(sceAdAsyncConnectContext, ""),
   HLE_TODO(sceAdAsyncSpaceOpen, ""),
   HLE_TODO(sceAdAsyncFlushReports, ""),
   HLE_TODO(sceAdAsyncSpaceClose, ""),
   HLE_TODO(sceAdAsyncCloseContext, "")
};

HLE_MODULE(libad_async, libad_async_functions);
