/* libad_core: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info libad_core_functions[] =
{
   HLE_TODO(sceAdOpenContext, ""),
   HLE_TODO(sceAdFlushReports, ""),
   HLE_TODO(sceAdGetAssetInfo, ""),
   HLE_TODO(sceAdCloseContext, ""),
   HLE_TODO(sceAdGetSpaceInfo, ""),
   HLE_TODO(sceAdGetConnectionInfo, ""),
   HLE_TODO(sceAdConnectContext, "")
};

HLE_MODULE(libad_core, libad_core_functions);
