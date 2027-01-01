/* cellCelp8Enc: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info cellCelp8Enc_functions[] =
{
   HLE_TODO(cellCelp8EncQueryAttr, "attr=*0x%1x"),
   HLE_TODO(cellCelp8EncOpen, "res=*0x%1x, handle=*0x%2x"),
   HLE_TODO(cellCelp8EncOpenEx, "res=*0x%1x, handle=*0x%2x"),
   HLE_TODO(cellCelp8EncClose, "handle=*0x%1x"),
   HLE_TODO(cellCelp8EncStart, "handle=*0x%1x, param=*0x%2x"),
   HLE_TODO(cellCelp8EncEnd, "handle=*0x%1x"),
   HLE_TODO(cellCelp8EncEncodeFrame, "handle=*0x%1x, frameInfo=*0x%2x"),
   HLE_TODO(cellCelp8EncWaitForOutput, "handle=*0x%1x"),
   HLE_TODO(cellCelp8EncGetAu, "handle=*0x%1x, outBuffer=*0x%2x, auItem=*0x%3x")
};

HLE_MODULE(cellCelp8Enc, cellCelp8Enc_functions);
