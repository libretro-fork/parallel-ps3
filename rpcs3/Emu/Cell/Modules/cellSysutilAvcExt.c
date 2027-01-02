/* cellSysutilAvcExt: the windows of a video chat, of which there is none:
 * what a game asks for is checked, and is fine. C89. */

#include "../hle_module.h"

#define AVC_ERROR_UNKNOWN          0x8002b701u
#define AVC_ERROR_INVALID_ARGUMENT 0x8002b705u

#define AVC_TRANSITION_LAST 4u   /* CELL_SYSUTIL_AVC_TRANSITION_EXPONENT */
#define AVC_VOICE_CHAT      1u
#define AVC_OPTION_FIRST    100u /* the two versions of an option */
#define AVC_OPTION_PLAYERS  180u

/* cellSysutilAvc.cpp: cellSysutilAvcLoadAsync with the first six registers of
 * a call */
uint64_t hle_avc_load(const uint64_t *gpr, uint32_t request_id);

/* The first count arguments are addresses, none of them 0 */
static uint64_t avc_ext_given(const struct hle_caller *call, unsigned count)
{
   unsigned i;
   for (i = 0; i < count; i++)
      if (!HLE_ARG32(call, i))
         return HLE_RESULT(AVC_ERROR_INVALID_ARGUMENT);
   return 0;
}

/* Of a player, in a way that is argument at */
static uint64_t avc_ext_moved(const struct hle_caller *call, unsigned at)
{
   return HLE_ARG32(call, 0) && HLE_ARG32(call, at) <= AVC_TRANSITION_LAST ? 0 : HLE_RESULT(AVC_ERROR_INVALID_ARGUMENT);
}

static uint64_t avc_ext_given_1(const struct hle_caller *call)
{
   return avc_ext_given(call, 1);
}

static uint64_t avc_ext_given_2(const struct hle_caller *call)
{
   return avc_ext_given(call, 2);
}

static uint64_t avc_ext_given_3(const struct hle_caller *call)
{
   return avc_ext_given(call, 3);
}

static uint64_t avc_ext_given_4(const struct hle_caller *call)
{
   return avc_ext_given(call, 4);
}

static uint64_t avc_ext_given_5(const struct hle_caller *call)
{
   return avc_ext_given(call, 5);
}

static uint64_t avc_ext_moved_1(const struct hle_caller *call)
{
   return avc_ext_moved(call, 1);
}

static uint64_t avc_ext_moved_2(const struct hle_caller *call)
{
   return avc_ext_moved(call, 2);
}

static uint64_t avc_ext_moved_3(const struct hle_caller *call)
{
   return avc_ext_moved(call, 3);
}

/* A CellSysutilAvcOptionParam: its version, whether the video buffer is
 * shared (a byte), and with the later version how many players */
static uint64_t cellSysutilAvcExtLoadAsyncEx(const struct hle_caller *call)
{
   const uint32_t option = HLE_ARG32(call, 6);
   uint32_t version;

   if (!option)
      return HLE_RESULT(AVC_ERROR_INVALID_ARGUMENT);
   version = hle_load32(call, option);
   if (version != AVC_OPTION_FIRST && version != AVC_OPTION_PLAYERS)
      return HLE_RESULT(AVC_ERROR_UNKNOWN);
   if (call->hle_memory[option + 4] && HLE_ARG32(call, 3) == AVC_VOICE_CHAT)
      return HLE_RESULT(AVC_ERROR_INVALID_ARGUMENT);
   return hle_avc_load(call->hle_gpr, HLE_ARG32(call, 7));
}

static uint64_t cellSysutilAvcExtInitOptionParam(const struct hle_caller *call)
{
   const uint32_t version = HLE_ARG32(call, 0);
   const uint32_t option  = HLE_ARG32(call, 1);

   if (!option)
      return HLE_RESULT(AVC_ERROR_INVALID_ARGUMENT);
   hle_store32(call, option, version);
   if (version != AVC_OPTION_FIRST && version != AVC_OPTION_PLAYERS)
      return HLE_RESULT(AVC_ERROR_UNKNOWN);
   if (version == AVC_OPTION_PLAYERS)
      hle_store32(call, option + 8, 16);
   call->hle_memory[option + 4] = 0;
   return 0;
}

static uint64_t cellSysutilAvcExtSetWindowZorder(const struct hle_caller *call)
{
   /* 2: in front of all, 3: behind all */
   return HLE_ARG32(call, 0) && HLE_ARG32(call, 1) >= 2 && HLE_ARG32(call, 1) <= 3 ? 0 : HLE_RESULT(AVC_ERROR_INVALID_ARGUMENT);
}

