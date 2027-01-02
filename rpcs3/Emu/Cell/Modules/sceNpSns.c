/* sceNpSns: a game and the player's Facebook account, which there is none of.
 * C89. */

#include <retro_atomic.h>

#include "../hle_module.h"

#define SNS_ERROR_NOT_SIGN_IN            0x80024502u
#define SNS_ERROR_INVALID_ARGUMENT       0x80024503u
#define SNS_FB_ERROR_ALREADY_INITIALIZED 0x80024511u
#define SNS_FB_ERROR_NOT_INITIALIZED     0x80024512u
#define SNS_FB_ERROR_EXCEEDS_MAX         0x80024513u
#define SNS_FB_ERROR_UNKNOWN_HANDLE      0x80024514u

#define SNS_FB_HANDLES 4u

/* Taken by one sceNpSnsFbInit and given back by one sceNpSnsFbTerm */
static retro_atomic_int_t s_sns_open;

static void sns_reset(void)
{
   retro_atomic_store_release_int(&s_sns_open, 0);
}

static int sns_open(void)
{
   return retro_atomic_load_acquire_int(&s_sns_open);
}

/* 0, or what is wrong with a handle */
static uint64_t sns_handle(uint32_t handle)
{
   if (!handle || handle > SNS_FB_HANDLES)
      return HLE_RESULT(SNS_ERROR_INVALID_ARGUMENT);
   return hle_sns_handle_there(handle) ? 0 : HLE_RESULT(SNS_FB_ERROR_UNKNOWN_HANDLE);
}

static uint64_t sceNpSnsFbInit(const struct hle_caller *call)
{
   if (sns_open())
      return HLE_RESULT(SNS_FB_ERROR_ALREADY_INITIALIZED);
   if (!HLE_ARG32(call, 0))
      return HLE_RESULT(SNS_ERROR_INVALID_ARGUMENT);
   return retro_atomic_cas_int(&s_sns_open, 0, 1) ? 0 : HLE_RESULT(SNS_FB_ERROR_ALREADY_INITIALIZED);
}

static uint64_t sceNpSnsFbTerm(const struct hle_caller *call)
{
   (void)call;
   return retro_atomic_cas_int(&s_sns_open, 1, 0) ? 0 : HLE_RESULT(SNS_FB_ERROR_NOT_INITIALIZED);
}

static uint64_t sceNpSnsFbCreateHandle(const struct hle_caller *call)
{
   uint32_t handle;

   if (!sns_open())
      return HLE_RESULT(SNS_FB_ERROR_NOT_INITIALIZED);
   if (!HLE_ARG32(call, 0))
      return HLE_RESULT(SNS_ERROR_INVALID_ARGUMENT);
   handle = hle_sns_handle_new();
   hle_store32(call, HLE_ARG32(call, 0), handle);
   return handle ? 0 : HLE_RESULT(SNS_FB_ERROR_EXCEEDS_MAX);
}

static uint64_t sceNpSnsFbDestroyHandle(const struct hle_caller *call)
{
   const uint32_t handle = HLE_ARG32(call, 0);

   if (!sns_open())
      return HLE_RESULT(SNS_FB_ERROR_NOT_INITIALIZED);
   if (!handle || handle > SNS_FB_HANDLES)
      return HLE_RESULT(SNS_ERROR_INVALID_ARGUMENT);
   return hle_sns_handle_remove(handle) ? 0 : HLE_RESULT(SNS_FB_ERROR_UNKNOWN_HANDLE);
}

static uint64_t sceNpSnsFbAbortHandle(const struct hle_caller *call)
{
   return sns_open() ? sns_handle(HLE_ARG32(call, 0)) : HLE_RESULT(SNS_FB_ERROR_NOT_INITIALIZED);
}

/* A short token or a long one. A SceNpSnsFbAccessTokenParam begins with the
 * application's number, 64 bits */
static uint64_t sns_access_token(const struct hle_caller *call)
{
   const uint32_t param = HLE_ARG32(call, 1);
   uint64_t wrong;

   if (!param || !HLE_ARG32(call, 2) || !(hle_load32(call, param) | hle_load32(call, param + 4)))
      return HLE_RESULT(SNS_ERROR_INVALID_ARGUMENT);
   if (!sns_open())
      return HLE_RESULT(SNS_FB_ERROR_NOT_INITIALIZED);
   wrong = sns_handle(HLE_ARG32(call, 0));
   if (wrong)
      return wrong;
   return hle_np_online() ? 0 : HLE_RESULT(SNS_ERROR_NOT_SIGN_IN);
}

static uint64_t sns_with_handle(const struct hle_caller *call)
{
   return sns_handle(HLE_ARG32(call, 0));
}

static uint64_t sceNpSnsFbCheckThrottle(const struct hle_caller *call)
{
   if (!HLE_ARG32(call, 0))
      return HLE_RESULT(SNS_ERROR_INVALID_ARGUMENT);
   return sns_open() ? 0 : HLE_RESULT(SNS_FB_ERROR_NOT_INITIALIZED);
}

static uint64_t sceNpSnsFbCheckConfig(const struct hle_caller *call)
{
   (void)call;
   return sns_open() ? 0 : HLE_RESULT(SNS_FB_ERROR_NOT_INITIALIZED);
}

static const struct hle_function_info sceNpSns_functions[] =
{
   HLE_FUNC(sceNpSnsFbInit, "params=*0x%1x", HLE_LOG_TODO),
   HLE_FUNC(sceNpSnsFbTerm, "", HLE_LOG_WARNING),
   HLE_FUNC(sceNpSnsFbCreateHandle, "handle=*0x%1x", HLE_LOG_WARNING),
   HLE_FUNC(sceNpSnsFbDestroyHandle, "handle=%1d", HLE_LOG_WARNING),
   HLE_FUNC(sceNpSnsFbAbortHandle, "handle=%1d", HLE_LOG_TODO),
   { "sceNpSnsFbGetAccessToken", "handle=%1d, param=*0x%2x, result=*0x%3x", sns_access_token, 0, 0, 0, HLE_LOG_TODO, 0 },
   { "sceNpSnsFbGetLongAccessToken", "handle=%1d, param=*0x%2x, result=*0x%3x", sns_access_token, 0, 0, 0, HLE_LOG_TODO, 0 },
   { "sceNpSnsFbStreamPublish", "handle=%1d, ...", sns_with_handle, 0, 0, 0, HLE_LOG_TODO, 0 },
   HLE_FUNC(sceNpSnsFbCheckThrottle, "arg0=*0x%1x", HLE_LOG_TODO),
   HLE_FUNC(sceNpSnsFbCheckConfig, "arg0=*0x%1x", HLE_LOG_TODO),
   { "sceNpSnsFbLoadThrottle", "handle=%1d", sns_with_handle, 0, 0, 0, HLE_LOG_TODO, 0 }
};

HLE_MODULE_STATE(sceNpSns, sceNpSns_functions, sns_reset);
