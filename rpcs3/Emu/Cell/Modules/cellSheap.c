/* cellSheap: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info cellSheap_functions[] =
{
   HLE_TODO(cellSheapInitialize, ""),
   HLE_TODO(cellSheapAllocate, ""),
   HLE_TODO(cellSheapFree, ""),
   HLE_TODO(cellSheapQueryMax, ""),
   HLE_TODO(cellSheapQueryFree, ""),
   HLE_TODO(cellKeySheapInitialize, ""),
   HLE_TODO(cellKeySheapBufferNew, ""),
   HLE_TODO(cellKeySheapBufferDelete, ""),
   HLE_TODO(cellKeySheapMutexNew, ""),
   HLE_TODO(cellKeySheapMutexDelete, ""),
   HLE_TODO(cellKeySheapBarrierNew, ""),
   HLE_TODO(cellKeySheapBarrierDelete, ""),
   HLE_TODO(cellKeySheapSemaphoreNew, ""),
   HLE_TODO(cellKeySheapSemaphoreDelete, ""),
   HLE_TODO(cellKeySheapRwmNew, ""),
   HLE_TODO(cellKeySheapRwmDelete, ""),
   HLE_TODO(cellKeySheapQueueNew, ""),
   HLE_TODO(cellKeySheapQueueDelete, "")
};

HLE_MODULE(cellSheap, cellSheap_functions);
