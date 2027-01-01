/* cellBGDLUtility: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info cellBGDL_functions[] =
{
   HLE_TODO(cellBGDLGetInfo, "content_id=%1s, info=*0x%2x, num=%3d"),
   HLE_TODO(cellBGDLGetInfo2, "service_id=%1s, info=*0x%2x, num=%3d"),
   HLE_TODO(cellBGDLSetMode, "mode=%1d"),
   HLE_TODO(cellBGDLGetMode, "mode=*0x%1x")
};

HLE_MODULE(cellBGDLUtility, cellBGDL_functions);
