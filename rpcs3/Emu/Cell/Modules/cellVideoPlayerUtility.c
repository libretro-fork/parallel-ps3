/* cellVideoPlayerUtility: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info cellVideoPlayerUtility_functions[] =
{
   HLE_TODO(cellVideoPlayerInitialize, ""),
   HLE_TODO(cellVideoPlayerSetStartPosition, ""),
   HLE_TODO(cellVideoPlayerGetVolume, ""),
   HLE_TODO(cellVideoPlayerFinalize, ""),
   HLE_TODO(cellVideoPlayerSetStopPosition, ""),
   HLE_TODO(cellVideoPlayerClose, ""),
   HLE_TODO(cellVideoPlayerGetTransferPictureInfo, ""),
   HLE_TODO(cellVideoPlayerSetDownloadPosition, ""),
   HLE_TODO(cellVideoPlayerStartThumbnail, ""),
   HLE_TODO(cellVideoPlayerEndThumbnail, ""),
   HLE_TODO(cellVideoPlayerOpen, ""),
   HLE_TODO(cellVideoPlayerSetVolume, ""),
   HLE_TODO(cellVideoPlayerGetOutputStereoPicture, ""),
   HLE_TODO(cellVideoPlayerGetPlaybackStatus, ""),
   HLE_TODO(cellVideoPlayerSetTransferComplete, ""),
   HLE_TODO(cellVideoPlayerGetOutputPicture, ""),
   HLE_TODO(cellVideoPlayerPlaybackControl, "")
};

HLE_MODULE(cellVideoPlayerUtility, cellVideoPlayerUtility_functions);
