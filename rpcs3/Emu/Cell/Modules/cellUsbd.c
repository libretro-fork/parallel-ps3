/* cellUsbd: a game's own drivers for what is plugged in, which are not there
 * yet. Each of its functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info cellUsbd_functions[] =
{
   { "cellUsbdInit", "", NULL, 0, 0, 0, HLE_LOG_WARNING, 0 },
   { "cellUsbdEnd", "", NULL, 0, 0, 0, HLE_LOG_WARNING, 0 },
   HLE_TODO(cellUsbdSetThreadPriority, ""),
   HLE_TODO(cellUsbdSetThreadPriority2, ""),
   HLE_TODO(cellUsbdGetThreadPriority, ""),
   HLE_TODO(cellUsbdRegisterLdd, ""),
   HLE_TODO(cellUsbdRegisterCompositeLdd, ""),
   HLE_TODO(cellUsbdRegisterExtraLdd, ""),
   HLE_TODO(cellUsbdRegisterExtraLdd2, ""),
   HLE_TODO(cellUsbdUnregisterLdd, ""),
   HLE_TODO(cellUsbdUnregisterCompositeLdd, ""),
   HLE_TODO(cellUsbdUnregisterExtraLdd, ""),
   HLE_TODO(cellUsbdOpenPipe, ""),
   HLE_TODO(cellUsbdClosePipe, ""),
   HLE_TODO(cellUsbdControlTransfer, ""),
   HLE_TODO(cellUsbdBulkTransfer, ""),
   HLE_TODO(cellUsbdInterruptTransfer, ""),
   HLE_TODO(cellUsbdIsochronousTransfer, ""),
   HLE_TODO(cellUsbdHSIsochronousTransfer, ""),
   HLE_TODO(cellUsbdScanStaticDescriptor, ""),
   HLE_TODO(cellUsbdGetDeviceSpeed, ""),
   HLE_TODO(cellUsbdGetDeviceLocation, ""),
   HLE_TODO(cellUsbdSetPrivateData, ""),
   HLE_TODO(cellUsbdGetPrivateData, ""),
   HLE_TODO(cellUsbdAllocateMemory, ""),
   HLE_TODO(cellUsbdAllocateMemoryFromContainer, ""),
   HLE_TODO(cellUsbdAllocateSharedMemory, ""),
   HLE_TODO(cellUsbdFreeMemory, ""),
   HLE_TODO(cellUsbdResetDevice, "")
};

HLE_MODULE(cellUsbd, cellUsbd_functions);
