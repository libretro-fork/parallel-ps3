/* libsvc1d: a library of the console's, most of which is not there yet. C89. */

#include "../hle_module.h"

#define SVC1D_ERROR_ARG 0x80615341u

static uint64_t svc1dGetVersionNumber(const struct hle_caller *call)
{
   uint32_t version = HLE_ARG32(call, 0);
   if (!version)
      return HLE_RESULT(SVC1D_ERROR_ARG);
   hle_store32(call, version, 0x1090000);
   return 0;
}

static const struct hle_function_info libsvc1d_functions[] =
{
   HLE_TODO(svc1dGetMemorySize, "memSize=*0x%1x, profileLevel=%2u"),
   HLE_TODO(svc1dGetMemorySize2, "memSize=*0x%1x, profileLevel=%2u, params=*0x%3x"),
   HLE_FUNC(svc1dGetVersionNumber, "version=*0x%1x", HLE_LOG_NOTICE),
   HLE_TODO(svc1dInitialize, ""),
   HLE_TODO(svc1dCreateInstance2, ""),
   HLE_TODO(svc1dReleaseInstance, ""),
   HLE_TODO(svc1dCancelDecode, ""),
   HLE_TODO(svc1dFlushPicture, ""),
   HLE_TODO(svc1dGetNumPicture, ""),
   HLE_TODO(svc1dGetPicture, ""),
   HLE_TODO(svc1dReleasePicture, ""),
   HLE_TODO(svc1dGetAuxData, ""),
   HLE_TODO(svc1dGetSideInfoSeq, ""),
   HLE_TODO(svc1dGetSideInfoPic, ""),
   HLE_TODO(svc1dSetAuxData, ""),
   HLE_TODO(svc1dSetPictureSize, ""),
   HLE_TODO(svc1dDecodeSeqHeader, ""),
   HLE_TODO(svc1dSetDecodeMode, ""),
   HLE_TODO(svc1dDecodePicture, ""),
   HLE_TODO(svc1dDecodePicture2, ""),
   HLE_TODO(svc1dGetExistenceFlag, ""),
   HLE_TODO(svc1dDiscontinue, "")
};

HLE_MODULE(libsvc1d, libsvc1d_functions);
