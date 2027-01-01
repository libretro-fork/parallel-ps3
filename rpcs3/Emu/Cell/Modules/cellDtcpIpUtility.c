/* cellDtcpIpUtility: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info cellDtcpIpUtility_functions[] =
{
   HLE_TODO(cellDtcpIpRead, ""),
   HLE_TODO(cellDtcpIpFinalize, ""),
   HLE_TODO(cellDtcpIpActivate, ""),
   HLE_TODO(cellDtcpIpOpen, ""),
   HLE_TODO(cellDtcpIpCheckActivation, ""),
   HLE_TODO(cellDtcpIpInitialize, ""),
   HLE_TODO(cellDtcpIpGetDecryptedData, ""),
   HLE_TODO(cellDtcpIpStopSequence, ""),
   HLE_TODO(cellDtcpIpSeek, ""),
   HLE_TODO(cellDtcpIpStartSequence, ""),
   HLE_TODO(cellDtcpIpSetEncryptedData, ""),
   HLE_TODO(cellDtcpIpClose, ""),
   HLE_TODO(cellDtcpIpSuspendActivationForDebug, "")
};

HLE_MODULE(cellDtcpIpUtility, cellDtcpIpUtility_functions);
