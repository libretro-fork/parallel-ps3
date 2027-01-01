/* libsmvd4: a library of the console's, most of which is not there yet. C89. */

#include "../hle_module.h"

#define SMVD4_ERROR_ARG 0x80615141u

static uint64_t smvd4GetVersionNumber(const struct hle_caller *call)
{
   uint32_t version = HLE_ARG32(call, 0);
   if (!version)
      return HLE_RESULT(SMVD4_ERROR_ARG);
   hle_store32(call, version, 0x1080000);
   return 0;
}

static const struct hle_function_info libsmvd4_functions[] =
{
   HLE_TODO(smvd4GetMemorySize, "memSize=*0x%1x, profileLevel=%2u"),
   HLE_TODO(smvd4GetMemorySize2, "memSize=*0x%1x, profileLevel=%2u, params=*0x%3x"),
   HLE_FUNC(smvd4GetVersionNumber, "version=*0x%1x", HLE_LOG_NOTICE),
   HLE_TODO(smvd4Initialize, ""),
   HLE_TODO(smvd4CreateInstance2, ""),
   HLE_TODO(smvd4ReleaseInstance, ""),
   HLE_TODO(smvd4CancelDecode, ""),
   HLE_TODO(smvd4FlushPicture, ""),
   HLE_TODO(smvd4GetNumPicture, ""),
   HLE_TODO(smvd4GetPicture, ""),
   HLE_TODO(smvd4ReleasePicture, ""),
   HLE_TODO(smvd4GetAuxData, ""),
   HLE_TODO(smvd4GetSideInfoSeq, ""),
   HLE_TODO(smvd4GetSideInfoPic, ""),
   HLE_TODO(smvd4SetAuxData, ""),
   HLE_TODO(smvd4DecodePicture, ""),
   HLE_TODO(smvd4GetExistenceFlag, ""),
   HLE_TODO(smvd4Discontinue, "")
};

HLE_MODULE(libsmvd4, libsmvd4_functions);
