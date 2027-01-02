/* cellSysutilAvc, a part of cellSysutil: voice and video chat, with nobody in
 * it. What a game asks for is said to have been done. C89. */

#include "../hle_module.h"
#include "cellSysutilAvc.h"

#define AVC_ERROR_ALREADY_INITIALIZED 0x8002b704u
#define AVC_ERROR_INVALID_ARGUMENT    0x8002b705u

#define AVC_VOICE_CHAT      1u
#define AVC_VIDEO_CHAT      2u
#define AVC_QUALITY_DEFAULT 1u
#define AVC_LAYOUT_LAST     3u
#define AVC_VOLUME_MAX      10u

/* What the game is told was done */
#define AVC_LOADED   1u
#define AVC_UNLOADED 3u
#define AVC_JOINED   5u
#define AVC_LEFT     7u

/* args: the request's number, what was done */
static int32_t avc_tell(struct ppu_thread *thread, const uint64_t *args)
{
   struct avc_state *s = hle_avc_state();
   const uint64_t told = (uint64_t)retro_atomic_load_acquire_64(&s->avc_told);
   uint64_t a[4];

   if (!(told >> 32))
      return 0;
   if (args[1] == AVC_UNLOADED)
      retro_atomic_store_release_64(&s->avc_told, 0);
   a[0] = args[0];
   a[1] = args[1];
   a[2] = 0;
   a[3] = (uint32_t)told;
   hle_guest_call(thread, (uint32_t)(told >> 32), a, 4);
   return 0;
}

/* A number for a request, put at request_id, and the game told later */
static uint64_t avc_request(const struct hle_caller *call, uint32_t request_id, uint32_t done)
{
   uint64_t args[2];

   args[0] = (uint32_t)retro_atomic_fetch_add_int(&hle_avc_state()->avc_next, 1);
   args[1] = done;
   hle_store32(call, request_id, (uint32_t)args[0]);
   hle_sysutil_callback(avc_tell, args, 2);
   return 0;
}

static uint64_t avc_given(uint32_t addr)
{
   return addr ? 0 : HLE_RESULT(AVC_ERROR_INVALID_ARGUMENT);
}

/* Their first argument is an address, or their second */
static uint64_t avc_first(const struct hle_caller *call)
{
   return avc_given(HLE_ARG32(call, 0));
}

static uint64_t avc_second(const struct hle_caller *call)
{
   return avc_given(HLE_ARG32(call, 1));
}

uint64_t hle_avc_load(const struct hle_caller *call, uint32_t request_id)
{
   struct avc_state *s  = hle_avc_state();
   const uint32_t func  = HLE_ARG32(call, 0);
   const uint32_t media = HLE_ARG32(call, 3);
   int64_t now;

   if (     (media != AVC_VOICE_CHAT && media != AVC_VIDEO_CHAT) || !func || !request_id
         || HLE_ARG32(call, 4) != AVC_QUALITY_DEFAULT || HLE_ARG32(call, 5) != AVC_QUALITY_DEFAULT)
      return HLE_RESULT(AVC_ERROR_INVALID_ARGUMENT);
   do
   {
      now = retro_atomic_load_acquire_64(&s->avc_told);
      if ((uint64_t)now >> 32)
         return HLE_RESULT(AVC_ERROR_ALREADY_INITIALIZED);
   } while (!retro_atomic_cas_64(&s->avc_told, now, (int64_t)(((uint64_t)func << 32) | HLE_ARG32(call, 1))));
   return avc_request(call, request_id, AVC_LOADED);
}

static uint64_t cellSysutilAvcLoadAsync(const struct hle_caller *call)
{
   return hle_avc_load(call, HLE_ARG32(call, 6));
}

static uint64_t cellSysutilAvcUnloadAsync(const struct hle_caller *call)
{
   return HLE_ARG32(call, 0) ? avc_request(call, HLE_ARG32(call, 0), AVC_UNLOADED) : avc_given(0);
}

static uint64_t cellSysutilAvcByeRequest(const struct hle_caller *call)
{
   return HLE_ARG32(call, 0) ? avc_request(call, HLE_ARG32(call, 0), AVC_LEFT) : avc_given(0);
}

