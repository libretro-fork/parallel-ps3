/* cellPhotoDecode: a picture file into the game's memory. C89. */

#include <string.h>

#include "../hle_module.h"

#define PHOTO_DECODE_ERROR_PARAM  0x8002c903u
#define PHOTO_DECODE_ERROR_ACCESS 0x8002c904u
#define PHOTO_DECODE_ERROR_DECODE 0x8002c906u

#define PHOTO_DECODE_PATH 1088u

static uint64_t photo_decode_ready(uint32_t version, uint32_t func, uint32_t userdata)
{
   if (version || !func)
      return HLE_RESULT(PHOTO_DECODE_ERROR_PARAM);
   hle_sysutil_finish(func, userdata);
   return 0;
}

static uint64_t cellPhotoDecodeInitialize(const struct hle_caller *call)
{
   return photo_decode_ready(HLE_ARG32(call, 0), HLE_ARG32(call, 3), HLE_ARG32(call, 4));
}

static uint64_t cellPhotoDecodeInitialize2(const struct hle_caller *call)
{
   return photo_decode_ready(HLE_ARG32(call, 0), HLE_ARG32(call, 2), HLE_ARG32(call, 3));
}

static uint64_t cellPhotoDecodeFinalize(const struct hle_caller *call)
{
   return photo_decode_ready(0, HLE_ARG32(call, 0), HLE_ARG32(call, 1));
}

/* A CellPhotoDecodeSetParam: where to, and 16 bits each of how wide and high
 * at most. A CellPhotoDecodeReturnParam: how wide and high it came out, and
 * two words of nothing. */
static uint64_t cellPhotoDecodeFromFile(const struct hle_caller *call)
{
   char path[PHOTO_DECODE_PATH];
   const uint32_t directory = HLE_ARG32(call, 0);
   const uint32_t file      = HLE_ARG32(call, 1);
   const uint32_t set       = HLE_ARG32(call, 2);
   const uint32_t given     = HLE_ARG32(call, 3);
   uint32_t wide, high;
   size_t in_directory, in_file;
   int done;

   if (!directory || !file || !set || !given)
      return HLE_RESULT(PHOTO_DECODE_ERROR_PARAM);
   memset(call->hle_memory + given, 0, 12);

   in_directory = strlen((const char*)call->hle_memory + directory);
   in_file      = strlen((const char*)call->hle_memory + file);
   if (in_directory >= PHOTO_DECODE_PATH || in_file >= PHOTO_DECODE_PATH || in_directory + in_file + 2 > PHOTO_DECODE_PATH)
      return HLE_RESULT(PHOTO_DECODE_ERROR_ACCESS);
   memcpy(path, call->hle_memory + directory, in_directory);
   path[in_directory] = '/';
   memcpy(path + in_directory + 1, call->hle_memory + file, in_file + 1);
   if (strncmp(path, "/dev_hdd0", 9) && strncmp(path, "/dev_hdd1", 9) && strncmp(path, "/dev_bdvd", 9))
      return HLE_RESULT(PHOTO_DECODE_ERROR_ACCESS);

   done = hle_image_decode(path, hle_load16(call, set + 4), hle_load16(call, set + 6), call->hle_memory + hle_load32(call, set), &wide, &high);
   if (done <= 0)
      return HLE_RESULT(done ? PHOTO_DECODE_ERROR_DECODE : PHOTO_DECODE_ERROR_ACCESS);
   hle_store32(call, given, (wide << 16) | (high & 0xffff));
   return 0;
}

static const struct hle_function_info cellPhotoDecode_functions[] =
{
   HLE_FUNC(cellPhotoDecodeInitialize, "version=0x%1x, container1=0x%2x, container2=0x%3x, funcFinish=*0x%4x, userdata=*0x%5x", HLE_LOG_WARNING),
   HLE_FUNC(cellPhotoDecodeInitialize2, "version=0x%1x, container2=0x%2x, funcFinish=*0x%3x, userdata=*0x%4x", HLE_LOG_WARNING),
   HLE_FUNC(cellPhotoDecodeFinalize, "funcFinish=*0x%1x, userdata=*0x%2x", HLE_LOG_WARNING),
   HLE_FUNC(cellPhotoDecodeFromFile, "srcHddDir=%1s, srcHddFile=%2s, set_param=*0x%3x, return_param=*0x%4x", HLE_LOG_WARNING)
};

HLE_MODULE(cellPhotoDecodeUtil, cellPhotoDecode_functions);
