/* cellMusicExport: a game's music put with the console's own
 * (hle_export.h). What a game says of it besides is not written down. C89. */

#include "hle_export.h"

static retro_atomic_int_t s_music_export_progress;
static const struct hle_export s_music_export = { 0x8002c603u, 0x8002c609u, "/dev_hdd0/music/", &s_music_export_progress };

static void music_export_reset(void)
{
   hle_export_reset(&s_music_export);
}

static uint64_t cellMusicExportInitialize(const struct hle_caller *call)
{
   return hle_export_ready(&s_music_export, HLE_ARG32(call, 0), HLE_ARG32(call, 2), HLE_ARG32(call, 3));
}

static uint64_t cellMusicExportInitialize2(const struct hle_caller *call)
{
   return hle_export_ready(&s_music_export, HLE_ARG32(call, 0), HLE_ARG32(call, 1), HLE_ARG32(call, 2));
}

static uint64_t cellMusicExportFinalize(const struct hle_caller *call)
{
   return hle_export_ready(&s_music_export, 0, HLE_ARG32(call, 0), HLE_ARG32(call, 1));
}

static uint64_t cellMusicExportFromFile(const struct hle_caller *call)
{
   return HLE_ARG32(call, 2) ? hle_export_file(call, &s_music_export, HLE_ARG32(call, 0), HLE_ARG32(call, 1), HLE_EXPORT_MOVE_WRITABLE, HLE_ARG32(call, 3), HLE_ARG32(call, 4))
      : HLE_RESULT(s_music_export.export_error_param);
}

static uint64_t cellMusicExportProgress(const struct hle_caller *call)
{
   return hle_export_progress(&s_music_export, HLE_ARG32(call, 0), HLE_ARG32(call, 1));
}

static const struct hle_function_info cellMusicExport_functions[] =
{
   HLE_FUNC(cellMusicExportInitialize, "version=0x%1x, container=0x%2x, funcFinish=*0x%3x, userdata=*0x%4x", HLE_LOG_WARNING),
   HLE_FUNC(cellMusicExportInitialize2, "version=0x%1x, funcFinish=*0x%2x, userdata=*0x%3x", HLE_LOG_NOTICE),
   HLE_FUNC(cellMusicExportFinalize, "funcFinish=*0x%1x, userdata=*0x%2x", HLE_LOG_NOTICE),
   HLE_FUNC(cellMusicExportFromFile, "srcHddDir=%1s, srcHddFile=%2s, param=*0x%3x, funcFinish=*0x%4x, userdata=*0x%5x", HLE_LOG_TODO),
   HLE_FUNC(cellMusicExportProgress, "funcFinish=*0x%1x, userdata=*0x%2x", HLE_LOG_TODO)
};

HLE_MODULE_STATE(cellMusicExportUtility, cellMusicExport_functions, music_export_reset);
