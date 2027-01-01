/* cellPesmUtility: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info cellPesmUtility_functions[] =
{
   HLE_TODO(cellPesmInitialize, ""),
   HLE_TODO(cellPesmFinalize, ""),
   HLE_TODO(cellPesmLoadAsync, ""),
   HLE_TODO(cellPesmOpenDevice, ""),
   HLE_TODO(cellPesmEncryptSample, ""),
   HLE_TODO(cellPesmUnloadAsync, ""),
   HLE_TODO(cellPesmGetSinf, ""),
   HLE_TODO(cellPesmStartMovieRec, ""),
   HLE_TODO(cellPesmInitEntry, ""),
   HLE_TODO(cellPesmEndMovieRec, ""),
   HLE_TODO(cellPesmEncryptSample2, ""),
   HLE_TODO(cellPesmFinalize2, ""),
   HLE_TODO(cellPesmCloseDevice, ""),
   HLE_TODO(cellPesmInitEntry2, ""),
   HLE_TODO(cellPesmPrepareRec, "")
};

HLE_MODULE(cellPesmUtility, cellPesmUtility_functions);