static uint64_t cellSysutilAvcJoinRequest(const struct hle_caller *call)
{
   return HLE_ARG32(call, 1) && HLE_ARG32(call, 2) ? avc_request(call, HLE_ARG32(call, 2), AVC_JOINED) : avc_given(0);
}

/* Who is there, or how many: nobody */
static uint64_t cellSysutilAvcEnumPlayers(const struct hle_caller *call)
{
   if (HLE_ARG32(call, 1) && !HLE_ARG32(call, 0))
      hle_store32(call, HLE_ARG32(call, 1), 0);
   return avc_given(HLE_ARG32(call, 1));
}

static uint64_t cellSysutilAvcSetLayoutMode(const struct hle_caller *call)
{
   return avc_given(HLE_ARG32(call, 0) <= AVC_LAYOUT_LAST);
}

static uint64_t cellSysutilAvcSetSpeakerVolumeLevel(const struct hle_caller *call)
{
   return avc_given(HLE_ARG32(call, 0) <= AVC_VOLUME_MAX);
}

static const struct hle_function_info cellSysutilAvc_functions[] =
{
   HLE_FUNC(cellSysutilAvcByeRequest, "request_id=*0x%1x", HLE_LOG_TODO),
   { "cellSysutilAvcCancelByeRequest", "request_id=*0x%1x", avc_first, 0, 0, 0, HLE_LOG_TODO, 0 },
   { "cellSysutilAvcCancelJoinRequest", "request_id=*0x%1x", avc_first, 0, 0, 0, HLE_LOG_TODO, 0 },
   HLE_FUNC(cellSysutilAvcEnumPlayers, "players_id=*0x%1x, players_num=*0x%2x", HLE_LOG_TODO),
   { "cellSysutilAvcGetAttribute", "attr_id=0x%1x, param=*0x%2x", avc_second, 0, 0, 0, HLE_LOG_TODO, 0 },
   { "cellSysutilAvcGetLayoutMode", "layout=*0x%1x", avc_first, 0, 0, 0, HLE_LOG_TODO, 0 },
   { "cellSysutilAvcGetShowStatus", "is_visible=*0x%1x", avc_first, 0, 0, 0, HLE_LOG_TODO, 0 },
   { "cellSysutilAvcGetSpeakerVolumeLevel", "volumeLevel=*0x%1x", avc_first, 0, 0, 0, HLE_LOG_TODO, 0 },
   { "cellSysutilAvcGetVideoMuting", "is_muting=*0x%1x", avc_first, 0, 0, 0, HLE_LOG_TODO, 0 },
   { "cellSysutilAvcGetVoiceMuting", "is_muting=*0x%1x", avc_first, 0, 0, 0, HLE_LOG_TODO, 0 },
   HLE_TODO(cellSysutilAvcHidePanel, ""),
   HLE_FUNC(cellSysutilAvcJoinRequest, "ctx_id=*0x%1x, room_id=*0x%2x, request_id=*0x%3x", HLE_LOG_TODO),
   HLE_FUNC(cellSysutilAvcLoadAsync, "func=*0x%1x, userdata=*0x%2x, container=0x%3x, media=0x%4x, videoQuality=0x%5x, voiceQuality=0x%6x, request_id=*0x%7x", HLE_LOG_TODO),
   { "cellSysutilAvcSetAttribute", "attr_id=0x%1x, param=*0x%2x", avc_second, 0, 0, 0, HLE_LOG_TODO, 0 },
   HLE_FUNC(cellSysutilAvcSetLayoutMode, "layout=0x%1x", HLE_LOG_TODO),
   HLE_FUNC(cellSysutilAvcSetSpeakerVolumeLevel, "volumeLevel=%1d", HLE_LOG_TODO),
   HLE_TODO(cellSysutilAvcSetVideoMuting, "is_muting=%1bd"),
   HLE_TODO(cellSysutilAvcSetVoiceMuting, "is_muting=%1bd"),
   HLE_TODO(cellSysutilAvcShowPanel, ""),
   HLE_FUNC(cellSysutilAvcUnloadAsync, "request_id=*0x%1x", HLE_LOG_TODO)
};

HLE_MODULE_PART(cellSysutil, cellSysutilAvc, cellSysutilAvc_functions);
