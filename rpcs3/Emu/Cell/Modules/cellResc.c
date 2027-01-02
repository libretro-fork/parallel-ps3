/* cellResc: a game's picture made to fit the television. What it is asked is
 * checked and kept; the picture is not touched yet. C89. */

#include <retro_atomic.h>

#include "../hle_module.h"

#define RESC_ERROR_NOT_INITIALIZED 0x80210301u
#define RESC_ERROR_REINITIALIZED   0x80210302u
#define RESC_ERROR_BAD_ALIGNMENT   0x80210303u
#define RESC_ERROR_BAD_ARGUMENT    0x80210304u
#define RESC_ERROR_BAD_COMBINATION 0x80210307u

/* A mode of the television's, a bit each */
#define RESC_720X576   2u
#define RESC_1920X1080 8u

/* How 60 pictures a second become 50; 2 to 4 are those that interpolate */
#define RESC_PAL_60_DROP        1u
#define RESC_PAL_60_INTERPOLATE 2u
#define RESC_PAL_60_FOR_HSYNC   5u

#define RESC_FLIP_VSYNC 0u
#define RESC_FLIP_HSYNC 1u

#define RESC_SOURCES      8
#define RESC_CONFIG_SIZE  28u
#define RESC_RESOLUTIONS  5u

/* RESC_STARTING: taken by one cellRescInit, which fills in what follows; a
 * call that finds RESC_READY finds that whole */
enum { RESC_NONE = 0, RESC_READY, RESC_STARTING };

static retro_atomic_int_t s_resc_state;
static retro_atomic_int_t s_resc_mode;      /* the television's, once set */
static uint32_t           s_resc_supported; /* which modes the game can have */
static uint32_t           s_resc_pal;
static uint32_t           s_resc_flip;

static void resc_reset(void)
{
   retro_atomic_store_release_int(&s_resc_state, RESC_NONE);
   retro_atomic_store_release_int(&s_resc_mode, 0);
}

static int resc_ready(void)
{
   return retro_atomic_load_acquire_int(&s_resc_state) == RESC_READY;
}

static int resc_interpolates(uint32_t pal)
{
   return pal - RESC_PAL_60_INTERPOLATE <= 2;
}

/* A CellRescInitConfig: its size, the policy, the modes, the ratio, PAL,
 * interlacing and when to flip */
static uint64_t cellRescInit(const struct hle_caller *call)
{
   const uint32_t config = HLE_ARG32(call, 0);

   if (retro_atomic_load_acquire_int(&s_resc_state) != RESC_NONE)
      return HLE_RESULT(RESC_ERROR_REINITIALIZED);
   if (!config || hle_load32(call, config) > RESC_CONFIG_SIZE)
      return HLE_RESULT(RESC_ERROR_BAD_ARGUMENT);
   if (!retro_atomic_cas_int(&s_resc_state, RESC_NONE, RESC_STARTING))
      return HLE_RESULT(RESC_ERROR_REINITIALIZED);
   s_resc_supported = hle_load32(call, config + 8);
   s_resc_pal       = hle_load32(call, config + 16);
   s_resc_flip      = hle_load32(call, config + 24);
   retro_atomic_store_release_int(&s_resc_state, RESC_READY);
   return 0;
}

static uint64_t cellRescExit(const struct hle_caller *call)
{
   (void)call;
   retro_atomic_cas_int(&s_resc_state, RESC_READY, RESC_NONE);
   return 0;
}

static uint64_t cellRescVideoOutResolutionId2RescBufferMode(const struct hle_caller *call)
{
   const uint32_t resolution = HLE_ARG32(call, 0);
   return HLE_ARG32(call, 1) && resolution && resolution <= RESC_RESOLUTIONS ? 0 : HLE_RESULT(RESC_ERROR_BAD_ARGUMENT);
}

static uint64_t cellRescSetDsts(const struct hle_caller *call)
{
   if (!resc_ready())
      return HLE_RESULT(RESC_ERROR_NOT_INITIALIZED);
   return HLE_ARG32(call, 1) && HLE_ARG32(call, 0) && HLE_ARG32(call, 0) <= RESC_1920X1080 ? 0 : HLE_RESULT(RESC_ERROR_BAD_ARGUMENT);
}

