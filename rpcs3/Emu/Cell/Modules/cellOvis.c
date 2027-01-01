/* cellOvis: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info cellOvis_functions[] =
{
   HLE_TODO(cellOvisGetOverlayTableSize, "elf=%1s"),
   HLE_TODO(cellOvisInitializeOverlayTable, "ea_ovly_table=*0x%1x, elf=%2s"),
   HLE_TODO_VOID(cellOvisFixSpuSegments, "image=*0x%1x"),
   HLE_TODO_VOID(cellOvisInvalidateOverlappedSegments, "segs=*0x%1x, nsegs=*0x%2x")
};

HLE_MODULE(cellOvis, cellOvis_functions);
