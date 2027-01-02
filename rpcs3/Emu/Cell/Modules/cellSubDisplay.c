/* cellSubDisplay: a game shown on a PSP as well (Remote Play), of which none
 * is ever registered. So none is started, and what would need one that is
 * says so. C89. */

#include <string.h>

#include <retro_atomic.h>

#include "../hle_module.h"

#define SUBDISPLAY_ERROR_ZERO_REGISTERED 0x80029813u
#define SUBDISPLAY_ERROR_INVALID_VALUE   0x80029854u
#define SUBDISPLAY_ERROR_NOT_INITIALIZED 0x80029855u
#define SUBDISPLAY_ERROR_NOT_SUPPORTED   0x80029856u

#define SUBDISPLAY_TOUCHES    6
#define SUBDISPLAY_TOUCH_SIZE 6

/* The version the game asked for (1 to 3); 0: it has not */
static retro_atomic_int_t s_subdisplay_version;

static void subdisplay_reset(void)
{
   retro_atomic_store_release_int(&s_subdisplay_version, 0);
}

/* A CellSubDisplayParam: its version, the mode, how many groups and how many
 * in each; the picture's format, width, height, pitch, aspect ratio and where
 * it is from; the sound's channels and where it is from. Gives back the
 * version, 0 for one that is not as the console takes it. */
static uint32_t subdisplay_param(const struct hle_caller *call, uint32_t param)
{
   uint32_t p[12];
   unsigned i;

   if (!param)
      return 0;
   for (i = 0; i < 12; i++)
      p[i] = hle_load32(call, param + i * 4);

   if (p[0] < 1 || p[0] > 3 || p[1] != 1 || p[2] != 1 || p[3] != 1 || p[10] != 2 || p[11] > 1)
      return 0;
   switch (p[4])
   {
      case 1: /* A8R8G8B8 */
      case 2: /* R8G8B8A8 */
         if (p[0] == 3 || p[5] != 480 || p[6] != 272 || (p[7] != 1920 && p[7] != 2048) || p[8] > 1 || p[9] > 1)
            return 0;
         break;
      case 3: /* YUV420 */
         if (p[0] != 3 || p[5] != 864 || p[6] != 480 || p[7] != 864 || p[8] || p[9])
            return 0;
         break;
      default:
         return 0;
   }
   return p[0];
}

static uint64_t cellSubDisplayInit(const struct hle_caller *call)
{
   uint32_t version;

   if (retro_atomic_load_acquire_int(&s_subdisplay_version))
      return HLE_RESULT(SUBDISPLAY_ERROR_NOT_INITIALIZED);
   version = subdisplay_param(call, HLE_ARG32(call, 0));
   if (!version || !HLE_ARG32(call, 1))
      return HLE_RESULT(SUBDISPLAY_ERROR_INVALID_VALUE);
   /* of two at once, one */
   if (!retro_atomic_cas_int(&s_subdisplay_version, 0, (int)version))
      return HLE_RESULT(SUBDISPLAY_ERROR_NOT_INITIALIZED);
   return HLE_RESULT(SUBDISPLAY_ERROR_ZERO_REGISTERED);
}

static uint64_t cellSubDisplayEnd(const struct hle_caller *call)
{
   (void)call;
   return retro_atomic_exchange_int(&s_subdisplay_version, 0) ? 0 : HLE_RESULT(SUBDISPLAY_ERROR_NOT_INITIALIZED);
}

static uint64_t cellSubDisplayGetRequiredMemory(const struct hle_caller *call)
{
   const uint32_t version = subdisplay_param(call, HLE_ARG32(call, 0));
   if (!version)
      return HLE_RESULT(SUBDISPLAY_ERROR_INVALID_VALUE);
   return (version == 1 ? 8 : 10) * 1024 * 1024;
}

/* Where the screen is touched: nowhere */
static uint64_t cellSubDisplayGetTouchInfo(const struct hle_caller *call)
{
   const uint32_t touches = HLE_ARG32(call, 1);
   const uint32_t number  = HLE_ARG32(call, 2);
   int32_t count;

   if (HLE_ARG32(call, 0) || !touches || !number)
      return HLE_RESULT(SUBDISPLAY_ERROR_INVALID_VALUE);
   if (retro_atomic_load_acquire_int(&s_subdisplay_version) != 3)
      return HLE_RESULT(SUBDISPLAY_ERROR_NOT_SUPPORTED);
   count = (int32_t)hle_load32(call, number);
   if (count > SUBDISPLAY_TOUCHES)
   {
      count = SUBDISPLAY_TOUCHES;
      hle_store32(call, number, SUBDISPLAY_TOUCHES);
   }
   if (count > 0)
      memset(call->hle_memory + touches, 0, (size_t)count * SUBDISPLAY_TOUCH_SIZE);
   return 0;
}

static const struct hle_function_info cellSubDisplay_functions[] =
{
   HLE_FUNC(cellSubDisplayInit, "pParam=*0x%1x, func=*0x%2x, userdata=*0x%3x, container=0x%4x", HLE_LOG_TODO),
   HLE_FUNC(cellSubDisplayEnd, "", HLE_LOG_TODO),
   HLE_FUNC(cellSubDisplayGetRequiredMemory, "pParam=*0x%1x", HLE_LOG_WARNING),
   HLE_TODO_GIVES(cellSubDisplayStart, "", SUBDISPLAY_ERROR_NOT_INITIALIZED),
   HLE_TODO_GIVES(cellSubDisplayStop, "", SUBDISPLAY_ERROR_NOT_INITIALIZED),
   HLE_TODO_GIVES(cellSubDisplayGetVideoBuffer, "groupId=%1d, ppVideoBuf=**0x%2x, pSize=*0x%3x", SUBDISPLAY_ERROR_NOT_INITIALIZED),
   HLE_TODO_GIVES(cellSubDisplayAudioOutBlocking, "groupId=%1d, pvData=*0x%2x, samples=%3d", SUBDISPLAY_ERROR_NOT_INITIALIZED),
   HLE_TODO_GIVES(cellSubDisplayAudioOutNonBlocking, "groupId=%1d, pvData=*0x%2x, samples=%3d", SUBDISPLAY_ERROR_NOT_INITIALIZED),
   HLE_TODO_GIVES(cellSubDisplayGetPeerNum, "groupId=%1d", SUBDISPLAY_ERROR_NOT_INITIALIZED),
   HLE_TODO_GIVES(cellSubDisplayGetPeerList, "groupId=%1d, pInfo=*0x%2x, pNum=*0x%3x", SUBDISPLAY_ERROR_NOT_INITIALIZED),
   HLE_FUNC(cellSubDisplayGetTouchInfo, "groupId=%1d, pTouchInfo=*0x%2x, pNumTouchInfo=*0x%3x", HLE_LOG_TODO)
};

HLE_MODULE_STATE(cellSubDisplay, cellSubDisplay_functions, subdisplay_reset);
