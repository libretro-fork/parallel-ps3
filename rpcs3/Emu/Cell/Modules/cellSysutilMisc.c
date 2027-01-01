/* cellSysutilMisc: where the console was sold. C89. */

#include "../hle_module.h"

static uint64_t cellSysutilGetLicenseArea(const struct hle_caller *call)
{
   (void)call;
   return HLE_RESULT(hle_license_area());
}

static const struct hle_function_info cellSysutilMisc_functions[] =
{
   HLE_FUNC(cellSysutilGetLicenseArea, "", HLE_LOG_WARNING)
};

HLE_MODULE(cellSysutilMisc, cellSysutilMisc_functions);
