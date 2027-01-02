/* cellAtrac: music in the console's own format, decoded by nothing
 * here: a game is told at once that it is over. C89. */

#include <string.h>

#include "../hle_module.h"

#define ATRAC_ERROR_ALL_DECODED 0x80610331u
#define ATRAC_ALL_IN_MEMORY     0xffffffffu /* -1: of the frames that remain */
#define ATRAC_HANDLE_SIZE       512
#define ATRAC_ROOM              0x1000

static uint64_t cellAtracSetDataAndGetMemSize(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 4), ATRAC_ROOM);
   return 0;
}

static uint64_t cellAtracCreateDecoder(const struct hle_caller *call)
{
   memcpy(call->hle_memory + HLE_ARG32(call, 0), call->hle_memory + HLE_ARG32(call, 1), ATRAC_HANDLE_SIZE);
   return 0;
}

static uint64_t cellAtracDecode(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 2), 0);
   hle_store32(call, HLE_ARG32(call, 3), 1);
   hle_store32(call, HLE_ARG32(call, 4), ATRAC_ALL_IN_MEMORY);
   return 0;
}

static uint64_t cellAtracGetStreamDataInfo(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), HLE_ARG32(call, 0));
   hle_store32(call, HLE_ARG32(call, 2), ATRAC_ROOM);
   hle_store32(call, HLE_ARG32(call, 3), 0);
   return 0;
}

static uint64_t cellAtracGetRemainFrame(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), ATRAC_ALL_IN_MEMORY);
   return 0;
}

static uint64_t cellAtracGetVacantSize(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), ATRAC_ROOM);
   return 0;
}

static uint64_t cellAtracGetSecondBufferInfo(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 0);
   hle_store32(call, HLE_ARG32(call, 2), 0);
   return 0;
}

static uint64_t cellAtracGetChannel(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 2);
   return 0;
}

static uint64_t cellAtracGetMaxSample(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 512);
   return 0;
}

static uint64_t cellAtracGetNextSample(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 0);
   return 0;
}

static uint64_t cellAtracGetSoundInfo(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 0);
   hle_store32(call, HLE_ARG32(call, 2), 0);
   hle_store32(call, HLE_ARG32(call, 3), 0);
   return 0;
}

static uint64_t cellAtracGetNextDecodePosition(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 0);
   return HLE_RESULT(ATRAC_ERROR_ALL_DECODED);
}

static uint64_t cellAtracGetBitrate(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 128);
   return 0;
}

static uint64_t cellAtracGetLoopInfo(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 0);
   hle_store32(call, HLE_ARG32(call, 2), 0);
   return 0;
}

static uint64_t cellAtracGetBufferInfoForResetting(const struct hle_caller *call)
{
   /* where to write, how much can be and has to be, and from where in the
    * file */
   const uint32_t info = HLE_ARG32(call, 2);
   hle_store32(call, info, HLE_ARG32(call, 0));
   hle_store32(call, info + 4, ATRAC_ROOM);
   hle_store32(call, info + 8, 0);
   hle_store32(call, info + 12, 0);
   return 0;
}

static uint64_t cellAtracGetInternalErrorInfo(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 0);
   return 0;
}

static const struct hle_function_info cellAtrac_functions[] =
{
   HLE_FUNC(cellAtracSetDataAndGetMemSize, "pHandle=*0x%1x, pucBufferAddr=*0x%2x, uiReadByte=0x%3x, uiBufferByte=0x%4x, puiWorkMemByte=*0x%5x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracCreateDecoder, "pHandle=*0x%1x, pucWorkMem=*0x%2x, uiPpuThreadPriority=%3u, uiSpuThreadPriority=%4u", HLE_LOG_WARNING),
   { "cellAtracCreateDecoderExt", "pHandle=*0x%1x, pucWorkMem=*0x%2x, uiPpuThreadPriority=%3u, pExtRes=*0x%4x", cellAtracCreateDecoder, 0, 0, 0, HLE_LOG_WARNING, 0 },
   HLE_NONE(cellAtracDeleteDecoder, "pHandle=*0x%1x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracDecode, "pHandle=*0x%1x, pfOutAddr=*0x%2x, puiSamples=*0x%3x, puiFinishFlag=*0x%4x, piRemainFrame=*0x%5x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracGetStreamDataInfo, "pHandle=*0x%1x, ppucWritePointer=**0x%2x, puiWritableByte=*0x%3x, puiReadPosition=*0x%4x", HLE_LOG_WARNING),
   HLE_NONE(cellAtracAddStreamData, "pHandle=*0x%1x, uiAddByte=0x%2x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracGetRemainFrame, "pHandle=*0x%1x, piRemainFrame=*0x%2x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracGetVacantSize, "pHandle=*0x%1x, puiVacantSize=*0x%2x", HLE_LOG_WARNING),
   HLE_NONE(cellAtracIsSecondBufferNeeded, "pHandle=*0x%1x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracGetSecondBufferInfo, "pHandle=*0x%1x, puiReadPosition=*0x%2x, puiDataByte=*0x%3x", HLE_LOG_WARNING),
   HLE_NONE(cellAtracSetSecondBuffer, "pHandle=*0x%1x, pucSecondBufferAddr=*0x%2x, uiSecondBufferByte=0x%3x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracGetChannel, "pHandle=*0x%1x, puiChannel=*0x%2x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracGetMaxSample, "pHandle=*0x%1x, puiMaxSample=*0x%2x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracGetNextSample, "pHandle=*0x%1x, puiNextSample=*0x%2x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracGetSoundInfo, "pHandle=*0x%1x, piEndSample=*0x%2x, piLoopStartSample=*0x%3x, piLoopEndSample=*0x%4x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracGetNextDecodePosition, "pHandle=*0x%1x, puiSamplePosition=*0x%2x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracGetBitrate, "pHandle=*0x%1x, puiBitrate=*0x%2x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracGetLoopInfo, "pHandle=*0x%1x, piLoopNum=*0x%2x, puiLoopStatus=*0x%3x", HLE_LOG_WARNING),
   HLE_NONE(cellAtracSetLoopNum, "pHandle=*0x%1x, iLoopNum=%2d", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracGetBufferInfoForResetting, "pHandle=*0x%1x, uiSample=0x%2x, pBufferInfo=*0x%3x", HLE_LOG_WARNING),
   HLE_NONE(cellAtracResetPlayPosition, "pHandle=*0x%1x, uiSample=0x%2x, uiWriteByte=0x%3x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracGetInternalErrorInfo, "pHandle=*0x%1x, piResult=*0x%2x", HLE_LOG_WARNING),
   HLE_NONE(cellAtracGetSamplingRate, "", HLE_LOG_TODO)
};

HLE_MODULE(cellAtrac, cellAtrac_functions);