static uint64_t cellRescSetDisplayMode(const struct hle_caller *call)
{
   const uint32_t mode = HLE_ARG32(call, 0);

   if (!resc_ready())
      return HLE_RESULT(RESC_ERROR_NOT_INITIALIZED);
   if (!mode || mode > RESC_1920X1080 || !(s_resc_supported & mode))
      return HLE_RESULT(RESC_ERROR_BAD_ARGUMENT);
   if (mode == RESC_720X576)
   {
      if ((resc_interpolates(s_resc_pal) || s_resc_pal == RESC_PAL_60_DROP) && s_resc_flip == RESC_FLIP_HSYNC)
         return HLE_RESULT(RESC_ERROR_BAD_COMBINATION);
      if (s_resc_pal == RESC_PAL_60_FOR_HSYNC && s_resc_flip == RESC_FLIP_VSYNC)
         return HLE_RESULT(RESC_ERROR_BAD_COMBINATION);
   }
   retro_atomic_store_release_int(&s_resc_mode, (int)mode);
   return 0;
}

static uint64_t cellRescAdjustAspectRatio(const struct hle_caller *call)
{
   const float across = (float)call->hle_fpr[0];
   const float down   = (float)call->hle_fpr[1];

   if (!resc_ready())
      return HLE_RESULT(RESC_ERROR_NOT_INITIALIZED);
   if (across < 0.5f || across > 2.0f || down < 0.5f || down > 2.0f)
      return HLE_RESULT(RESC_ERROR_BAD_ARGUMENT);
   return 0;
}

static uint64_t cellRescSetPalInterpolateDropFlexRatio(const struct hle_caller *call)
{
   const float ratio = (float)call->hle_fpr[0];

   if (!resc_ready())
      return HLE_RESULT(RESC_ERROR_NOT_INITIALIZED);
   if (ratio < 0.0f || ratio > 1.0f)
      return HLE_RESULT(RESC_ERROR_BAD_ARGUMENT);
   return 0;
}

static uint64_t cellRescGetBufferSize(const struct hle_caller *call)
{
   (void)call;
   return resc_ready() ? 0 : HLE_RESULT(RESC_ERROR_NOT_INITIALIZED);
}

static uint64_t cellRescGetNumColorBuffers(const struct hle_caller *call)
{
   if (HLE_ARG32(call, 2))
      return HLE_RESULT(RESC_ERROR_BAD_ARGUMENT);
   if (HLE_ARG32(call, 0) == RESC_720X576)
   {
      if (resc_interpolates(HLE_ARG32(call, 1)))
         return 6;
      if (HLE_ARG32(call, 1) == RESC_PAL_60_DROP)
         return 3;
   }
   return 2;
}

static uint64_t cellRescGcmSurface2RescSrc(const struct hle_caller *call)
{
   return HLE_ARG32(call, 0) && HLE_ARG32(call, 1) ? 0 : HLE_RESULT(RESC_ERROR_BAD_ARGUMENT);
}

/* A CellRescSrc: format, pitch, 16 bits each of width and height, offset */
static uint64_t cellRescSetSrc(const struct hle_caller *call)
{
   const uint32_t source = HLE_ARG32(call, 1);

   if (!resc_ready())
      return HLE_RESULT(RESC_ERROR_NOT_INITIALIZED);
   if ((int32_t)HLE_ARG32(call, 0) >= RESC_SOURCES || !source || !hle_load16(call, source + 8)
         || !hle_load16(call, source + 10) || hle_load16(call, source + 10) > 4096)
      return HLE_RESULT(RESC_ERROR_BAD_ARGUMENT);
   return 0;
}

static uint64_t cellRescSetConvertAndFlip(const struct hle_caller *call)
{
   if (!resc_ready())
      return HLE_RESULT(RESC_ERROR_NOT_INITIALIZED);
   return (int32_t)HLE_ARG32(call, 1) < RESC_SOURCES ? 0 : HLE_RESULT(RESC_ERROR_BAD_ARGUMENT);
}

