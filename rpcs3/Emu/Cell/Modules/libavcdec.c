/* libavcdec: a library of the console's, most of which is not there yet. C89. */

#include "../hle_module.h"

#define AVC_DEC_ERROR_ARG 0x80615201u

static uint64_t avcDecGetVersion(const struct hle_caller *call)
{
   uint32_t version = HLE_ARG32(call, 0);
   if (version)
      hle_store32(call, version, 0x11300);
   return 0;
}

static uint64_t avcDecQueryCharacteristics(const struct hle_caller *call)
{
   uint32_t unk = HLE_ARG32(call, 0);
   if (!unk)
      return HLE_RESULT(AVC_DEC_ERROR_ARG);
   hle_store32(call, unk, 5);
   hle_store32(call, unk + 4, 20);
   return 0;
}

static const struct hle_function_info libavcdec_functions[] =
{
   HLE_TODO(avcDecQueryMemory, "params=*0x%1x, attr=*0x%2x"),
   HLE_FUNC_VOID(avcDecGetVersion, "version=*0x%1x", HLE_LOG_NOTICE),
   HLE_FUNC(avcDecQueryCharacteristics, "unk=*0x%1x", HLE_LOG_NOTICE),
   HLE_TODO(avcDecOpen, ""),
   HLE_TODO(avcDecClose, ""),
   HLE_TODO(avcDecReset, ""),
   HLE_TODO(avcDecFlush, ""),
   HLE_TODO(avcDecAccessUnit, ""),
   HLE_TODO(avcDecRlsFrame, ""),
   HLE_TODO(avcDecGetStatus, "")
};

HLE_MODULE(libavcdec, libavcdec_functions);
