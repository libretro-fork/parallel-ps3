/* cellAtracMulti: music in the console's own format, of several
 * channels, decoded by nothing here: a game is told at once that it is
 * over. C89. */

#include <string.h>

#include "../hle_module.h"

#define ATRAC_ERROR_ALL_DECODED 0x80610b31u
#define ATRAC_ALL_IN_MEMORY     0xffffffffu /* -1: of the frames that remain */
#define ATRAC_HANDLE_SIZE       512
#define ATRAC_ROOM              0x1000

static uint64_t cellAtracMultiSetDataAndGetMemSize(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 6), ATRAC_ROOM);
   return 0;
}

static uint64_t cellAtracMultiCreateDecoder(const struct hle_caller *call)
{
   memcpy(call->hle_memory + HLE_ARG32(call, 0), call->hle_memory + HLE_ARG32(call, 1), ATRAC_HANDLE_SIZE);
   return 0;
}

static uint64_t cellAtracMultiDecode(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 2), 0);
   hle_store32(call, HLE_ARG32(call, 3), 1);
   hle_store32(call, HLE_ARG32(call, 4), ATRAC_ALL_IN_MEMORY);
   return 0;
}

static uint64_t cellAtracMultiGetStreamDataInfo(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), HLE_ARG32(call, 0));
   hle_store32(call, HLE_ARG32(call, 2), ATRAC_ROOM);
   hle_store32(call, HLE_ARG32(call, 3), 0);
   return 0;
}

static uint64_t cellAtracMultiGetRemainFrame(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), ATRAC_ALL_IN_MEMORY);
   return 0;
}

static uint64_t cellAtracMultiGetVacantSize(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), ATRAC_ROOM);
   return 0;
}

static uint64_t cellAtracMultiGetSecondBufferInfo(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 0);
   hle_store32(call, HLE_ARG32(call, 2), 0);
   return 0;
}

static uint64_t cellAtracMultiGetChannel(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 2);
   return 0;
}

static uint64_t cellAtracMultiGetMaxSample(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 512);
   return 0;
}

static uint64_t cellAtracMultiGetNextSample(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 0);
   return 0;
}

static uint64_t cellAtracMultiGetSoundInfo(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 0);
   hle_store32(call, HLE_ARG32(call, 2), 0);
   hle_store32(call, HLE_ARG32(call, 3), 0);
   return 0;
}

static uint64_t cellAtracMultiGetNextDecodePosition(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 0);
   return HLE_RESULT(ATRAC_ERROR_ALL_DECODED);
}

static uint64_t cellAtracMultiGetBitrate(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 128);
   return 0;
}

static uint64_t cellAtracMultiGetLoopInfo(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 0);
   hle_store32(call, HLE_ARG32(call, 2), 0);
   return 0;
}

static uint64_t cellAtracMultiGetBufferInfoForResetting(const struct hle_caller *call)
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

static uint64_t cellAtracMultiGetInternalErrorInfo(const struct hle_caller *call)
{
   hle_store32(call, HLE_ARG32(call, 1), 0);
   return 0;
}

static const struct hle_function_info cellAtracMulti_functions[] =
{
   HLE_FUNC(cellAtracMultiSetDataAndGetMemSize, "pHandle=*0x%1x, pucBufferAddr=*0x%2x, uiReadByte=0x%3x, uiBufferByte=0x%4x, uiOutputChNum=%5u, piTrackArray=*0x%6x, puiWorkMemByte=*0x%7x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracMultiCreateDecoder, "pHandle=*0x%1x, pucWorkMem=*0x%2x, uiPpuThreadPriority=%3u, uiSpuThreadPriority=%4u", HLE_LOG_WARNING),
   { "cellAtracMultiCreateDecoderExt", "pHandle=*0x%1x, pucWorkMem=*0x%2x, uiPpuThreadPriority=%3u, pExtRes=*0x%4x", cellAtracMultiCreateDecoder, 0, 0, 0, HLE_LOG_WARNING, 0 },
   HLE_NONE(cellAtracMultiDeleteDecoder, "pHandle=*0x%1x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracMultiDecode, "pHandle=*0x%1x, pfOutAddr=*0x%2x, puiSamples=*0x%3x, puiFinishFlag=*0x%4x, piRemainFrame=*0x%5x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracMultiGetStreamDataInfo, "pHandle=*0x%1x, ppucWritePointer=**0x%2x, puiWritableByte=*0x%3x, puiReadPosition=*0x%4x", HLE_LOG_WARNING),
   HLE_NONE(cellAtracMultiAddStreamData, "pHandle=*0x%1x, uiAddByte=0x%2x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracMultiGetRemainFrame, "pHandle=*0x%1x, piRemainFrame=*0x%2x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracMultiGetVacantSize, "pHandle=*0x%1x, puiVacantSize=*0x%2x", HLE_LOG_WARNING),
   HLE_NONE(cellAtracMultiIsSecondBufferNeeded, "pHandle=*0x%1x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracMultiGetSecondBufferInfo, "pHandle=*0x%1x, puiReadPosition=*0x%2x, puiDataByte=*0x%3x", HLE_LOG_WARNING),
   HLE_NONE(cellAtracMultiSetSecondBuffer, "pHandle=*0x%1x, pucSecondBufferAddr=*0x%2x, uiSecondBufferByte=0x%3x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracMultiGetChannel, "pHandle=*0x%1x, puiChannel=*0x%2x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracMultiGetMaxSample, "pHandle=*0x%1x, puiMaxSample=*0x%2x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracMultiGetNextSample, "pHandle=*0x%1x, puiNextSample=*0x%2x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracMultiGetSoundInfo, "pHandle=*0x%1x, piEndSample=*0x%2x, piLoopStartSample=*0x%3x, piLoopEndSample=*0x%4x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracMultiGetNextDecodePosition, "pHandle=*0x%1x, puiSamplePosition=*0x%2x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracMultiGetBitrate, "pHandle=*0x%1x, puiBitrate=*0x%2x", HLE_LOG_WARNING),
   HLE_NONE(cellAtracMultiGetTrackArray, "pHandle=*0x%1x, piTrackArray=*0x%2x", HLE_LOG_ERROR),
   HLE_FUNC(cellAtracMultiGetLoopInfo, "pHandle=*0x%1x, piLoopNum=*0x%2x, puiLoopStatus=*0x%3x", HLE_LOG_WARNING),
   HLE_NONE(cellAtracMultiSetLoopNum, "pHandle=*0x%1x, iLoopNum=%2d", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracMultiGetBufferInfoForResetting, "pHandle=*0x%1x, uiSample=0x%2x, pBufferInfo=*0x%3x", HLE_LOG_WARNING),
   HLE_NONE(cellAtracMultiResetPlayPosition, "pHandle=*0x%1x, uiSample=0x%2x, uiWriteByte=0x%3x, piTrackArray=*0x%4x", HLE_LOG_WARNING),
   HLE_FUNC(cellAtracMultiGetInternalErrorInfo, "pHandle=*0x%1x, piResult=*0x%2x", HLE_LOG_WARNING),
   HLE_NONE(cellAtracMultiGetSamplingRate, "", HLE_LOG_TODO)
};

HLE_MODULE(cellAtracMulti, cellAtracMulti_functions);