static uint64_t cellRescSetBufferAddress(const struct hle_caller *call)
{
   const uint32_t colors   = HLE_ARG32(call, 0);
   const uint32_t vertices = HLE_ARG32(call, 1);
   const uint32_t shader   = HLE_ARG32(call, 2);

   if (!resc_ready())
      return HLE_RESULT(RESC_ERROR_NOT_INITIALIZED);
   if (!colors || !vertices || !shader)
      return HLE_RESULT(RESC_ERROR_BAD_ARGUMENT);
   if ((colors & 127) || (vertices & 3) || (shader & 63))
      return HLE_RESULT(RESC_ERROR_BAD_ALIGNMENT);
   return 0;
}

static uint64_t cellRescCreateInterlaceTable(const struct hle_caller *call)
{
   /* where to, the source's height, half or single floats, how many: the
    * height takes a register of the others' too */
   if (!HLE_ARG32(call, 0) || (float)call->hle_fpr[0] <= 0.0f || HLE_ARG32(call, 2) > 1 || (int32_t)HLE_ARG32(call, 3) <= 0)
      return HLE_RESULT(RESC_ERROR_BAD_ARGUMENT);
   return retro_atomic_load_acquire_int(&s_resc_mode) ? 0 : HLE_RESULT(RESC_ERROR_BAD_COMBINATION);
}

static const struct hle_function_info cellResc_functions[] =
{
   HLE_FUNC(cellRescSetConvertAndFlip, "con=*0x%1x, idx=0x%2x", HLE_LOG_TODO),
   HLE_TODO(cellRescSetWaitFlip, "con=*0x%1x"),
   HLE_TODO_VOID(cellRescSetFlipHandler, "handler=*0x%1x"),
   HLE_FUNC(cellRescGcmSurface2RescSrc, "gcmSurface=*0x%1x, rescSrc=*0x%2x", HLE_LOG_TODO),
   HLE_FUNC(cellRescGetNumColorBuffers, "dstMode=%1d, palTemporalMode=%2d, reserved=%3d", HLE_LOG_TODO),
   HLE_FUNC(cellRescSetDsts, "bufferMode=%1d, dsts=*0x%2x", HLE_LOG_TODO),
   HLE_TODO_VOID(cellRescResetFlipStatus, ""),
   HLE_FUNC(cellRescSetPalInterpolateDropFlexRatio, "ratio=%1f", HLE_LOG_TODO),
   HLE_TODO(cellRescGetRegisterCount, ""),
   HLE_FUNC(cellRescAdjustAspectRatio, "horizontal=%1f, vertical=%2f", HLE_LOG_TODO),
   HLE_FUNC(cellRescSetDisplayMode, "bufferMode=%1d", HLE_LOG_TODO),
   HLE_FUNC_VOID(cellRescExit, "", HLE_LOG_TODO),
   HLE_FUNC(cellRescInit, "initConfig=*0x%1x", HLE_LOG_TODO),
   HLE_FUNC(cellRescGetBufferSize, "colorBuffers=*0x%1x, vertexArray=*0x%2x, fragmentShader=*0x%3x", HLE_LOG_TODO),
   HLE_TODO(cellRescGetLastFlipTime, ""),
   HLE_FUNC(cellRescSetSrc, "idx=0x%1x, src=*0x%2x", HLE_LOG_TODO),
   HLE_TODO_VOID(cellRescSetRegisterCount, "regCount=0x%1x"),
   HLE_FUNC(cellRescSetBufferAddress, "colorBuffers=*0x%1x, vertexArray=*0x%2x, fragmentShader=*0x%3x", HLE_LOG_TODO),
   HLE_TODO(cellRescGetFlipStatus, ""),
   HLE_FUNC(cellRescVideoOutResolutionId2RescBufferMode, "resolutionId=%1d, bufferMode=*0x%2x", HLE_LOG_TODO),
   HLE_TODO_VOID(cellRescSetVBlankHandler, "handler=*0x%1x"),
   HLE_FUNC(cellRescCreateInterlaceTable, "ea_addr=0x%1x, srcH=%1f, depth=%3d, length=%4d", HLE_LOG_TODO)
};

HLE_MODULE_STATE(cellResc, cellResc_functions, resc_reset);
