/* cellRemotePlay: a library of the console's, most of which is not there yet. C89. */

#include "../hle_module.h"

static uint64_t cellRemotePlaySetComparativeVolume(const struct hle_caller *call)
{
   (void)call;
   return 0;
}

static uint64_t cellRemotePlayGetComparativeVolume(const struct hle_caller *call)
{
   uint32_t volume = HLE_ARG32(call, 0);
   if (volume)
      hle_store32(call, volume, 0x3f800000u); /* 1.0 */
   return 0;
}

static const struct hle_function_info cellRemotePlay_functions[] =
{
   HLE_TODO(cellRemotePlayGetStatus, ""),
   HLE_FUNC(cellRemotePlaySetComparativeVolume, "comparativeAudioVolume=%1f", HLE_LOG_TODO),
   HLE_TODO(cellRemotePlayGetPeerInfo, ""),
   HLE_TODO(cellRemotePlayGetSharedMemory, ""),
   HLE_TODO(cellRemotePlayEncryptAllData, ""),
   HLE_TODO(cellRemotePlayStopPeerVideoOut, ""),
   HLE_FUNC(cellRemotePlayGetComparativeVolume, "pComparativeAudioVolume=*0x%1x", HLE_LOG_TODO),
   HLE_TODO(cellRemotePlayBreak, "")
};

HLE_MODULE(cellRemotePlay, cellRemotePlay_functions);
