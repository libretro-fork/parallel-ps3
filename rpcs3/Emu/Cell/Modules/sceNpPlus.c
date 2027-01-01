/* sceNpPlus: a library of the console's. C89. */

#include "../hle_module.h"

static uint64_t sceNpManagerIsSP(const struct hle_caller *call)
{
   (void)call;
   return 1;
}

static const struct hle_function_info sceNpPlus_functions[] =
{
   HLE_FUNC(sceNpManagerIsSP, "", HLE_LOG_WARNING)
};

HLE_MODULE(sceNpPlus, sceNpPlus_functions);
