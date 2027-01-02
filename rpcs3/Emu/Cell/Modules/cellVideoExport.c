/* cellVideoExport: a game's video put with the console's own
 * (hle_export.h). What a game says of it besides is not written down. C89. */

#include "hle_export.h"

static retro_atomic_int_t s_video_export_progress;
static const struct hle_export s_video_export = { 0x8002ca03u, 0x8002ca09u, "/dev_hdd0/video/", &s_video_export_progress };

static void video_export_reset(void)
{
   hle_export_reset(&s_video_export);
}

static uint64_t cellVideoExportInitialize(const struct hle_caller *call)
{
   return hle_export_ready(&s_video_export, HLE_ARG32(call, 0), HLE_ARG32(call, 2), HLE_ARG32(call, 3));
}

static uint64_t cellVideoExportInitialize2(const struct hle_caller *call)
{
   return hle_export_ready(&s_video_export, HLE_ARG32(call, 0), HLE_ARG32(call, 1), HLE_ARG32(call, 2));
}

static uint64_t cellVideoExportFinalize(const struct hle_caller *call)
{
   return hle_export_ready(&s_video_export, 0, HLE_ARG32(call, 0), HLE_ARG32(call, 1));
}

static uint64_t cellVideoExportFromFile(const struct hle_caller *call)
{
   return HLE_ARG32(call, 2) ? hle_export_file(call, &s_video_export, HLE_ARG32(call, 0), HLE_ARG32(call, 1), HLE_EXPORT_MOVE_WRITABLE, HLE_ARG32(call, 3), HLE_ARG32(call, 4))
      : HLE_RESULT(s_video_export.export_error_param);
}

static uint64_t cellVideoExportFromFileWithCopy(const struct hle_caller *call)
{
   return HLE_ARG32(call, 2) ? hle_export_file(call, &s_video_export, HLE_ARG32(call, 0), HLE_ARG32(call, 1), HLE_EXPORT_KEEP, HLE_ARG32(call, 3), HLE_ARG32(call, 4))
      : HLE_RESULT(s_video_export.export_error_param);
}

static uint64_t cellVideoExportProgress(const struct hle_caller *call)
{
   return hle_export_progress(&s_video_export, HLE_ARG32(call, 0), HLE_ARG32(call, 1));
}

static const struct hle_function_info cellVideoExport_functions[] =
{
   HLE_FUNC(cellVideoExportProgress, "funcFinish=*0x%1x, userdata=*0x%2x", HLE_LOG_TODO),
   HLE_FUNC(cellVideoExportInitialize2, "version=0x%1x, funcFinish=*0x%2x, userdata=*0x%3x", HLE_LOG_NOTICE),
   HLE_FUNC(cellVideoExportInitialize, "version=0x%1x, container=0x%2x, funcFinish=*0x%3x, userdata=*0x%4x", HLE_LOG_NOTICE),
   HLE_FUNC(cellVideoExportFromFileWithCopy, "srcHddDir=%1s, srcHddFile=%2s, param=*0x%3x, funcFinish=*0x%4x, userdata=*0x%5x", HLE_LOG_TODO),
   HLE_FUNC(cellVideoExportFromFile, "srcHddDir=%1s, srcHddFile=%2s, param=*0x%3x, funcFinish=*0x%4x, userdata=*0x%5x", HLE_LOG_TODO),
   HLE_FUNC(cellVideoExportFinalize, "funcFinish=*0x%1x, userdata=*0x%2x", HLE_LOG_NOTICE)
};

HLE_MODULE_STATE(cellVideoExportUtility, cellVideoExport_functions, video_export_reset);