static const struct hle_function_info cellSysutilAvcExt_functions[] =
{
   HLE_TODO(cellSysutilAvcExtIsMicAttached, "status=*0x%1x"),
   HLE_TODO(cellSysutilAvcExtStopCameraDetection, ""),
   HLE_TODO(cellSysutilAvcExtSetWindowRotation, "player_id=*0x%1x, rotation_x=%1f, rotation_y=%2f, rotation_z=%3f, transition_type=0x%5x"),
   { "cellSysutilAvcExtGetWindowPosition", "player_id=*0x%1x, position_x=*0x%2x, position_y=*0x%3x, position_z=*0x%4x", avc_ext_given_4, 0, 0, 0, HLE_LOG_TODO },
   HLE_TODO(cellSysutilAvcExtSetHideNamePlate, ""),
   HLE_TODO(cellSysutilAvcExtSetWindowPosition, "player_id=*0x%1x, position_x=%1f, position_y=%2f, position_z=%3f, transition_type=0x%5x"),
   { "cellSysutilAvcExtGetWindowSize", "player_id=*0x%1x, size_x=*0x%2x, size_y=*0x%3x", avc_ext_given_3, 0, 0, 0, HLE_LOG_TODO },
   HLE_TODO(cellSysutilAvcExtStartCameraDetection, ""),
   { "cellSysutilAvcExtGetWindowShowStatus", "player_id=*0x%1x, is_visible=*0x%2x", avc_ext_given_2, 0, 0, 0, HLE_LOG_TODO },
   HLE_TODO(cellSysutilAvcExtSetChatMode, "mode=0x%1x"),
   { "cellSysutilAvcExtGetNamePlateShowStatus", "is_visible=*0x%1x", avc_ext_given_1, 0, 0, 0, HLE_LOG_TODO },
   { "cellSysutilAvcExtSetWindowAlpha", "player_id=*0x%1x, alpha=%1f, transition_type=0x%3x", avc_ext_moved_2, 0, 0, 0, HLE_LOG_TODO },
   { "cellSysutilAvcExtSetWindowSize", "player_id=*0x%1x, size_x=%1f, size_y=%2f, transition_type=0x%4x", avc_ext_moved_3, 0, 0, 0, HLE_LOG_TODO },
   HLE_TODO(cellSysutilAvcExtShowPanelEx, "transition_type=0x%1x"),
   { "cellSysutilAvcExtLoadAsyncEx", "func=*0x%1x, userdata=*0x%2x, container=0x%3x, media=0x%4x, videoQuality=0x%5x, voiceQuality=0x%6x, option=*0x%7x, request_id=*0x%8x", cellSysutilAvcExtLoadAsyncEx, 0, 0, 0, HLE_LOG_TODO },
   HLE_TODO(cellSysutilAvcExtSetShowNamePlate, ""),
   HLE_TODO(cellSysutilAvcExtStopVoiceDetection, ""),
   { "cellSysutilAvcExtShowWindow", "player_id=*0x%1x, transition_type=0x%2x", avc_ext_moved_1, 0, 0, 0, HLE_LOG_TODO },
   HLE_TODO(cellSysutilAvcExtIsCameraAttached, "status=*0x%1x"),
   HLE_TODO(cellSysutilAvcExtHidePanelEx, "transition_type=0x%1x"),
   { "cellSysutilAvcExtHideWindow", "player_id=*0x%1x, transition_type=0x%2x", avc_ext_moved_1, 0, 0, 0, HLE_LOG_TODO },
   HLE_TODO(cellSysutilAvcExtSetChatGroup, ""),
   { "cellSysutilAvcExtGetWindowRotation", "player_id=*0x%1x, rotation_x=*0x%2x, rotation_y=*0x%3x, rotation_z=*0x%4x", avc_ext_given_4, 0, 0, 0, HLE_LOG_TODO },
   HLE_TODO(cellSysutilAvcExtStartMicDetection, ""),
   { "cellSysutilAvcExtGetWindowAlpha", "player_id=*0x%1x, alpha=*0x%2x", avc_ext_given_2, 0, 0, 0, HLE_LOG_TODO },
   HLE_TODO(cellSysutilAvcExtStartVoiceDetection, ""),
   { "cellSysutilAvcExtGetSurfacePointer", "player_id=*0x%1x, surface_ptr=*0x%2x, surface_size=*0x%3x, surface_size_x=*0x%4x, surface_size_y=*0x%5x", avc_ext_given_5, 0, 0, 0, HLE_LOG_TODO },
   HLE_TODO(cellSysutilAvcExtStopMicDetection, ""),
   { "cellSysutilAvcExtInitOptionParam", "avcOptionParamVersion=0x%1x, option=*0x%2x", cellSysutilAvcExtInitOptionParam, 0, 0, 0, HLE_LOG_NOTICE },
   { "cellSysutilAvcExtSetWindowZorder", "player_id=*0x%1x, zorder=0x%2x", cellSysutilAvcExtSetWindowZorder, 0, 0, 0, HLE_LOG_TODO }
};

HLE_MODULE(cellSysutilAvcExt, cellSysutilAvcExt_functions);
