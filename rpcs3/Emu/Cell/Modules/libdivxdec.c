/* libdivxdec: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info libdivxdec_functions[] =
{
   HLE_TODO(divxDecQueryAttr, "params=*0x%1x, memSize=*0x%2x, version=*0x%3x"),
   HLE_TODO(divxDecOpen, ""),
   HLE_TODO(divxDecClose, ""),
   HLE_TODO(divxDecReset, ""),
   HLE_TODO(divxDecFlushPicture, ""),
   HLE_TODO(divxDecGetNumOfPictures, ""),
   HLE_TODO(divxDecGetPicture, ""),
   HLE_TODO(divxDecDecodeAu, ""),
   HLE_TODO(divxDecReleasePicture, "")
};

HLE_MODULE(libdivxdec, libdivxdec_functions);
