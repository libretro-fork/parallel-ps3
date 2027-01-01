/* libmvcdec: a library of the console's, most of which is not there yet. C89. */

#include "../hle_module.h"

#define MVC_DEC_ERROR_ARG 0x80615901u

static uint64_t mvcDecGetVersion(const struct hle_caller *call)
{
   uint32_t version = HLE_ARG32(call, 0);
   if (version)
      hle_store32(call, version, 0x10804);
   return 0;
}

static uint64_t mvcDecQueryCharacteristics(const struct hle_caller *call)
{
   uint32_t unk = HLE_ARG32(call, 0);
   if (!unk)
      return HLE_RESULT(MVC_DEC_ERROR_ARG);
   hle_store32(call, unk, 5);
   hle_store32(call, unk + 4, 36);
   return 0;
}

static const struct hle_function_info libmvcdec_functions[] =
{
   HLE_TODO(mvcDecQueryMemory, "params=*0x%1x, attr=*0x%2x"),
   HLE_FUNC_VOID(mvcDecGetVersion, "version=*0x%1x", HLE_LOG_NOTICE),
   HLE_FUNC(mvcDecQueryCharacteristics, "unk=*0x%1x", HLE_LOG_NOTICE),
   HLE_TODO(mvcDecOpen, ""),
   HLE_TODO(mvcDecClose, ""),
   HLE_TODO(mvcDecReset, ""),
   HLE_TODO(mvcDecFlush, ""),
   HLE_TODO(mvcDecAccessUnit, ""),
   HLE_TODO(mvcDecRlsFrame, "")
};

HLE_MODULE(libmvcdec, libmvcdec_functions);
