/* cellScreenShot: what a game wants written on the screenshots the console
 * takes of it, and whether it lets them be taken. Nothing here takes one, so
 * what it says is checked and nothing is kept. C89. */

#include <string.h>

#include "../hle_module.h"

#define SCREENSHOT_ERROR_PARAM 0x8002d102u

/* How long a text can be, its end counted */
#define SCREENSHOT_TITLE   64u
#define SCREENSHOT_COMMENT 1024u

/* A text at addr, which can be 0, ends within size bytes */
static int screenshot_text_ends(const struct hle_caller *call, uint32_t addr, uint32_t size)
{
   return !addr || memchr(call->hle_memory + addr, 0, size) != NULL;
}

/* A CellScreenShotSetParam: the picture's title, the game's, a comment */
static uint64_t cellScreenShotSetParameter(const struct hle_caller *call)
{
   const uint32_t param = HLE_ARG32(call, 0);

   if (     !param
         || !screenshot_text_ends(call, hle_load32(call, param), SCREENSHOT_TITLE)
         || !screenshot_text_ends(call, hle_load32(call, param + 4), SCREENSHOT_TITLE)
         || !screenshot_text_ends(call, hle_load32(call, param + 8), SCREENSHOT_COMMENT))
      return HLE_RESULT(SCREENSHOT_ERROR_PARAM);
   return 0;
}

/* A picture to lay over them: from the game's own files alone */
static uint64_t cellScreenShotSetOverlayImage(const struct hle_caller *call)
{
   const char *directory = (const char*)call->hle_memory + HLE_ARG32(call, 0);

   if (!HLE_ARG32(call, 0) || !HLE_ARG32(call, 1))
      return HLE_RESULT(SCREENSHOT_ERROR_PARAM);
   if (     strncmp(directory, "/dev_hdd0", 9) && strncmp(directory, "/dev_bdvd", 9)
         && strncmp(directory, "/app_home", 9) && strncmp(directory, "/host_root", 10))
      return HLE_RESULT(SCREENSHOT_ERROR_PARAM);
   return 0;
}

static const struct hle_function_info cellScreenShot_functions[] =
{
   HLE_FUNC(cellScreenShotSetParameter, "param=*0x%1x", HLE_LOG_WARNING),
   HLE_FUNC(cellScreenShotSetOverlayImage, "srcDir=%1s, srcFile=%2s, offset_x=%3d, offset_y=%4d", HLE_LOG_WARNING),
   HLE_NONE(cellScreenShotEnable, "", HLE_LOG_TRACE),
   HLE_NONE(cellScreenShotDisable, "", HLE_LOG_TRACE)
};

HLE_MODULE(cellScreenShotUtility, cellScreenShot_functions);
