/* cellCelpEnc: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info cellCelpEnc_functions[] =
{
   HLE_TODO(cellCelpEncQueryAttr, "attr=*0x%1x"),
   HLE_TODO(cellCelpEncOpen, "res=*0x%1x ,attr=*0x%2x"),
   HLE_TODO(cellCelpEncOpenEx, "res=*0x%1x ,attr=*0x%2x"),
   HLE_TODO(cellCelpEncOpenExt, ""),
   HLE_TODO(cellCelpEncClose, "handle=*0x%1x"),
   HLE_TODO(cellCelpEncStart, "handle=*0x%1x, attr=*0x%2x"),
   HLE_TODO(cellCelpEncEnd, "handle=*0x%1x"),
   HLE_TODO(cellCelpEncEncodeFrame, "handle=*0x%1x, frameInfo=*0x%2x"),
   HLE_TODO(cellCelpEncWaitForOutput, "handle=*0x%1x"),
   HLE_TODO(cellCelpEncGetAu, "handle=*0x%1x, outBuffer=*0x%2x, auItem=*0x%3x")
};

HLE_MODULE(cellCelpEnc, cellCelpEnc_functions);
