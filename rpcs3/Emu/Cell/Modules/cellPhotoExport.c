/* cellPhotoExport: a game's picture put with the console's own
 * (hle_export.h). What a game says of it besides is not written down. C89. */

#include "hle_export.h"

static retro_atomic_int_t s_photo_export_progress;
static const struct hle_export s_photo_export = { 0x8002c203u, 0x8002c209u, NULL, &s_photo_export_progress };

static void photo_export_reset(void)
{
   hle_export_reset(&s_photo_export);
}

static uint64_t cellPhotoInitialize(const struct hle_caller *call)
{
   return hle_export_ready(&s_photo_export, HLE_ARG32(call, 0), HLE_ARG32(call, 2), HLE_ARG32(call, 3));
}

static uint64_t cellPhotoFinalize(const struct hle_caller *call)
{
   return hle_export_ready(&s_photo_export, 0, HLE_ARG32(call, 0), HLE_ARG32(call, 1));
}

static uint64_t cellPhotoRegistFromFile(const struct hle_caller *call)
{
   return hle_export_file(call, &s_photo_export, 0, HLE_ARG32(call, 0), HLE_EXPORT_MOVE_HDD0, HLE_ARG32(call, 4), HLE_ARG32(call, 5));
}

static uint64_t cellPhotoExportInitialize(const struct hle_caller *call)
{
   return hle_export_ready(&s_photo_export, HLE_ARG32(call, 0), HLE_ARG32(call, 2), HLE_ARG32(call, 3));
}

static uint64_t cellPhotoExportInitialize2(const struct hle_caller *call)
{
   return hle_export_ready(&s_photo_export, HLE_ARG32(call, 0), HLE_ARG32(call, 1), HLE_ARG32(call, 2));
}

static uint64_t cellPhotoExportFinalize(const struct hle_caller *call)
{
   return hle_export_ready(&s_photo_export, 0, HLE_ARG32(call, 0), HLE_ARG32(call, 1));
}

static uint64_t cellPhotoExportFromFile(const struct hle_caller *call)
{
   return HLE_ARG32(call, 2) ? hle_export_file(call, &s_photo_export, HLE_ARG32(call, 0), HLE_ARG32(call, 1), HLE_EXPORT_MOVE_HDD0, HLE_ARG32(call, 3), HLE_ARG32(call, 4))
      : HLE_RESULT(s_photo_export.export_error_param);
}

static uint64_t cellPhotoExportFromFileWithCopy(const struct hle_caller *call)
{
   return HLE_ARG32(call, 2) ? hle_export_file(call, &s_photo_export, HLE_ARG32(call, 0), HLE_ARG32(call, 1), HLE_EXPORT_KEEP, HLE_ARG32(call, 3), HLE_ARG32(call, 4))
      : HLE_RESULT(s_photo_export.export_error_param);
}

static uint64_t cellPhotoExportProgress(const struct hle_caller *call)
{
   return hle_export_progress(&s_photo_export, HLE_ARG32(call, 0), HLE_ARG32(call, 1));
}

static const struct hle_function_info cellPhotoExport_functions[] =
{
   HLE_FUNC(cellPhotoInitialize, "version=%1d, container=%2d, funcFinish=*0x%3x, userdata=*0x%4x", HLE_LOG_NOTICE),
   HLE_FUNC(cellPhotoFinalize, "funcFinish=*0x%1x, userdata=*0x%2x", HLE_LOG_NOTICE),
   HLE_FUNC(cellPhotoRegistFromFile, "path=%1s, photo_title=%2s, game_title=%3s, game_comment=%4s, funcFinish=*0x%5x, userdata=*0x%6x", HLE_LOG_TODO),
   HLE_FUNC(cellPhotoExportInitialize, "version=0x%1x, container=0x%2x, funcFinish=*0x%3x, userdata=*0x%4x", HLE_LOG_NOTICE),
   HLE_FUNC(cellPhotoExportInitialize2, "version=0x%1x, funcFinish=*0x%2x, userdata=*0x%3x", HLE_LOG_NOTICE),
   HLE_FUNC(cellPhotoExportFinalize, "funcFinish=*0x%1x, userdata=*0x%2x", HLE_LOG_NOTICE),
   HLE_FUNC(cellPhotoExportFromFile, "srcHddDir=%1s, srcHddFile=%2s, param=*0x%3x, funcFinish=*0x%4x, userdata=*0x%5x", HLE_LOG_TODO),
   HLE_FUNC(cellPhotoExportFromFileWithCopy, "srcHddDir=%1s, srcHddFile=%2s, param=*0x%3x, funcFinish=*0x%4x, userdata=*0x%5x", HLE_LOG_TODO),
   HLE_FUNC(cellPhotoExportProgress, "funcFinish=*0x%1x, userdata=*0x%2x", HLE_LOG_NOTICE)
};

HLE_MODULE_STATE(cellPhotoUtility, cellPhotoExport_functions, photo_export_reset);
