/* libdivx311dec: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info libdivx311dec_functions[] =
{
   HLE_TODO(divx311DecQueryAttr, "params=*0x%1x, memSize=*0x%2x, version=*0x%3x"),
   HLE_TODO(divx311DecOpen, ""),
   HLE_TODO(divx311DecClose, ""),
   HLE_TODO(divx311DecReset, ""),
   HLE_TODO(divx311DecFlushPicture, ""),
   HLE_TODO(divx311DecGetNumOfPictures, ""),
   HLE_TODO(divx311DecGetPicture, ""),
   HLE_TODO(divx311DecDecodeAu, ""),
   HLE_TODO(divx311DecReleasePicture, "")
};

HLE_MODULE(libdivx311dec, libdivx311dec_functions);
