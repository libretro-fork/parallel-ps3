/* cellGameExec: one game starting another, or from PlayStation Home, which is
 * no more. C89. */

#include <string.h>

#include <retro_atomic.h>

#include "../hle_module.h"

#define GAME_ERROR_PARAM       0x8002cb07u
#define GAME_ERROR_NOAPP       0x8002cb08u
#define HDDGAME_ERROR_INTERNAL 0x8002ba03u

#define GAME_TYPE_HDD     2u
#define GAME_DIRNAME_SIZE 32u

/* What a game leaves for the next, which is not started yet */
static retro_atomic_int_t s_game_exec_left;

static void game_exec_reset(void)
{
   retro_atomic_store_release_int(&s_game_exec_left, 0);
}

static uint64_t cellGameSetExitParam(const struct hle_caller *call)
{
   retro_atomic_store_release_int(&s_game_exec_left, (int)HLE_ARG32(call, 0));
   return 0;
}

static uint64_t game_exec_home_data(const struct hle_caller *call)
{
   return HLE_ARG32(call, 0) ? HLE_RESULT(GAME_ERROR_NOAPP) : HLE_RESULT(GAME_ERROR_PARAM);
}

static uint64_t cellGameGetHomePath(const struct hle_caller *call)
{
   return HLE_ARG32(call, 0) ? 0 : HLE_RESULT(GAME_ERROR_PARAM);
}

static uint64_t cellGameGetHomeLaunchOptionPath(const struct hle_caller *call)
{
   return HLE_ARG32(call, 0) && HLE_ARG32(call, 1) ? HLE_RESULT(GAME_ERROR_NOAPP) : HLE_RESULT(GAME_ERROR_PARAM);
}

static uint64_t cellGameGetBootGameInfo(const struct hle_caller *call)
{
   char name[GAME_DIRNAME_SIZE];
   const uint32_t type = hle_boot_type();
   size_t length;

   if (!HLE_ARG32(call, 0) || !HLE_ARG32(call, 1))
      return HLE_RESULT(GAME_ERROR_PARAM);
   hle_store32(call, HLE_ARG32(call, 0), type);
   if (HLE_ARG32(call, 2))
      hle_store32(call, HLE_ARG32(call, 2), (uint32_t)retro_atomic_load_acquire_int(&s_game_exec_left));

   if (type == GAME_TYPE_HDD)
   {
      length = hle_boot_directory(name, sizeof(name));
      if (length >= GAME_DIRNAME_SIZE)
         return HLE_RESULT(HDDGAME_ERROR_INTERNAL);
      memcpy(call->hle_memory + HLE_ARG32(call, 1), name, length + 1);
   }
   return 0;
}

static const struct hle_function_info cellGameExec_functions[] =
{
   HLE_FUNC(cellGameSetExitParam, "execdata=0x%1x", HLE_LOG_TODO),
   { "cellGameGetHomeDataExportPath", "exportPath=*0x%1x", game_exec_home_data, 0, 0, 0, HLE_LOG_WARNING, 0 },
   HLE_FUNC(cellGameGetHomePath, "homePath=*0x%1x", HLE_LOG_TODO),
   { "cellGameGetHomeDataImportPath", "importPath=*0x%1x", game_exec_home_data, 0, 0, 0, HLE_LOG_WARNING, 0 },
   HLE_FUNC(cellGameGetHomeLaunchOptionPath, "commonPath=%1s, personalPath=%2s", HLE_LOG_TODO),
   HLE_TODO(cellGameExecGame, "type=0x%1x, dirName=%2s, options=0x%3x, memContainer=0x%4x, execData=0x%5x, userData=0x%6x"),
   HLE_TODO(cellGameDeleteGame, "dirName=%1s, memContainer=0x%2x"),
   HLE_FUNC(cellGameGetBootGameInfo, "type=*0x%1x, dirName=*0x%2x, execdata=*0x%3x", HLE_LOG_TODO),
   HLE_TODO(cellGameGetExitGameInfo, "status=*0x%1x, type=*0x%2x, dirName=*0x%3x, execData=*0x%4x, userData=0x%5x"),
   HLE_TODO(cellGameGetList, "listBufNum=0x%1x, unk=0x%2x, listNum=*0x%3x, getListNum=*0x%4x, memContainer=0x%5x")
};

HLE_MODULE_STATE(cellGameExec, cellGameExec_functions, game_exec_reset);
