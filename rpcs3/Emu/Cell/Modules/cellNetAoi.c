/* cellNetAoi: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info cellNetAoi_functions[] =
{
   HLE_TODO(cellNetAoiDeletePeer, ""),
   HLE_TODO(cellNetAoiInit, ""),
   HLE_TODO(cellNetAoiGetPspTitleId, ""),
   HLE_TODO(cellNetAoiTerm, ""),
   HLE_TODO(cellNetAoiStop, ""),
   HLE_TODO(cellNetAoiGetRemotePeerInfo, ""),
   HLE_TODO(cellNetAoiStart, ""),
   HLE_TODO(cellNetAoiGetLocalInfo, ""),
   HLE_TODO(cellNetAoiAddPeer, "")
};

HLE_MODULE(cellNetAoi, cellNetAoi_functions);
