/* cellUsbPspcm: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info cellUsbPspcm_functions[] =
{
   HLE_TODO(cellUsbPspcmInit, ""),
   HLE_TODO(cellUsbPspcmEnd, ""),
   HLE_TODO(cellUsbPspcmCalcPoolSize, ""),
   HLE_TODO(cellUsbPspcmRegister, ""),
   HLE_TODO(cellUsbPspcmUnregister, ""),
   HLE_TODO(cellUsbPspcmGetAddr, ""),
   HLE_TODO(cellUsbPspcmBind, ""),
   HLE_TODO(cellUsbPspcmBindAsync, ""),
   HLE_TODO(cellUsbPspcmWaitBindAsync, ""),
   HLE_TODO(cellUsbPspcmPollBindAsync, ""),
   HLE_TODO(cellUsbPspcmCancelBind, ""),
   HLE_TODO(cellUsbPspcmClose, ""),
   HLE_TODO(cellUsbPspcmSend, ""),
   HLE_TODO(cellUsbPspcmSendAsync, ""),
   HLE_TODO(cellUsbPspcmWaitSendAsync, ""),
   HLE_TODO(cellUsbPspcmPollSendAsync, ""),
   HLE_TODO(cellUsbPspcmRecv, ""),
   HLE_TODO(cellUsbPspcmRecvAsync, ""),
   HLE_TODO(cellUsbPspcmWaitRecvAsync, ""),
   HLE_TODO(cellUsbPspcmPollRecvAsync, ""),
   HLE_TODO(cellUsbPspcmReset, ""),
   HLE_TODO(cellUsbPspcmResetAsync, ""),
   HLE_TODO(cellUsbPspcmWaitResetAsync, ""),
   HLE_TODO(cellUsbPspcmPollResetAsync, ""),
   HLE_TODO(cellUsbPspcmWaitData, ""),
   HLE_TODO(cellUsbPspcmPollData, ""),
   HLE_TODO(cellUsbPspcmCancelWaitData, "")
};

HLE_MODULE(cellUsbPspcm, cellUsbPspcm_functions);
