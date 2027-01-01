/* cellAuthDialog: a dialogue nothing is known of but that its first argument
 * is not to be 0. C89. */

#include "../hle_module.h"

#define AUTHDIALOG_ERROR_ARG1_IS_ZERO 0x8002d202u

static uint64_t cellAuthDialogOpen(const struct hle_caller *call)
{
   return call->hle_gpr[0] ? 0 : HLE_RESULT(AUTHDIALOG_ERROR_ARG1_IS_ZERO);
}

static const struct hle_function_info cellAuthDialog_functions[] =
{
   HLE_FUNC(cellAuthDialogOpen, "arg1=%1lu", HLE_LOG_TODO),
   HLE_TODO(cellAuthDialogAbort, ""),
   HLE_TODO(cellAuthDialogClose, "")
};

HLE_MODULE(cellAuthDialogUtility, cellAuthDialog_functions);
