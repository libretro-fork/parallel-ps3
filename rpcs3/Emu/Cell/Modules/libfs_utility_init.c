/* fs_utility_init: a library of the console's, most of which is not there yet. C89. */

#include "../hle_module.h"

#define HLE_EFAULT 0x8001000du

static uint64_t fs_utility_init_6B5896B0(const struct hle_caller *call)
{
   uint32_t dest = HLE_ARG32(call, 0);
   if (!dest)
      return HLE_RESULT(HLE_EFAULT);
   hle_store64(call, dest, 2);
   return 0;
}

static const struct hle_function_info libfs_utility_init_functions[] =
{
   HLE_TODO_ID(0x1F3CD9F1u, fs_utility_init_1F3CD9F1, ""),
   HLE_TODO_ID(0x263172B8u, fs_utility_init_263172B8, "0x%1x"),
   HLE_TODO_ID(0x4E949DA4u, fs_utility_init_4E949DA4, ""),
   HLE_TODO_ID(0x665DF255u, fs_utility_init_665DF255, ""),
   HLE_FUNC_ID(0x6B5896B0u, fs_utility_init_6B5896B0, "dest=*0x%1x", HLE_LOG_TODO),
   HLE_TODO_ID(0xA9B04535u, fs_utility_init_A9B04535, "0x%1x"),
   HLE_TODO_ID(0xE7563CE6u, fs_utility_init_E7563CE6, ""),
   HLE_TODO_ID(0xF691D443u, fs_utility_init_F691D443, "")
};

HLE_MODULE(fs_utility_init, libfs_utility_init_functions);
