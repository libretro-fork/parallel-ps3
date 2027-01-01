/* cellSpudll: a library of the console's. C89. */

#include "../hle_module.h"

#define CELL_SPUDLL_ERROR_NULL_POINTER 0x80410611u

static uint64_t cellSpudllGetImageSize(const struct hle_caller *call)
{
   if (!HLE_ARG32(call, 0) || !HLE_ARG32(call, 1))
      return HLE_RESULT(CELL_SPUDLL_ERROR_NULL_POINTER);
   return 0;
}

static uint64_t cellSpudllHandleConfigSetDefaultValues(const struct hle_caller *call)
{
   /* mode, the DMA tag, how many are referred to and depended on, what an
    * unresolved function, object and anything else is, and 9 kept back */
   static const uint8_t most[4] = { 0, 0, 16, 16 };
   uint32_t config = HLE_ARG32(call, 0);
   unsigned i;
   if (!config)
      return HLE_RESULT(CELL_SPUDLL_ERROR_NULL_POINTER);
   for (i = 0; i < 16; i++)
      hle_store32(call, config + i * 4, i < 4 ? most[i] : 0);
   return 0;
}

static const struct hle_function_info cellSpudll_functions[] =
{
   HLE_FUNC(cellSpudllGetImageSize, "psize=*0x%1x, so_elf=*0x%2x, config=*0x%3x", HLE_LOG_TODO),
   HLE_FUNC_PERFECT(cellSpudllHandleConfigSetDefaultValues, "config=*0x%1x", HLE_LOG_TRACE)
};

HLE_MODULE(cellSpudll, cellSpudll_functions);
