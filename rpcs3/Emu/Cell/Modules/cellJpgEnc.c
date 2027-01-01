/* cellJpgEnc: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info cellJpgEnc_functions[] =
{
   HLE_TODO(cellJpgEncQueryAttr, ""),
   HLE_TODO(cellJpgEncOpen, ""),
   HLE_TODO(cellJpgEncOpenEx, ""),
   HLE_TODO(cellJpgEncClose, ""),
   HLE_TODO(cellJpgEncWaitForInput, ""),
   HLE_TODO(cellJpgEncEncodePicture, ""),
   HLE_TODO(cellJpgEncEncodePicture2, ""),
   HLE_TODO(cellJpgEncWaitForOutput, ""),
   HLE_TODO(cellJpgEncGetStreamInfo, ""),
   HLE_TODO(cellJpgEncReset, "")
};

HLE_MODULE(cellJpgEnc, cellJpgEnc_functions);
