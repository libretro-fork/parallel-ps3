/* libsmvd2: a library of the console's, most of which is not there yet. C89. */

#include "../hle_module.h"

#define SMVD2_ERROR_ARG 0x80615041u

static uint64_t smvd2GetVersionNumber(const struct hle_caller *call)
{
   uint32_t version = HLE_ARG32(call, 0);
   if (!version)
      return HLE_RESULT(SMVD2_ERROR_ARG);
   hle_store32(call, version, 0x1030000);
   return 0;
}

static const struct hle_function_info libsmvd2_functions[] =
{
   HLE_TODO(smvd2GetMemorySize, "memSize=*0x%1x, profileLevel=%2u"),
   HLE_TODO(smvd2GetMemorySize2, "memSize=*0x%1x, profileLevel=%2u, params=*0x%3x"),
   HLE_FUNC(smvd2GetVersionNumber, "version=*0x%1x", HLE_LOG_NOTICE),
   HLE_TODO(smvd2Initialize, ""),
   HLE_TODO(smvd2CreateInstance2, ""),
   HLE_TODO(smvd2ReleaseInstance, ""),
   HLE_TODO(smvd2CancelDecode, ""),
   HLE_TODO(smvd2FlushPicture, ""),
   HLE_TODO(smvd2GetNumPicture, ""),
   HLE_TODO(smvd2GetPicture, ""),
   HLE_TODO(smvd2ReleasePicture, ""),
   HLE_TODO(smvd2GetAuxData, ""),
   HLE_TODO(smvd2GetSideInfoSeq, ""),
   HLE_TODO(smvd2GetBnrData, ""),
   HLE_TODO(smvd2GetSideInfoPic, ""),
   HLE_TODO(smvd2SetAuxData, ""),
   HLE_TODO(smvd2SetDecodeMode, ""),
   HLE_TODO(smvd2DecodePicture, ""),
   HLE_TODO(smvd2DecodePicture2, ""),
   HLE_TODO(smvd2GetExistenceFlag, ""),
   HLE_TODO(smvd2Discontinue, "")
};

HLE_MODULE(libsmvd2, libsmvd2_functions);
