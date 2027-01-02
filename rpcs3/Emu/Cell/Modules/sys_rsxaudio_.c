/* sys_rsxaudio, a part of sysPrxForUser: sound through the graphics chip's
 * HDMI, none of which is there yet. C89. */

#include "../hle_module.h"

static const struct hle_function_info sys_rsxaudio_functions[] =
{
   HLE_TODO(sys_rsxaudio_close_connection, ""),
   HLE_TODO(sys_rsxaudio_create_connection, ""),
   HLE_TODO(sys_rsxaudio_finalize, ""),
   HLE_TODO(sys_rsxaudio_import_shared_memory, ""),
   HLE_TODO(sys_rsxaudio_initialize, ""),
   HLE_TODO(sys_rsxaudio_prepare_process, ""),
   HLE_TODO(sys_rsxaudio_start_process, ""),
   HLE_TODO(sys_rsxaudio_stop_process, ""),
   HLE_TODO(sys_rsxaudio_unimport_shared_memory, "")
};

HLE_MODULE_PART(sysPrxForUser, sys_rsxaudio, sys_rsxaudio_functions);
