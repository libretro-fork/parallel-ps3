/* libsjvtd: a library of the console's, most of which is not there yet. C89. */

#include "../hle_module.h"

#define SJVTD_ERROR_ARG 0x80615841u

static uint64_t sjvtdGetVersionNumber(const struct hle_caller *call)
{
   uint32_t version = HLE_ARG32(call, 0);
   if (!version)
      return HLE_RESULT(SJVTD_ERROR_ARG);
   hle_store32(call, version, 0x1050000);
   return 0;
}

static const struct hle_function_info libsjvtd_functions[] =
{
   HLE_TODO(sjvtdGetMemorySize, "memSize=*0x%1x, profileLevel=%2u"),
   HLE_TODO(sjvtdGetMemorySize2, "memSize=*0x%1x, profileLevel=%2u, params=*0x%3x"),
   HLE_FUNC(sjvtdGetVersionNumber, "version=*0x%1x", HLE_LOG_NOTICE),
   HLE_TODO(sjvtdInitialize, ""),
   HLE_TODO(sjvtdCreateInstance2, ""),
   HLE_TODO(sjvtdReleaseInstance, ""),
   HLE_TODO(sjvtdCancelDecode, ""),
   HLE_TODO(sjvtdFlushPicture, ""),
   HLE_TODO(sjvtdGetNumPicture, ""),
   HLE_TODO(sjvtdGetPicture, ""),
   HLE_TODO(sjvtdReleasePicture, ""),
   HLE_TODO(sjvtdGetAuxData, ""),
   HLE_TODO(sjvtdGetSideInfoSeq, ""),
   HLE_TODO(sjvtdGetSideInfoPic, ""),
   HLE_TODO(sjvtdSetAuxData, ""),
   HLE_TODO(sjvtdSetDecodeMode, ""),
   HLE_TODO(sjvtdDecodePicture, ""),
   HLE_TODO(sjvtdGetExistenceFlag, ""),
   HLE_TODO(sjvtdDiscontinue, "")
};

HLE_MODULE(libsjvtd, libsjvtd_functions);
