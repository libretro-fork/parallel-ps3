/* cellStorage: a game's files to and from a memory card or a USB stick. None
 * are copied; the game is told that they were. C89. */

#include "../hle_module.h"

static uint64_t storage_data_copy(const struct hle_caller *call)
{
   hle_sysutil_finish(HLE_ARG32(call, 4), HLE_ARG32(call, 6));
   return 0;
}

#define STORAGE_COPY(name, from, to) \
   { #name, "version=0x%1x, " from "=%2s, " to "=%3s, param=*0x%4x, funcFinish=*0x%5x, container=0x%6x, userdata=*0x%7x", \
     storage_data_copy, 0, 0, 0, HLE_LOG_TODO, 0 }

static const struct hle_function_info cellStorage_functions[] =
{
   STORAGE_COPY(cellStorageDataImportMove, "srcMediaFile", "dstHddDir"),
   STORAGE_COPY(cellStorageDataImport, "srcMediaFile", "dstHddDir"),
   STORAGE_COPY(cellStorageDataExport, "srcHddFile", "dstMediaDir")
};

HLE_MODULE_PART(cellSysutil, cellStorage, cellStorage_functions);
