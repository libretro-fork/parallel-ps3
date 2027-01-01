/* cellRtcAlarm: a library of the console's that is not there yet. Each of its
 * functions says it was called (hle_module.h). C89. */

#include "../hle_module.h"

static const struct hle_function_info cellRtcAlarm_functions[] =
{
   HLE_TODO(cellRtcAlarmRegister, ""),
   HLE_TODO(cellRtcAlarmUnregister, ""),
   HLE_TODO(cellRtcAlarmNotification, ""),
   HLE_TODO(cellRtcAlarmStopRunning, ""),
   HLE_TODO(cellRtcAlarmGetStatus, "")
};

HLE_MODULE(cellRtcAlarm, cellRtcAlarm_functions);
