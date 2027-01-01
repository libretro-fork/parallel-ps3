/* cellVideoUpload: a video to a site that is no more. The game is told that
 * it began and that it is done. C89. */

#include "../hle_module.h"

#define VIDEO_UPLOAD_INITIALIZED 1
#define VIDEO_UPLOAD_FINALIZED   2
#define VIDEO_UPLOAD_URL         128u   /* room for where it would be */

/* args: the game's callback, its userdata */
static int32_t video_upload_done(struct ppu_thread *thread, const uint64_t *args)
{
   uint64_t told[4];
   uint32_t taken;
   uint32_t url = hle_stack_push(VIDEO_UPLOAD_URL, 8, &taken);
   int status;

   for (status = VIDEO_UPLOAD_INITIALIZED; status <= VIDEO_UPLOAD_FINALIZED; status++)
   {
      told[0] = (uint64_t)status;
      told[1] = 0;
      told[2] = url;
      told[3] = args[1];
      hle_guest_call(thread, (uint32_t)args[0], told, 4);
   }
   hle_stack_pop(url, taken);
   return 0;
}

static uint64_t cellVideoUploadInitialize(const struct hle_caller *call)
{
   uint64_t args[2];
   args[0] = HLE_ARG32(call, 1);
   args[1] = HLE_ARG32(call, 2);
   hle_sysutil_callback(video_upload_done, args, 2);
   return 0;
}

static const struct hle_function_info cellVideoUpload_functions[] =
{
   HLE_FUNC(cellVideoUploadInitialize, "pParam=*0x%1x, cb=*0x%2x, userdata=*0x%3x", HLE_LOG_TODO)
};

HLE_MODULE(cellVideoUpload, cellVideoUpload_functions);
