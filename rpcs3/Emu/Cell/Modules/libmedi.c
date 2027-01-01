/* libmedi: a library of the console's, most of which is not there yet. C89. */

#include "../hle_module.h"

static const struct hle_function_info libmedi_functions[] =
{
   HLE_TODO(cellMediatorCloseContext, ""),
   HLE_TODO(cellMediatorCreateContext, ""),
   HLE_TODO(cellMediatorFlushCache, ""),
   HLE_TODO(cellMediatorGetProviderUrl, ""),
   HLE_TODO(cellMediatorGetSignatureLength, ""),
   HLE_TODO(cellMediatorGetStatus, ""),
   HLE_TODO(cellMediatorGetUserInfo, ""),
   HLE_TODO(cellMediatorPostReports, ""),
   HLE_TODO(cellMediatorReliablePostReports, ""),
   HLE_TODO(cellMediatorSign, "")
};

HLE_MODULE(libmedi, libmedi_functions);
